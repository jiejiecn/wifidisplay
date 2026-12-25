// SPDX-License-Identifier: GPL-3.0-only
// H.264 encoding on Media Foundation (docs/02-architecture.md sections 3.1 and 3.2, ADR-007).
//
// Threading: configure() and encode() belong to the media thread (the one that calls acquire()).
// requestIdr(), setBitrate(), active(), setLowLatencyMode() and lowLatencyActive() may be called from any thread.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ed/codec/codec_options.h"
#include "ed/host/frame_source.h"

namespace ed::host {

struct EncodeConfig {
    codec::EncoderKind encoder = codec::EncoderKind::Auto;
    std::optional<LUID> gpu;  // empty = automatic
    int width = 1920;         // even; the picture is scaled to fit and letterboxed
    int height = 1080;        // even
    int fps = codec::kDefaultFps;
    int kbps = codec::kDefaultKbps;
};

struct EncodedFrame {
    std::vector<std::uint8_t> annexB;  // one access unit; SPS and PPS precede every IDR
    bool keyframe = false;             // IDR
    std::uint64_t captureUs = 0;       // of the CapturedFrame it was made from
    std::uint64_t encodedUs = 0;
};

struct IEncoder {
    virtual ~IEncoder() = default;
    // Picks and opens an encoder (encoderAttemptOrder). `source` is the device of the frames to come.
    virtual bool configure(FrameDevice* source, const EncodeConfig& config, std::string* err) = 0;
    // Encodes one frame; the sink is called on this thread before encode() returns. A failing encoder is
    // replaced by the next one of the attempt order. False: no encoder can encode this frame.
    virtual bool encode(const CapturedFrame& frame, const std::function<void(EncodedFrame&&)>& sink) = 0;
    virtual void requestIdr() = 0;            // applies to the next encode()
    // Applies to the next encode(); false: value out of range. With Quick Sync the stream restarts with an IDR.
    virtual bool setBitrate(int kbps) = 0;
    virtual codec::EncoderKind active() const = 0;  // Auto while none is open
    // The open encoder runs on another adapter than the source (frames go through system memory). Any thread.
    virtual bool crossAdapter() const { return false; }
    // Low latency mode (section 3.5). Applies from the next encode(); never reopens the encoder or forces an IDR.
    virtual void setLowLatencyMode(bool /*on*/) {}
    // The extra GPU task really was submitted before the last frame. Any thread.
    virtual bool lowLatencyActive() const { return false; }
};

#ifdef _WIN32
std::unique_ptr<IEncoder> createMfEncoder();
#else
std::unique_ptr<IEncoder> createVideoToolboxEncoder();
#endif

}  // namespace ed::host
