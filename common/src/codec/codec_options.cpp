// SPDX-License-Identifier: GPL-3.0-only
#include "ed/codec/codec_options.h"

#include <algorithm>

namespace ed::codec {

namespace {

template <class T>
bool contains(const std::vector<T>& v, T x) {
    return std::find(v.begin(), v.end(), x) != v.end();
}

// Moves an available preferred kind to the front of the automatic order.
template <class T>
std::vector<T> preferredFirst(std::vector<T> order, T preferred) {
    const auto it = std::find(order.begin(), order.end(), preferred);
    if (it != order.end()) std::rotate(order.begin(), it, it + 1);
    return order;
}

// Vendor encoder of a GPU, Auto when it has none.
EncoderKind vendorEncoder(GpuVendor vendor) noexcept {
    switch (vendor) {
        case GpuVendor::Nvidia:
            return EncoderKind::Nvenc;
        case GpuVendor::Intel:
            return EncoderKind::Qsv;
        case GpuVendor::Amd:
            return EncoderKind::Amf;
        case GpuVendor::Other:
            break;
    }
    return EncoderKind::Auto;
}

// Vendor encoders in GPU order, then the system hardware encoder, then software.
std::vector<EncoderKind> autoEncoderOrder(std::span<const GpuVendor> vendors) {
    std::vector<EncoderKind> order;
    for (GpuVendor v : vendors) {
        const EncoderKind k = vendorEncoder(v);
        if (k != EncoderKind::Auto && !contains(order, k)) order.push_back(k);
    }
    if (!order.empty()) order.push_back(EncoderKind::SystemHardware);
    order.push_back(EncoderKind::Software);
    return order;
}

std::vector<DecoderKind> autoDecoderOrder(bool hasHardwareGpu) {
    if (hasHardwareGpu) return {DecoderKind::Hardware, DecoderKind::Software};
    return {DecoderKind::Software};
}

}  // namespace

GpuVendor vendorFromPciId(std::uint32_t pciVendorId) noexcept {
    switch (pciVendorId) {
        case 0x10DE:
            return GpuVendor::Nvidia;
        case 0x8086:
            return GpuVendor::Intel;
        case 0x1002:
        case 0x1022:
            return GpuVendor::Amd;
        default:
            return GpuVendor::Other;
    }
}

std::string_view toId(EncoderKind kind) noexcept {
    switch (kind) {
        case EncoderKind::Auto:
            break;
        case EncoderKind::Nvenc:
            return "nvenc";
        case EncoderKind::Qsv:
            return "qsv";
        case EncoderKind::Amf:
            return "amf";
        case EncoderKind::SystemHardware:
            return "mft";
        case EncoderKind::Software:
            return "software";
    }
    return "auto";
}

std::string_view toId(DecoderKind kind) noexcept {
    switch (kind) {
        case DecoderKind::Auto:
            break;
        case DecoderKind::Hardware:
            return "hardware";
        case DecoderKind::Software:
            return "software";
    }
    return "auto";
}

EncoderKind encoderKindFromId(std::string_view id) noexcept {
    for (EncoderKind k : {EncoderKind::Nvenc, EncoderKind::Qsv, EncoderKind::Amf,
                          EncoderKind::SystemHardware, EncoderKind::Software})
        if (toId(k) == id) return k;
    return EncoderKind::Auto;
}

DecoderKind decoderKindFromId(std::string_view id) noexcept {
    for (DecoderKind k : {DecoderKind::Hardware, DecoderKind::Software})
        if (toId(k) == id) return k;
    return DecoderKind::Auto;
}

std::vector<EncoderKind> availableEncoders(std::span<const GpuVendor> vendors) {
    const std::vector<EncoderKind> usable = autoEncoderOrder(vendors);
    std::vector<EncoderKind> list{EncoderKind::Auto};
    for (EncoderKind k : {EncoderKind::Nvenc, EncoderKind::Qsv, EncoderKind::Amf,
                          EncoderKind::SystemHardware, EncoderKind::Software})
        if (contains(usable, k)) list.push_back(k);
    return list;
}

std::vector<DecoderKind> availableDecoders(bool hasHardwareGpu) {
    std::vector<DecoderKind> list = autoDecoderOrder(hasHardwareGpu);
    list.insert(list.begin(), DecoderKind::Auto);
    return list;
}

std::vector<EncoderKind> encoderAttemptOrder(EncoderKind preferred,
                                             std::span<const GpuVendor> vendors) {
    return preferredFirst(autoEncoderOrder(vendors), preferred);
}

std::vector<DecoderKind> decoderAttemptOrder(DecoderKind preferred, bool hasHardwareGpu) {
    return preferredFirst(autoDecoderOrder(hasHardwareGpu), preferred);
}

EncoderKind sanitizeEncoder(EncoderKind selected, std::span<const GpuVendor> vendors) {
    return contains(availableEncoders(vendors), selected) ? selected : EncoderKind::Auto;
}

DecoderKind sanitizeDecoder(DecoderKind selected, bool hasHardwareGpu) {
    return contains(availableDecoders(hasHardwareGpu), selected) ? selected : DecoderKind::Auto;
}

}  // namespace ed::codec
