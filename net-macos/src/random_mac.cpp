// SPDX-License-Identifier: GPL-3.0-only
#include <stdlib.h>

#include "ed/net/random.h"

namespace ed::net {

bool randomBytes(std::span<std::uint8_t> out) {
    arc4random_buf(out.data(), out.size());  // cannot fail
    return true;
}

}  // namespace ed::net
