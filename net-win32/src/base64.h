// SPDX-License-Identifier: GPL-3.0-only
// Internal base64 (RFC 4648, with padding) for the identity and trust files.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ed::net::detail {

std::string base64Encode(std::span<const std::uint8_t> data);
std::optional<std::vector<std::uint8_t>> base64Decode(std::string_view text);

}  // namespace ed::net::detail
