// SPDX-License-Identifier: GPL-3.0-only
#include "ed/net/random.h"

#include <windows.h>

#include <bcrypt.h>

#include <algorithm>

namespace ed::net {

bool randomBytes(std::span<std::uint8_t> out) {
    while (!out.empty()) {
        const auto n = static_cast<ULONG>(std::min<std::size_t>(out.size(), 1u << 20));
        if (BCryptGenRandom(nullptr, out.data(), n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
            return false;
        out = out.subspan(n);
    }
    return true;
}

}  // namespace ed::net
