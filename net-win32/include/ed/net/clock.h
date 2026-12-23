// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>

namespace ed::net {

// Monotonic microseconds from QueryPerformanceCounter. The epoch is arbitrary (system start).
std::uint64_t nowUs();

}  // namespace ed::net
