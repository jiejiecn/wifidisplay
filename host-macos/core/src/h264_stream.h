// SPDX-License-Identifier: GPL-3.0-only
// VideoToolbox's AVCC output (length-prefixed NAL units) as Annex-B. Pure.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ed::host::mac {

// Appends the NAL units of `avcc`, each behind a 4-byte start code. False: the lengths do not add up.
bool appendAnnexB(std::span<const std::uint8_t> avcc, int lengthSize, std::vector<std::uint8_t>& out);
// Appends one NAL unit behind a start code.
void appendNal(std::span<const std::uint8_t> nal, std::vector<std::uint8_t>& out);

}  // namespace ed::host::mac
