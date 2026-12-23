// SPDX-License-Identifier: GPL-3.0-only
#include <time.h>

#include "ed/net/clock.h"

namespace ed::net {

// The same time base as ed::host::qpcNowUs() and the capture timestamps (docs/06-macos-host-tasks.md).
std::uint64_t nowUs() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1'000; }

}  // namespace ed::net
