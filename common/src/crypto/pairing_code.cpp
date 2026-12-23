// SPDX-License-Identifier: GPL-3.0-only
#include "ed/crypto/pairing_code.h"

#include <algorithm>
#include <cstdio>

namespace ed::crypto {
namespace {

using Millis = std::chrono::milliseconds;

// Uniform over 000000..999999 by rejection sampling.
std::string drawCode(const RandomFn& random) {
    constexpr std::uint32_t kRange = 1'000'000;
    constexpr std::uint32_t kLimit = 0xFFFFFFFFu / kRange * kRange;  // 4294000000
    for (int i = 0; random && i < 128; ++i) {  // bounded: a stuck source must not hang
        std::array<std::uint8_t, 4> b{};
        if (!random(b)) break;
        const std::uint32_t v = static_cast<std::uint32_t>(b[0]) |
                                static_cast<std::uint32_t>(b[1]) << 8 |
                                static_cast<std::uint32_t>(b[2]) << 16 |
                                static_cast<std::uint32_t>(b[3]) << 24;
        if (v >= kLimit) continue;
        char text[8];
        std::snprintf(text, sizeof text, "%06u", static_cast<unsigned>(v % kRange));
        return text;
    }
    return {};
}

}  // namespace

PairingCode::PairingCode(RandomFn random, Clock clock)
    : random_(std::move(random)), clock_(std::move(clock)) {}

std::chrono::steady_clock::time_point PairingCode::now() const {
    return clock_ ? clock_() : std::chrono::steady_clock::now();
}

void PairingCode::rotate(std::chrono::steady_clock::time_point at) {
    code_ = drawCode(random_);
    expires_ = at + kLifetime;
    attempts_ = 0;
}

void PairingCode::refresh(std::chrono::steady_clock::time_point at) {
    if (code_.empty() || at >= expires_) rotate(at);
}

void PairingCode::setOpen(bool open) {
    std::lock_guard lock(mutex_);
    open_ = open;
}

bool PairingCode::isOpen() const {
    std::lock_guard lock(mutex_);
    return open_;
}

std::string PairingCode::code() {
    std::lock_guard lock(mutex_);
    refresh(now());
    return code_;
}

Millis PairingCode::remaining() {
    std::lock_guard lock(mutex_);
    const auto at = now();
    refresh(at);
    return std::chrono::duration_cast<Millis>(expires_ - at);
}

Millis PairingCode::lockRemaining() {
    std::lock_guard lock(mutex_);
    const auto at = now();
    return at < lockedUntil_ ? std::chrono::duration_cast<Millis>(lockedUntil_ - at) : Millis{0};
}

int PairingCode::attemptsLeft() {
    std::lock_guard lock(mutex_);
    refresh(now());
    return kMaxAttempts - attempts_;
}

void PairingCode::newCode() {
    std::lock_guard lock(mutex_);
    rotate(now());
}

PairingGate::Attempt PairingCode::takeAttempt() {
    std::lock_guard lock(mutex_);
    const auto at = now();
    if (!open_) return {State::Closed, {}};
    if (at < lockedUntil_) return {State::Locked, {}};
    refresh(at);
    if (code_.empty()) return {State::Closed, {}};
    Attempt attempt{State::Open, code_};
    if (++attempts_ >= kMaxAttempts) {
        rotate(at);
        lockedUntil_ = at + kLockTime;
    }
    return attempt;
}

void PairingCode::succeeded() {
    std::lock_guard lock(mutex_);
    lockedUntil_ = {};
    rotate(now());
}

}  // namespace ed::crypto
