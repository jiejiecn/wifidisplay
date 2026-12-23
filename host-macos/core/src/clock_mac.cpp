// SPDX-License-Identifier: GPL-3.0-only
// CLOCK_UPTIME_RAW is mach_absolute_time in other units, the time base of ScreenCaptureKit's time stamps.
#include <mach/mach_time.h>
#include <time.h>

#include "ed/host/clock.h"

namespace ed::host {

std::uint64_t qpcToUs(std::int64_t ticks) noexcept {
    static const mach_timebase_info_data_t base = [] {
        mach_timebase_info_data_t info{};
        mach_timebase_info(&info);
        return info;
    }();
    return static_cast<std::uint64_t>(static_cast<unsigned __int128>(ticks) * base.numer / base.denom / 1000);
}

std::uint64_t qpcNowUs() noexcept { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000; }

}  // namespace ed::host
