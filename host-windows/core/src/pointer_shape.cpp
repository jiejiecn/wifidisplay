// SPDX-License-Identifier: GPL-3.0-only
#include "pointer_shape.h"

#include <dxgi1_2.h>

#include <cstring>

namespace ed::host {

PointerImage decodePointerShape(unsigned type, int width, int height, int pitch,
                                std::span<const std::uint8_t> data) {
    PointerImage image;
    if (width <= 0 || height <= 0 || pitch <= 0 || width > 1024 || height > 2048 ||
        data.size() < static_cast<size_t>(pitch) * static_cast<size_t>(height))
        return image;

    const bool mono = type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME;
    const bool masked = type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MASKED_COLOR;
    if (!mono && !masked && type != DXGI_OUTDUPL_POINTER_SHAPE_TYPE_COLOR) return image;
    if (mono ? pitch < (width + 7) / 8 : pitch < width * 4) return image;

    image.width = width;
    image.height = mono ? height / 2 : height;
    image.hasXor = mono || masked;
    image.bgra.assign(static_cast<size_t>(image.width) * image.height * 4, 0);

    for (int y = 0; y < image.height; ++y) {
        std::uint8_t* out = image.bgra.data() + static_cast<size_t>(y) * image.width * 4;
        const std::uint8_t* row = data.data() + static_cast<size_t>(y) * pitch;
        for (int x = 0; x < image.width; ++x, out += 4) {
            if (mono) {
                // AND mask on top of the XOR mask, one bit per pixel, most significant first.
                const std::uint8_t bit = static_cast<std::uint8_t>(0x80 >> (x % 8));
                const bool andBit = (row[x / 8] & bit) != 0;
                const bool xorBit = (row[x / 8 + static_cast<size_t>(image.height) * pitch] & bit) != 0;
                const std::uint8_t colour = xorBit ? 255 : 0;
                out[0] = out[1] = out[2] = colour;
                out[3] = !andBit ? PointerImage::kOpaque : xorBit ? PointerImage::kXor : PointerImage::kTransparent;
            } else {
                std::memcpy(out, row + static_cast<size_t>(x) * 4, 4);
                if (masked) {
                    // Mask byte 0: replace the screen pixel. 0xFF: XOR with it (black changes nothing).
                    if (out[3] == 0)
                        out[3] = PointerImage::kOpaque;
                    else
                        out[3] = (out[0] | out[1] | out[2]) ? PointerImage::kXor : PointerImage::kTransparent;
                }
            }
        }
    }
    return image;
}

}  // namespace ed::host
