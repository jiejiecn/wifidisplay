// SPDX-License-Identifier: GPL-3.0-only
// Host/Display clock mapping from Ping/Pong, docs/03-protocol.md section 3.2 (时钟换算). Like the rest
// of ed::stats it never reads a clock. Not thread safe.
#pragma once

#include <cstdint>
#include <deque>
#include <optional>

namespace ed::stats {

class ClockSync {
 public:
    static constexpr std::size_t kWindow = 16;

    // One Ping/Pong exchange: t0 and t1 are local send and receive times, hostUs is Pong.host_us.
    // Samples with t1 < t0 are ignored.
    void add(std::uint64_t t0Us, std::uint64_t hostUs, std::uint64_t t1Us);

    // offset = host_us - (t0 + t1) / 2 of the lowest RTT sample among the last kWindow (the newest
    // of equals); nullopt before the first sample.
    std::optional<std::int64_t> offsetUs() const;

    // Network segment of a frame: arrivalLocalUs + offset - sendTimestampUs, the difference taken
    // modulo 2^32 (the media header timestamp wraps) and clamped to 0 when negative.
    std::optional<std::uint32_t> networkUs(std::uint64_t arrivalLocalUs,
                                           std::uint32_t sendTimestampUs32) const;

    void reset() { samples_.clear(); }

 private:
    struct Sample {
        std::uint64_t rttUs;
        std::int64_t offsetUs;
    };
    std::deque<Sample> samples_;
};

}  // namespace ed::stats
