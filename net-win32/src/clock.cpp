// SPDX-License-Identifier: GPL-3.0-only
#include "ed/net/clock.h"

#include <windows.h>

namespace ed::net {

std::uint64_t nowUs() {
    static const std::uint64_t frequency = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return static_cast<std::uint64_t>(f.QuadPart);
    }();
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    const auto c = static_cast<std::uint64_t>(counter.QuadPart);
    // Split to avoid overflowing c * 1e6.
    return c / frequency * 1'000'000u + c % frequency * 1'000'000u / frequency;
}

}  // namespace ed::net
