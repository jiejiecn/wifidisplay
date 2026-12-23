// SPDX-License-Identifier: GPL-3.0-only
// Converts the three DXGI pointer shape types into one BGRA image (no GPU involved).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ed::host {

struct PointerImage {
    int width = 0;
    int height = 0;
    // false: straight alpha blending. true: per pixel alpha is one of the values below.
    bool hasXor = false;
    std::vector<std::uint8_t> bgra;  // width * height * 4

    static constexpr std::uint8_t kTransparent = 0;
    static constexpr std::uint8_t kXor = 128;  // screen XOR colour
    static constexpr std::uint8_t kOpaque = 255;
};

// `type` is a DXGI_OUTDUPL_POINTER_SHAPE_TYPE; `height` is the reported one (twice the pointer height for
// monochrome shapes). Returns an empty image for data that does not fit.
PointerImage decodePointerShape(unsigned type, int width, int height, int pitch, std::span<const std::uint8_t> data);

}  // namespace ed::host
