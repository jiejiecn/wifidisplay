// SPDX-License-Identifier: GPL-3.0-only
// TCP control channel carrying control_messages.h with the framing of control_framing.h
// (docs/03-protocol.md section 3).
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>

#include "ed/crypto/keys.h"
#include "ed/net/endpoint.h"
#include "ed/proto/control_messages.h"

namespace ed::net {

inline constexpr std::uint16_t kDefaultControlPort = 47800;

struct ChannelOptions {
    int idleTimeoutMs = 5000;  // close when no message arrived for this long
    int sendTimeoutMs = 2000;  // close when one message cannot be handed to the stack in time
    // connect() only: gives up as soon as *cancelConnect becomes true. Not owned, may be null.
    const std::atomic<bool>* cancelConnect = nullptr;
};

// One connection with its own receive thread (created by start()). Both callbacks run on that
// thread. close() may be called from any thread, including from a callback; the object may also be
// destroyed from a callback. The destructor closes and, on other threads, waits for the receive
// thread, so no callback runs after it returned.
class ControlChannel {
 public:
    using MessageHandler = std::function<void(const proto::ControlMessage&)>;
    // Also gets the frame body as received (after decryption), valid only during the call.
    using RawMessageHandler =
        std::function<void(std::span<const std::uint8_t> body, const proto::ControlMessage&)>;
    using ClosedHandler = std::function<void(std::string reason)>;

    // nullptr on failure, with a description in *error (if given).
    static std::unique_ptr<ControlChannel> connect(Endpoint remote, int timeoutMs,
                                                   std::string* error, ChannelOptions options = {});
    ~ControlChannel();
    ControlChannel(const ControlChannel&) = delete;
    ControlChannel& operator=(const ControlChannel&) = delete;

    // Starts receiving (only the first call has an effect). onClosed is called exactly once, also
    // after a local close(). Frames that hold no known message are ignored. The idle timeout is
    // counted from here.
    void start(MessageHandler onMessage, ClosedHandler onClosed);
    void start(RawMessageHandler onMessage, ClosedHandler onClosed);
    // Thread safe. False once the channel is closed or the message is too large for a frame.
    bool send(const proto::ControlMessage& message);
    // Like send() for an already encoded Envelope.
    bool sendBody(std::span<const std::uint8_t> body);

    // Encryption of docs/03-protocol.md section 3.1 (ed/crypto/sealer.h), one key per direction and
    // connection; only the first call of each has an effect.
    // secureReceive: every frame after the one being handled is opened with `key`, including bytes
    // that have already arrived. Call it from the message handler (or before start()); a frame
    // that does not open closes the channel.
    void secureReceive(const crypto::Key32& key);
    // secureSend: frames sent after this call returns are sealed; a send() running concurrently goes
    // out entirely in one state or the other, in wire order.
    void secureSend(const crypto::Key32& key);
    // Sends `body` in the current state and switches to `key` before any other send() can run (the
    // Display's AuthResult). Does not switch if it returns false.
    bool sendBodyAndSecure(std::span<const std::uint8_t> body, const crypto::Key32& key);
    // Idempotent. Data already sent is flushed before the connection ends.
    void close();
    Endpoint peer() const;

 private:
    friend class ControlListener;
    struct Impl;
    explicit ControlChannel(std::shared_ptr<Impl> impl);
    static std::unique_ptr<ControlChannel> adopt(std::uintptr_t socket, ChannelOptions options);

    std::shared_ptr<Impl> impl_;
};

class ControlListener {
 public:
    ControlListener();
    ~ControlListener();
    ControlListener(const ControlListener&) = delete;
    ControlListener& operator=(const ControlListener&) = delete;

    // Exclusive bind on all interfaces; 0 picks an ephemeral port. False if the port is taken.
    bool listen(std::uint16_t port);
    // Waits up to timeoutMs (< 0: forever); nullptr on timeout, close() or error.
    std::unique_ptr<ControlChannel> accept(int timeoutMs, ChannelOptions options = {});
    // Safe from any thread; makes a blocked accept() return nullptr.
    void close();
    std::uint16_t localPort() const;

 private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ed::net
