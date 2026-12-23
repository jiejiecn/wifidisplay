// SPDX-License-Identifier: GPL-3.0-only
// Pairing and authentication handshake, docs/03-protocol.md section 2 (ADR-004), as two pure state
// machines. Input is each received control frame (raw body and decoded message), output the frame
// bodies to send. No I/O and no timers: the caller enforces kHandshakeTimeoutMs, closes the
// connection on failure and switches the channel to the session keys as section 3.1 says.
//
// Each object serves one connection and is not thread safe. After it is done, further input is
// ignored.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "ed/crypto/keys.h"
#include "ed/crypto/pairing_code.h"
#include "ed/proto/control_messages.h"

namespace ed::crypto {

inline constexpr int kHandshakeTimeoutMs = 10'000;

enum class HandshakeError : std::uint8_t {
    None = 0,
    // The `error` values of section 2.3, from either side.
    NotPaired,
    NotOwner,
    Busy,
    WrongCode,
    Locked,
    BadSignature,
    // Local outcomes.
    Protocol,    // malformed, unexpected, repeated or wrong-length message
    Version,     // the peer speaks another protocol version
    KeyChanged,  // Host: the display's key differs from the stored one; pair again with a code
    PeerClosed,  // the peer sent Bye
    Storage,     // the pairing could not be stored
    Random,      // no randomness available
};

// The wire string for the section 2.3 values ("not_paired", ...), otherwise a short name.
const char* toString(HandshakeError e);

// Keys of an established session. Wiped on destruction.
class SessionKeys {
public:
    SessionKeys() = default;
    explicit SessionKeys(const Hash512& prk);  // derives both control keys from HKDF's PRK
    SessionKeys(const SessionKeys&) = default;
    SessionKeys& operator=(const SessionKeys&) = default;
    ~SessionKeys();

    Key32 controlSend{};
    Key32 controlRecv{};
    // AES-128 key and salt of one media session ("media" || u32le(sessionId)). A sessionId must
    // not be used twice on one connection (nonce reuse).
    MediaKey mediaKey(std::uint32_t sessionId) const;
    void swapDirections();  // the Display sends with d2h and receives with h2d

private:
    Hash512 prk_{};
};

struct PeerInfo {
    std::string id;
    std::string name;
    Key32 identityKey{};
};

struct HandshakeResult {
    HandshakeError error = HandshakeError::None;
    std::string detail;
    PeerInfo peer;              // as far as its Hello was accepted
    bool newlyPaired = false;   // this connection ran the pairing
    std::uint32_t pairState = 0;  // Host: from the display's Hello
    bool autoConnect = false;     // Host: from the display's Hello
    SessionKeys keys;           // valid only when ok()
    bool ok() const { return done && error == HandshakeError::None; }
    bool done = false;
};

// What to do after an input: send these frame bodies in order (in the clear), then check result().
struct HandshakeStep {
    std::vector<std::vector<std::uint8_t>> send;
    bool done = false;  // result() is final
};

struct LocalDevice {
    std::string id;
    std::string name;
    std::string appVersion;
    Identity identity;
};

struct HostHandshakeConfig {
    LocalDevice self;
    RandomFn random;
    // Set when the user typed the display's code: the connection pairs. Unset: authentication only.
    std::optional<std::string> code;
    // The stored key of a display id, if any. Asked once, after the display's Hello.
    std::function<std::optional<Key32>(const std::string& displayId)> knownDisplayKey;
    // Pairing only: PairResult was verified, store the display now (section 2.2 step 5). False
    // ends the handshake with Storage.
    std::function<bool(const PeerInfo&)> storeDisplay;
};

class HostHandshake {
public:
    explicit HostHandshake(HostHandshakeConfig config);
    ~HostHandshake();
    HostHandshake(const HostHandshake&) = delete;
    HostHandshake& operator=(const HostHandshake&) = delete;

    HandshakeStep start();  // the Hello; call first, once
    HandshakeStep receive(std::span<const std::uint8_t> body, const proto::ControlMessage& message);
    const HandshakeResult& result() const { return result_; }

private:
    enum class State : std::uint8_t { Idle, Hello, PairReply, PairResult, AuthResult, Done };
    HandshakeStep fail(HandshakeError error, std::string detail, const char* bye = nullptr);
    HandshakeStep onHello(std::span<const std::uint8_t> body, const proto::Hello& hello);
    HandshakeStep onPairReply(const proto::PairReply& reply);
    HandshakeStep onPairResult(const proto::PairResult& reply);
    HandshakeStep onAuthResult(const proto::AuthResult& reply);
    HandshakeStep authRequest(HandshakeStep step);

    HostHandshakeConfig config_;
    HandshakeResult result_;
    State state_ = State::Idle;
    bool known_ = false;  // the display's key matches the stored one, or was just paired
    std::vector<std::uint8_t> helloBody_;
    Key32 ephemeral_{};
    Key32 dh_{};
    Hash512 transcript_{};
    Key32 scalar_{};
    Key32 ya_{};
    Hash512 isk_{};
    bool haveIsk_ = false;
    Key32 expectedTag_{};
};

struct DisplayHandshakeConfig {
    LocalDevice self;
    RandomFn random;
    std::uint32_t pairState = 0;  // sent in Hello (section 3.2)
    bool autoConnect = false;     // sent in Hello
    PairingGate* gate = nullptr;  // not owned; null means pairing is closed
    // Identity key of the owner, nullopt when unpaired.
    std::function<std::optional<Key32>()> ownerKey;
    // True when this host cannot be served now. A new connection of the current owner replaces the
    // old session (section 2.3), so answer false for it.
    std::function<bool(const Key32& hostKey)> busy;
    // Called before AuthResult of a pairing connection is returned: store the host as the only
    // owner. False ends the handshake with Storage.
    std::function<bool(const PeerInfo&)> storeOwner;
};

class DisplayHandshake {
public:
    explicit DisplayHandshake(DisplayHandshakeConfig config);
    ~DisplayHandshake();
    DisplayHandshake(const DisplayHandshake&) = delete;
    DisplayHandshake& operator=(const DisplayHandshake&) = delete;

    // On success the step holds AuthResult: switch the receive key BEFORE sending it and the send
    // key right after it (ControlChannel::secureReceive, then sendBodyAndSecure).
    HandshakeStep receive(std::span<const std::uint8_t> body, const proto::ControlMessage& message);
    const HandshakeResult& result() const { return result_; }

private:
    enum class State : std::uint8_t { Hello, PairStartOrAuth, PairConfirm, Auth, Done };
    HandshakeStep fail(HandshakeError error, std::string detail, const char* bye = nullptr);
    template <class Reply>
    HandshakeStep refuse(HandshakeError error, std::string detail);
    HandshakeStep onHello(std::span<const std::uint8_t> body, const proto::Hello& hello);
    HandshakeStep onPairStart(const proto::PairStart& start);
    HandshakeStep onPairConfirm(const proto::PairConfirm& confirm);
    HandshakeStep onAuthRequest(const proto::AuthRequest& request);

    DisplayHandshakeConfig config_;
    HandshakeResult result_;
    State state_ = State::Hello;
    Key32 dh_{};
    Hash512 transcript_{};
    Hash512 isk_{};
    bool haveIsk_ = false;
    Key32 expectedTag_{};
    Key32 ownTag_{};
};

}  // namespace ed::crypto
