// SPDX-License-Identifier: GPL-3.0-only
// Encoder / decoder selection (docs/02-architecture.md section 3.1). Pure functions, no UI text.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ed::codec {

// Defaults of a new screen (R4), and the frame rates a screen offers.
inline constexpr int kDefaultFps = 60;
inline constexpr int kDefaultKbps = 10'000;
inline constexpr std::array<int, 3> kFrameRates{30, 60, 75};

enum class GpuVendor { Other, Nvidia, Intel, Amd };

GpuVendor vendorFromPciId(std::uint32_t pciVendorId) noexcept;

enum class EncoderKind { Auto, Nvenc, Qsv, Amf, SystemHardware, Software };
enum class DecoderKind { Auto, Hardware, Software };

// Config ids. An unknown id reads back as Auto.
std::string_view toId(EncoderKind kind) noexcept;
std::string_view toId(DecoderKind kind) noexcept;
EncoderKind encoderKindFromId(std::string_view id) noexcept;
DecoderKind decoderKindFromId(std::string_view id) noexcept;

// Selectable items in table order, Auto first. `vendors` holds the selected GPU, or all GPUs of the
// machine (in enumeration order) when the GPU choice is "automatic".
std::vector<EncoderKind> availableEncoders(std::span<const GpuVendor> vendors);
std::vector<DecoderKind> availableDecoders(bool hasHardwareGpu);

// Concrete kinds (never Auto) to try in order. An available `preferred` comes first, followed by the
// rest of the automatic order; Auto or an unavailable kind gives the automatic order.
std::vector<EncoderKind> encoderAttemptOrder(EncoderKind preferred,
                                             std::span<const GpuVendor> vendors);
std::vector<DecoderKind> decoderAttemptOrder(DecoderKind preferred, bool hasHardwareGpu);

// The selection itself when it is available, Auto otherwise.
EncoderKind sanitizeEncoder(EncoderKind selected, std::span<const GpuVendor> vendors);
DecoderKind sanitizeDecoder(DecoderKind selected, bool hasHardwareGpu);

}  // namespace ed::codec
