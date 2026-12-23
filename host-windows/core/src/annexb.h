// SPDX-License-Identifier: GPL-3.0-only
// The little Annex-B handling the encoder needs.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ed::host {

struct NalUnit {
    std::size_t offset = 0;  // of the start code
    std::size_t size = 0;    // including the start code
    int type = 0;
};

std::vector<NalUnit> splitAnnexB(std::span<const std::uint8_t> data);

// The SPS NAL (with start code) with its VUI stating BT.709, limited range; unchanged when it cannot be parsed.
// Neither the Intel nor the Microsoft encoder writes the colour description itself.
std::vector<std::uint8_t> withBt709Vui(std::span<const std::uint8_t> sps);

// Keeps the latest SPS (with the colour description added) and PPS and puts them in front of an IDR access unit
// that lacks them.
class ParameterSets {
public:
    void remember(std::span<const std::uint8_t> data);
    // Returns true when the access unit is an IDR.
    bool complete(std::vector<std::uint8_t>& accessUnit);

private:
    std::vector<std::uint8_t> sps_;
    std::vector<std::uint8_t> pps_;
};

}  // namespace ed::host
