// SPDX-License-Identifier: GPL-3.0-only
#include "ed/stats/clock_sync.h"

namespace ed::stats {

void ClockSync::add(std::uint64_t t0Us, std::uint64_t hostUs, std::uint64_t t1Us) {
    if (t1Us < t0Us) return;
    const std::uint64_t rtt = t1Us - t0Us;
    // Unsigned wrap-around gives the right signed value when the host clock is behind.
    const auto offset = static_cast<std::int64_t>(hostUs - (t0Us + rtt / 2));
    samples_.push_back({rtt, offset});
    if (samples_.size() > kWindow) samples_.pop_front();
}

std::optional<std::int64_t> ClockSync::offsetUs() const {
    if (samples_.empty()) return std::nullopt;
    const Sample* best = &samples_.front();
    for (const auto& s : samples_)
        if (s.rttUs <= best->rttUs) best = &s;
    return best->offsetUs;
}

std::optional<std::uint32_t> ClockSync::networkUs(std::uint64_t arrivalLocalUs,
                                                  std::uint32_t sendTimestampUs32) const {
    const auto offset = offsetUs();
    if (!offset) return std::nullopt;
    const auto hostArrival = static_cast<std::uint32_t>(arrivalLocalUs + static_cast<std::uint64_t>(*offset));
    const auto diff = static_cast<std::int32_t>(hostArrival - sendTimestampUs32);
    return diff < 0 ? 0u : static_cast<std::uint32_t>(diff);
}

}  // namespace ed::stats
