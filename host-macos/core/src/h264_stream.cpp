// SPDX-License-Identifier: GPL-3.0-only
#include "h264_stream.h"

namespace ed::host::mac {

void appendNal(std::span<const std::uint8_t> nal, std::vector<std::uint8_t>& out) {
    out.insert(out.end(), {0, 0, 0, 1});
    out.insert(out.end(), nal.begin(), nal.end());
}

bool appendAnnexB(std::span<const std::uint8_t> avcc, int lengthSize, std::vector<std::uint8_t>& out) {
    if (lengthSize < 1 || lengthSize > 4) return false;
    const auto prefix = static_cast<std::size_t>(lengthSize);
    while (!avcc.empty()) {
        if (avcc.size() < prefix) return false;
        std::size_t length = 0;
        for (std::size_t i = 0; i < prefix; ++i) length = (length << 8) | avcc[i];
        if (length == 0 || length > avcc.size() - prefix) return false;
        appendNal(avcc.subspan(prefix, length), out);
        avcc = avcc.subspan(prefix + length);
    }
    return true;
}

}  // namespace ed::host::mac
