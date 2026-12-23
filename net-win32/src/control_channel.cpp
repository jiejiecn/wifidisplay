// SPDX-License-Identifier: GPL-3.0-only
#include "ed/net/control_channel.h"

#include <atomic>
#include <mutex>
#include <shared_mutex>
#include <thread>

#include "ed/crypto/sealer.h"
#include "ed/net/clock.h"
#include "ed/proto/control_framing.h"
#include "winsock.h"

namespace ed::net {

// Shared by the ControlChannel object and its receive thread, so that destroying the channel from a
// callback leaves the thread with valid state.
struct ControlChannel::Impl {
    ChannelOptions options;
    Endpoint peer;
    // Guards `socket` against send/shutdown/closesocket races, and `sendSealer`: frames are sealed
    // in the order they are written.
    std::mutex socketMutex;
    std::unique_ptr<crypto::Sealer> sendSealer;
    std::mutex receiveKeyMutex;  // guards receiveSealer
    std::unique_ptr<crypto::Sealer> receiveSealer;
    detail::SocketHandle socket;
    detail::Event wake{true};
    detail::Event readable{false};
    std::atomic<bool> closing{false};
    std::mutex stateMutex;  // guards reason, started, thread
    std::string reason;
    bool started = false;
    std::thread thread;
    RawMessageHandler onMessage;
    ClosedHandler onClosed;

    // False if the frame is sealed wrongly; otherwise `body` is the plain Envelope.
    bool openBody(std::vector<std::uint8_t>& body) {
        std::lock_guard lock(receiveKeyMutex);
        if (!receiveSealer) return true;
        auto plain = receiveSealer->open(body);
        if (!plain) return false;
        body = std::move(*plain);
        return true;
    }

    // Takes ownership of a connected socket.
    bool init(SOCKET s) {
        socket.reset(s);
        const BOOL noDelay = TRUE;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay),
                   sizeof noDelay);
        sockaddr_in a{};
        int len = sizeof a;
        if (getpeername(s, reinterpret_cast<sockaddr*>(&a), &len) == 0) peer = detail::fromSockaddr(a);
        // Non-blocking; replaces the association inherited from a listener.
        return WSAEventSelect(s, readable.get(), FD_READ | FD_CLOSE) == 0;
    }

    // The first reason wins.
    void requestClose(const char* why) {
        {
            std::lock_guard lock(stateMutex);
            if (closing) return;
            reason = why;
            closing = true;
        }
        wake.set();
        // A send in progress notices `closing` and releases the mutex quickly.
        std::lock_guard lock(socketMutex);
        if (socket.valid()) shutdown(socket.get(), SD_SEND);
    }

    bool transmit(std::span<const std::uint8_t> body, const crypto::Key32* thenSecure) {
        const char* failure = nullptr;
        {
            std::lock_guard lock(socketMutex);
            if (closing || !socket.valid()) return false;
            // Checked before sealing: a refused message must not use up a nonce.
            const std::size_t overhead = sendSealer ? crypto::kSealTagBytes : 0;
            if (body.empty() || body.size() + overhead > proto::kMaxControlBody) return false;
            const auto frame = sendSealer ? proto::encodeFrame(sendSealer->seal(body))
                                          : proto::encodeFrame(body);
            const std::uint64_t deadline =
                nowUs() + static_cast<std::uint64_t>(options.sendTimeoutMs) * 1000;
            std::size_t sent = 0;
            while (sent < frame->size()) {
                const int n = ::send(socket.get(),
                                     reinterpret_cast<const char*>(frame->data() + sent),
                                     static_cast<int>(frame->size() - sent), 0);
                if (n != SOCKET_ERROR) {
                    sent += static_cast<std::size_t>(n);
                } else if (WSAGetLastError() != WSAEWOULDBLOCK) {
                    failure = "send failed";
                    break;
                } else if (!detail::waitWritable(socket.get(), deadline, closing)) {
                    failure = "send timeout";  // a partial frame makes the stream unusable
                    break;
                }
            }
            if (!failure && thenSecure && !sendSealer)
                sendSealer = std::make_unique<crypto::Sealer>(*thenSecure);
        }
        if (!failure) return true;
        requestClose(failure);  // takes socketMutex itself
        return false;
    }

    void closeSocket() {
        std::lock_guard lock(socketMutex);
        if (!socket.valid()) return;
        // Unread input would turn closesocket into a reset and could cost the peer our last message.
        char sink[4096];
        for (int i = 0; i < 64 && ::recv(socket.get(), sink, sizeof sink, 0) > 0; ++i) {
        }
        socket.reset();
    }

    void receiveLoop() {
        proto::FrameDecoder decoder;
        std::uint8_t buffer[8192];
        const auto idleUs = static_cast<std::uint64_t>(options.idleTimeoutMs) * 1000;
        std::uint64_t lastMessage = nowUs();
        while (!closing) {
            // Only this thread closes the socket while the loop runs, so no lock is needed to read.
            const int n = ::recv(socket.get(), reinterpret_cast<char*>(buffer), sizeof buffer, 0);
            if (n == 0) {
                requestClose("closed by peer");
                break;
            }
            if (n > 0) {
                decoder.feed({buffer, static_cast<std::size_t>(n)});
                while (!closing) {
                    auto body = decoder.next();
                    if (!body) break;
                    // Opened only now: a handler may have switched the key for this frame.
                    if (!openBody(*body)) {
                        requestClose("protocol error: decryption failed");
                        break;
                    }
                    if (const auto message = proto::decodeMessage(*body); message && onMessage)
                        onMessage(*body, *message);
                    lastMessage = nowUs();
                }
                if (decoder.failed()) {
                    requestClose("protocol error: bad frame length");
                    break;
                }
            } else if (const int error = WSAGetLastError(); error != WSAEWOULDBLOCK) {
                requestClose(detail::errorText("receive", error).c_str());
                break;
            }
            const std::uint64_t now = nowUs();
            if (now - lastMessage >= idleUs) {
                requestClose("idle timeout");
                break;
            }
            if (n < 0)
                detail::waitEither(wake, readable,
                                   static_cast<long long>((idleUs - (now - lastMessage) + 999) / 1000));
        }
    }

    void run() {
        try {
            receiveLoop();
        } catch (...) {
            requestClose("exception in message handler");
        }
        closeSocket();
        std::string why;
        {
            std::lock_guard lock(stateMutex);
            why = reason;
        }
        // Moved out so that captured objects are released once the channel is finished.
        const ClosedHandler closed = std::move(onClosed);
        onClosed = nullptr;
        onMessage = nullptr;
        if (closed) {
            try {
                closed(std::move(why));
            } catch (...) {
                // Nothing left to close; exceptions must not leave the thread.
            }
        }
    }
};

ControlChannel::ControlChannel(std::shared_ptr<Impl> impl) : impl_(std::move(impl)) {}

ControlChannel::~ControlChannel() {
    close();
    std::thread thread;
    {
        std::lock_guard lock(impl_->stateMutex);
        thread = std::move(impl_->thread);
    }
    if (!thread.joinable()) return;
    if (thread.get_id() == std::this_thread::get_id())
        thread.detach();
    else
        thread.join();
}

std::unique_ptr<ControlChannel> ControlChannel::adopt(std::uintptr_t socket,
                                                      ChannelOptions options) {
    auto impl = std::make_shared<Impl>();
    impl->options = options;
    if (!impl->init(static_cast<SOCKET>(socket))) return nullptr;
    return std::unique_ptr<ControlChannel>(new ControlChannel(std::move(impl)));
}

std::unique_ptr<ControlChannel> ControlChannel::connect(Endpoint remote, int timeoutMs,
                                                        std::string* error,
                                                        ChannelOptions options) {
    const auto fail = [error](std::string text) -> std::unique_ptr<ControlChannel> {
        if (error) *error = std::move(text);
        return nullptr;
    };
    if (!detail::ensureWinsock()) return fail("Winsock is unavailable");
    detail::SocketHandle s(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (!s.valid()) return fail(detail::errorText("socket", WSAGetLastError()));
    u_long nonBlocking = 1;
    ioctlsocket(s.get(), FIONBIO, &nonBlocking);
    const sockaddr_in a = detail::toSockaddr(remote);
    if (::connect(s.get(), reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0) {
        const int code = WSAGetLastError();
        if (code != WSAEWOULDBLOCK) return fail(detail::errorText("connect", code));
        const std::atomic<bool> never{false};
        const std::uint64_t deadline =
            nowUs() + static_cast<std::uint64_t>(timeoutMs < 0 ? 0 : timeoutMs) * 1000;
        const std::atomic<bool>& cancel = options.cancelConnect ? *options.cancelConnect : never;
        if (!detail::waitWritable(s.get(), deadline, cancel)) {
            if (cancel) return fail("connect cancelled");
            int soError = 0;
            int len = sizeof soError;
            getsockopt(s.get(), SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soError), &len);
            return fail(soError ? detail::errorText("connect", soError)
                                : std::string("connect timed out"));
        }
    }
    auto channel = adopt(static_cast<std::uintptr_t>(s.release()), options);
    if (!channel) return fail("cannot set up the connection");
    return channel;
}

void ControlChannel::start(MessageHandler onMessage, ClosedHandler onClosed) {
    RawMessageHandler raw;
    if (onMessage)
        raw = [handler = std::move(onMessage)](std::span<const std::uint8_t>,
                                               const proto::ControlMessage& m) { handler(m); };
    start(std::move(raw), std::move(onClosed));
}

void ControlChannel::start(RawMessageHandler onMessage, ClosedHandler onClosed) {
    std::lock_guard lock(impl_->stateMutex);
    if (impl_->started) return;
    impl_->started = true;
    impl_->onMessage = std::move(onMessage);
    impl_->onClosed = std::move(onClosed);
    impl_->thread = std::thread([impl = impl_] { impl->run(); });
}

bool ControlChannel::send(const proto::ControlMessage& message) {
    return sendBody(proto::encodeMessage(message));
}

bool ControlChannel::sendBody(std::span<const std::uint8_t> body) {
    return impl_->transmit(body, nullptr);
}

bool ControlChannel::sendBodyAndSecure(std::span<const std::uint8_t> body,
                                       const crypto::Key32& key) {
    return impl_->transmit(body, &key);
}

void ControlChannel::secureSend(const crypto::Key32& key) {
    std::lock_guard lock(impl_->socketMutex);
    if (!impl_->sendSealer) impl_->sendSealer = std::make_unique<crypto::Sealer>(key);
}

void ControlChannel::secureReceive(const crypto::Key32& key) {
    std::lock_guard lock(impl_->receiveKeyMutex);
    if (!impl_->receiveSealer) impl_->receiveSealer = std::make_unique<crypto::Sealer>(key);
}

void ControlChannel::close() { impl_->requestClose("closed locally"); }

Endpoint ControlChannel::peer() const { return impl_->peer; }

// ------------------------------------------------------------------------------ ControlListener
// Same locking scheme as UdpSocket.
struct ControlListener::Impl {
    mutable std::shared_mutex mutex;
    detail::SocketHandle socket;
    detail::Event wake{true};
    detail::Event acceptable{false};
    std::atomic<bool> closing{false};
};

ControlListener::ControlListener() : impl_(std::make_unique<Impl>()) {}

ControlListener::~ControlListener() { close(); }

bool ControlListener::listen(std::uint16_t port) {
    if (!detail::ensureWinsock()) return false;
    std::unique_lock lock(impl_->mutex);
    detail::SocketHandle s(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (!s.valid()) return false;
    const BOOL exclusive = TRUE;
    setsockopt(s.get(), SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive),
               sizeof exclusive);
    const sockaddr_in a = detail::toSockaddr({INADDR_ANY, port});
    if (::bind(s.get(), reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0 ||
        ::listen(s.get(), 4) != 0 ||
        WSAEventSelect(s.get(), impl_->acceptable.get(), FD_ACCEPT) != 0)
        return false;
    impl_->wake.reset();
    impl_->closing = false;
    impl_->socket.reset(s.release());
    return true;
}

std::unique_ptr<ControlChannel> ControlListener::accept(int timeoutMs, ChannelOptions options) {
    std::shared_lock lock(impl_->mutex);
    if (!impl_->socket.valid()) return nullptr;
    const std::uint64_t deadline =
        nowUs() + static_cast<std::uint64_t>(timeoutMs < 0 ? 0 : timeoutMs) * 1000;
    while (!impl_->closing) {
        const SOCKET s = ::accept(impl_->socket.get(), nullptr, nullptr);
        if (s != INVALID_SOCKET)
            return ControlChannel::adopt(static_cast<std::uintptr_t>(s), options);
        const int error = WSAGetLastError();
        if (error != WSAEWOULDBLOCK && error != WSAECONNRESET) return nullptr;
        long long waitMs = -1;
        if (timeoutMs >= 0) {
            const std::uint64_t now = nowUs();
            if (now >= deadline) return nullptr;
            waitMs = static_cast<long long>((deadline - now + 999) / 1000);
        }
        detail::waitEither(impl_->wake, impl_->acceptable, waitMs);
    }
    return nullptr;
}

void ControlListener::close() {
    impl_->closing = true;
    impl_->wake.set();
    std::unique_lock lock(impl_->mutex);
    impl_->socket.reset();
}

std::uint16_t ControlListener::localPort() const {
    std::shared_lock lock(impl_->mutex);
    return impl_->socket.valid() ? detail::localPortOf(impl_->socket.get()) : 0;
}

}  // namespace ed::net
