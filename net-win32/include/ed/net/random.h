// SPDX-License-Identifier: GPL-3.0-only
// System random numbers (CNG, Windows 7 SP1 compatible; arc4random on macOS).
#pragma once

#include <cstdint>
#include <span>

namespace ed::net {

// Fills `out` from the system preferred RNG; false on failure. Thread safe. Usable as
// ed::crypto::RandomFn.
bool randomBytes(std::span<std::uint8_t> out);

}  // namespace ed::net
