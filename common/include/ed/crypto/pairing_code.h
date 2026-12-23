// SPDX-License-Identifier: GPL-3.0-only
// The Display's 6 digit pairing code (docs/03-protocol.md section 2.2, ADR-004): lifetime 120 s,
// 5 attempts per code, then a new code and 60 s locked.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

#include "ed/crypto/keys.h"

namespace ed::crypto {

// What DisplayHandshake needs from the code's owner. Implementations must be thread safe when
// handshakes run on several threads.
class PairingGate {
public:
    enum class State : std::uint8_t { Open, Closed, Locked };
    struct Attempt {
        State state = State::Closed;
        std::string code;  // only when Open
    };

    virtual ~PairingGate() = default;
    // Called once for each PairReply that carries a share: atomically checks that pairing is open,
    // counts one attempt and returns the code this attempt is made against.
    virtual Attempt takeAttempt() = 0;
    // The attempt proved knowledge of the code and the Host was stored.
    virtual void succeeded() = 0;
};

// Thread safe. A code is replaced when it expires, after its 5th attempt (which also locks for
// 60 s), after a success, and by newCode(). The 5th attempt itself may still succeed, which lifts
// the lock it started. Nothing else shortens a lock. Pairing is closed until setOpen(true).
class PairingCode final : public PairingGate {
public:
    static constexpr int kMaxAttempts = 5;
    static constexpr std::chrono::seconds kLifetime{120};
    static constexpr std::chrono::seconds kLockTime{60};

    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    // A null clock means steady_clock::now.
    explicit PairingCode(RandomFn random, Clock clock = {});

    void setOpen(bool open);  // true while the pairing screen is shown
    bool isOpen() const;
    // The code to display (6 digits); empty if no randomness is available.
    std::string code();
    std::chrono::milliseconds remaining();      // lifetime left of the current code
    std::chrono::milliseconds lockRemaining();  // zero when not locked
    int attemptsLeft();
    void newCode();

    Attempt takeAttempt() override;
    void succeeded() override;

private:
    std::chrono::steady_clock::time_point now() const;
    void rotate(std::chrono::steady_clock::time_point at);
    void refresh(std::chrono::steady_clock::time_point at);

    mutable std::mutex mutex_;
    RandomFn random_;
    Clock clock_;
    bool open_ = false;
    std::string code_;
    std::chrono::steady_clock::time_point expires_{};
    std::chrono::steady_clock::time_point lockedUntil_{};
    int attempts_ = 0;
};

}  // namespace ed::crypto
