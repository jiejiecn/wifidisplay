// SPDX-License-Identifier: GPL-3.0-only
// H.264 decoding through the Microsoft H.264 Decoder MFT (docs/adr/0007-media-foundation-codecs.md).
//
// Threading: an IDecoder is not thread-safe. Create, configure, decode and destroy it from one thread
// (normally the decode/present thread). The sink runs synchronously inside decode().
#pragma once

#include <windows.h>

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "ed/codec/codec_options.h"

namespace ed::display {

struct AdapterInfo {
  std::wstring name;
  codec::GpuVendor vendor = codec::GpuVendor::Other;
  LUID luid{};
};

// Hardware adapters in DXGI order, deduplicated as in docs/02-architecture.md §3.1.
std::vector<AdapterInfo> enumerateAdapters();

struct DecodeConfig {
  codec::DecoderKind decoder = codec::DecoderKind::Auto;
  std::optional<LUID> gpu;  // hardware decoding only; empty = the default adapter
  int width = 1920;         // expected size; the stream's own size wins
  int height = 1080;
};

// One decoded NV12 picture (BT.709 limited range). Either `texture` (hardware) or `y`/`uv` (software)
// is set. Copies share ownership of the underlying decoder buffer through `hold`: a frame may be kept
// after the sink returns, but keep at most one so the decoder's surface pool does not run dry, and drop
// it before the decoder is destroyed.
struct DecodedFrame {
  int width = 0;  // visible size, cropping already taken into account
  int height = 0;
  std::int64_t tag = 0;  // the tag passed to decode() with this picture's access unit

  Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
  UINT arraySlice = 0;

  const std::uint8_t* y = nullptr;  // first visible luma row
  const std::uint8_t* uv = nullptr;
  int stride = 0;  // bytes per row of both planes

  int cropX = 0;  // origin of the visible picture inside `texture` (hardware only)
  int cropY = 0;

  std::shared_ptr<void> hold;
};

using DecodedSink = std::function<void(const DecodedFrame&)>;

struct IDecoder {
  virtual ~IDecoder() = default;

  // Tries the kinds of codec::decoderAttemptOrder in turn. False (with `err`) when all of them fail.
  // May be called again to start over (new session, new GPU choice).
  virtual bool configure(const DecodeConfig& config, std::string* err) = 0;

  // Submits one Annex-B access unit. Decoding starts at a keyframe (with SPS/PPS).
  // False means the picture is lost and the caller should request a keyframe: corrupt input, a delta
  // frame while waiting for a keyframe, or a decoder failure (after which the next kind may be active).
  // Damaged data that still parses is concealed by the MFT without any error, so loss must also be
  // detected by the network layer.
  virtual bool decode(std::span<const std::uint8_t> annexB, bool keyframe, std::int64_t tag,
                      const DecodedSink& sink) = 0;

  // The kind actually in use; Auto when not configured.
  virtual codec::DecoderKind active() const = 0;
};

std::unique_ptr<IDecoder> createDecoder();

}  // namespace ed::display
