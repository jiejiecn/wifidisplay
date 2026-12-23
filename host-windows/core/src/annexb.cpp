// SPDX-License-Identifier: GPL-3.0-only
#include "annexb.h"

namespace ed::host {

namespace {
constexpr int kIdr = 5;
constexpr int kSps = 7;
constexpr int kPps = 8;
constexpr int kDelimiter = 9;

using Bits = std::vector<bool>;

// Reads an SPS bit by bit; running past the end leaves ok() false.
class BitReader {
public:
    explicit BitReader(const Bits& bits) : bits_(bits) {}
    std::uint32_t u(int count) {
        std::uint32_t value = 0;
        while (count-- > 0) {
            if (position_ >= bits_.size()) {
                ok_ = false;
                return 0;
            }
            value = (value << 1) | static_cast<std::uint32_t>(bits_[position_++]);
        }
        return value;
    }
    std::uint32_t ue() {
        int zeros = 0;
        while (ok_ && u(1) == 0)
            if (++zeros > 31) ok_ = false;
        return ok_ ? (1u << zeros) - 1 + u(zeros) : 0;
    }
    std::int32_t se() {
        const std::uint32_t k = ue();
        return (k & 1) ? static_cast<std::int32_t>(k / 2 + 1) : -static_cast<std::int32_t>(k / 2);
    }
    bool ok() const { return ok_; }
    std::size_t position() const { return position_; }

private:
    const Bits& bits_;
    std::size_t position_ = 0;
    bool ok_ = true;
};

void put(Bits& out, std::uint32_t value, int count) {
    while (count-- > 0) out.push_back((value >> count) & 1);
}

// Advances the reader up to vui_parameters_present_flag.
void skipToVui(BitReader& r) {
    const std::uint32_t profile = r.u(8);
    r.u(16);  // constraint flags, level
    r.ue();   // seq_parameter_set_id
    if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 || profile == 83 ||
        profile == 86 || profile == 118 || profile == 128) {
        const std::uint32_t chroma = r.ue();
        if (chroma == 3) r.u(1);
        r.ue();
        r.ue();
        r.u(1);
        if (r.u(1)) {  // scaling matrices
            for (int list = 0; list < (chroma == 3 ? 12 : 8) && r.ok(); ++list) {
                if (!r.u(1)) continue;
                int last = 8, next = 8;
                for (int i = 0; i < (list < 6 ? 16 : 64) && r.ok(); ++i) {
                    if (next != 0) next = (last + r.se() + 256) % 256;
                    last = next != 0 ? next : last;
                }
            }
        }
    }
    r.ue();  // log2_max_frame_num_minus4
    const std::uint32_t order = r.ue();
    if (order == 0) {
        r.ue();
    } else if (order == 1) {
        r.u(1);
        r.se();
        r.se();
        for (std::uint32_t i = r.ue(); i > 0 && r.ok(); --i) r.se();
    }
    r.ue();  // max_num_ref_frames
    r.u(1);
    r.ue();  // width
    r.ue();  // height
    if (!r.u(1)) r.u(1);
    r.u(1);
    if (r.u(1))
        for (int i = 0; i < 4; ++i) r.ue();  // cropping
}
}  // namespace

std::vector<NalUnit> splitAnnexB(std::span<const std::uint8_t> data) {
    std::vector<NalUnit> units;
    for (std::size_t i = 0; i + 3 < data.size(); ++i) {
        if (data[i] != 0 || data[i + 1] != 0 || data[i + 2] != 1) continue;
        const std::size_t start = (i > 0 && data[i - 1] == 0) ? i - 1 : i;
        if (!units.empty()) units.back().size = start - units.back().offset;
        units.push_back({start, data.size() - start, data[i + 3] & 0x1F});
        i += 2;
    }
    return units;
}

std::vector<std::uint8_t> withBt709Vui(std::span<const std::uint8_t> sps) {
    const std::vector<std::uint8_t> original(sps.begin(), sps.end());
    std::size_t header = 0;
    while (header < sps.size() && sps[header] == 0) ++header;
    header += 2;  // the 01 of the start code and the NAL header byte
    if (header >= sps.size() || (sps[header - 1] & 0x1F) != kSps) return original;

    // Payload without emulation prevention bytes, as bits, up to the stop bit.
    Bits bits;
    int zeros = 0;
    for (std::size_t i = header; i < sps.size(); ++i) {
        if (zeros >= 2 && sps[i] == 3) {
            zeros = 0;
            continue;
        }
        zeros = sps[i] == 0 ? zeros + 1 : 0;
        put(bits, sps[i], 8);
    }
    while (!bits.empty() && !bits.back()) bits.pop_back();
    if (bits.empty()) return original;
    bits.pop_back();

    BitReader r(bits);
    skipToVui(r);
    const std::size_t vuiFlag = r.position();
    const bool hasVui = r.u(1) != 0;
    std::size_t keep = vuiFlag, resume = bits.size();
    if (hasVui) {
        if (r.u(1) && r.u(8) == 255) r.u(32);  // aspect ratio
        if (r.u(1)) r.u(1);                    // overscan
        keep = r.position();
        if (r.u(1)) {  // video_signal_type
            r.u(4);
            if (r.u(1)) r.u(24);
        }
        resume = r.position();
    }
    if (!r.ok()) return original;

    Bits out(bits.begin(), bits.begin() + static_cast<std::ptrdiff_t>(keep));
    if (!hasVui) put(out, 0b100, 3);  // VUI present, no aspect ratio, no overscan
    put(out, 1, 1);                   // video_signal_type_present
    put(out, 5, 3);                   // unspecified video format
    put(out, 0, 1);                   // limited range
    put(out, 1, 1);                   // colour_description_present
    put(out, 0x010101, 24);           // BT.709 primaries, transfer, matrix
    if (hasVui)
        out.insert(out.end(), bits.begin() + static_cast<std::ptrdiff_t>(resume), bits.end());
    else
        put(out, 0, 6);  // no chroma location, timing, HRD (x2), picture structure, restrictions
    out.push_back(true);
    while (out.size() % 8) out.push_back(false);

    std::vector<std::uint8_t> result(sps.begin(), sps.begin() + static_cast<std::ptrdiff_t>(header));
    zeros = 0;
    for (std::size_t i = 0; i < out.size(); i += 8) {
        std::uint8_t byte = 0;
        for (std::size_t b = 0; b < 8; ++b) byte = static_cast<std::uint8_t>((byte << 1) | (out[i + b] ? 1 : 0));
        if (zeros >= 2 && byte <= 3) {
            result.push_back(3);
            zeros = 0;
        }
        zeros = byte == 0 ? zeros + 1 : 0;
        result.push_back(byte);
    }
    return result;
}

void ParameterSets::remember(std::span<const std::uint8_t> data) {
    for (const NalUnit& unit : splitAnnexB(data)) {
        const auto bytes = data.subspan(unit.offset, unit.size);
        if (unit.type == kSps) sps_ = withBt709Vui(bytes);
        if (unit.type == kPps) pps_.assign(bytes.begin(), bytes.end());
    }
}

bool ParameterSets::complete(std::vector<std::uint8_t>& accessUnit) {
    remember(accessUnit);
    // Replace the encoder's SPS by the completed one.
    for (const NalUnit& unit : splitAnnexB(accessUnit)) {
        if (unit.type != kSps) continue;
        const auto begin = accessUnit.begin() + static_cast<std::ptrdiff_t>(unit.offset);
        const auto at = accessUnit.erase(begin, begin + static_cast<std::ptrdiff_t>(unit.size));
        accessUnit.insert(at, sps_.begin(), sps_.end());
        break;
    }
    bool idr = false, sps = false, pps = false;
    std::size_t insertAt = 0;
    for (const NalUnit& unit : splitAnnexB(accessUnit)) {
        idr |= unit.type == kIdr;
        sps |= unit.type == kSps;
        pps |= unit.type == kPps;
        if (unit.type == kDelimiter && unit.offset == 0) insertAt = unit.size;  // the delimiter stays first
    }
    if (idr && (!sps || !pps)) {
        std::vector<std::uint8_t> sets;
        if (!sps) sets = sps_;
        if (!pps) sets.insert(sets.end(), pps_.begin(), pps_.end());
        accessUnit.insert(accessUnit.begin() + static_cast<std::ptrdiff_t>(insertAt), sets.begin(), sets.end());
    }
    return idr;
}

}  // namespace ed::host
