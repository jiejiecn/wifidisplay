// SPDX-License-Identifier: GPL-3.0-only
#include "ed/net/udp_socket.h"

#include <atomic>
#include <mutex>
#include <shared_mutex>

#include "ed/net/clock.h"
#include "winsock.h"

namespace ed::net {

namespace {
constexpr int kBufferBytes = 4 * 1024 * 1024;
#ifdef _WIN32
constexpr DWORD kSioUdpConnReset = _WSAIOW(IOC_VENDOR, 12);  // SIO_UDP_CONNRESET
#endif
constexpr std::uint64_t kSendTimeoutUs = 50'000;
}  // namespace

// recv/send hold `mutex` shared while they use the socket; close() first signals `wake` and then
// takes it exclusively, so the handle is never closed under a running call.
struct UdpSocket::Impl {
    mutable std::shared_mutex mutex;
    detail::SocketHandle socket;
    detail::Event wake{true};
    detail::Event readable{false};
    std::atomic<bool> closing{false};

    // Caller holds `mutex` exclusively.
    bool open() {
        if (socket.valid()) return true;
        if (!detail::ensureWinsock()) return false;
        detail::SocketHandle s(::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
        if (!s.valid()) return false;
        const int size = kBufferBytes;
        setsockopt(s.get(), SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&size), sizeof size);
        setsockopt(s.get(), SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&size), sizeof size);
        const BOOL exclusive = TRUE;
        setsockopt(s.get(), SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                   reinterpret_cast<const char*>(&exclusive), sizeof exclusive);
#ifdef _WIN32
        BOOL reportReset = FALSE;
        DWORD bytes = 0;
        WSAIoctl(s.get(), kSioUdpConnReset, &reportReset, sizeof reportReset, nullptr, 0, &bytes,
                 nullptr, nullptr);
#endif
        // Also switches the socket to non-blocking mode.
        if (WSAEventSelect(s.get(), readable.get(), FD_READ) != 0) return false;
        wake.reset();
        closing = false;
        socket.reset(s.release());
        return true;
    }
};

UdpSocket::UdpSocket() : impl_(std::make_unique<Impl>()) {}

UdpSocket::~UdpSocket() { close(); }

bool UdpSocket::bind(std::uint16_t port) {
    std::unique_lock lock(impl_->mutex);
    if (!impl_->open()) return false;
    const sockaddr_in a = detail::toSockaddr({INADDR_ANY, port});
    return ::bind(impl_->socket.get(), reinterpret_cast<const sockaddr*>(&a), sizeof a) == 0;
}

bool UdpSocket::connect(Endpoint remote) {
    std::unique_lock lock(impl_->mutex);
    if (!impl_->open()) return false;
    const sockaddr_in a = detail::toSockaddr(remote);
    return ::connect(impl_->socket.get(), reinterpret_cast<const sockaddr*>(&a), sizeof a) == 0;
}

bool UdpSocket::send(std::span<const std::uint8_t> datagram) {
    std::shared_lock lock(impl_->mutex);
    if (!impl_->socket.valid() || impl_->closing) return false;
    const std::uint64_t deadline = nowUs() + kSendTimeoutUs;
    for (;;) {
        const int n = ::send(impl_->socket.get(), reinterpret_cast<const char*>(datagram.data()),
                             static_cast<int>(datagram.size()), 0);
        if (n != SOCKET_ERROR) return static_cast<std::size_t>(n) == datagram.size();
        if (WSAGetLastError() != WSAEWOULDBLOCK ||
            !detail::waitWritable(impl_->socket.get(), deadline, impl_->closing))
            return false;
    }
}

int UdpSocket::recv(std::span<std::uint8_t> buffer, int timeoutMs, Endpoint* from) {
    std::shared_lock lock(impl_->mutex);
    if (!impl_->socket.valid()) return kClosed;
    const std::uint64_t deadline =
        nowUs() + static_cast<std::uint64_t>(timeoutMs < 0 ? 0 : timeoutMs) * 1000;
    for (;;) {
        if (impl_->closing) return kClosed;
        sockaddr_in a{};
        int len = sizeof a;
        const int n = recvfrom(impl_->socket.get(), reinterpret_cast<char*>(buffer.data()),
                               static_cast<int>(buffer.size()), 0, reinterpret_cast<sockaddr*>(&a),
                               &len);
        if (n != SOCKET_ERROR) {
            if (from) *from = detail::fromSockaddr(a);
            return n;
        }
        const int error = WSAGetLastError();
        // Oversize datagrams are consumed and dropped; a reset is a stale ICMP notification.
        const bool dropped = error == WSAEMSGSIZE || error == WSAECONNRESET;
        if (!dropped && error != WSAEWOULDBLOCK) return kClosed;
        long long waitMs = -1;
        if (timeoutMs >= 0) {
            const std::uint64_t now = nowUs();
            if (now >= deadline) return kTimeout;
            waitMs = static_cast<long long>((deadline - now + 999) / 1000);
        }
        if (!dropped) detail::waitEither(impl_->wake, impl_->readable, waitMs);
    }
}

void UdpSocket::close() {
    impl_->closing = true;
    impl_->wake.set();
    std::unique_lock lock(impl_->mutex);
    impl_->socket.reset();
}

std::uint16_t UdpSocket::localPort() const {
    std::shared_lock lock(impl_->mutex);
    return impl_->socket.valid() ? detail::localPortOf(impl_->socket.get()) : 0;
}

}  // namespace ed::net
