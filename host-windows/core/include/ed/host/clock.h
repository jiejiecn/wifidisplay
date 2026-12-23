// SPDX-License-Identifier: GPL-3.0-only
// Time base of captureUs / encodedUs.
#pragma once

#include <cstdint>

namespace ed::host {

// QueryPerformanceCounter ticks converted to microseconds (monotonic).
std::uint64_t qpcToUs(std::int64_t ticks) noexcept;
std::uint64_t qpcNowUs() noexcept;

}  // namespace ed::host
