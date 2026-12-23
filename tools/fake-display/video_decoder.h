// SPDX-License-Identifier: GPL-3.0-only
// H.264 Annex-B to pictures on VideoToolbox, one access unit at a time.
#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace ed::fake {

class VideoDecoder {
 public:
    VideoDecoder();
    ~VideoDecoder();
    VideoDecoder(const VideoDecoder&) = delete;
    VideoDecoder& operator=(const VideoDecoder&) = delete;

    // Decodes and waits. A keyframe carries its SPS and PPS; before the first one nothing decodes.
    bool decode(std::span<const std::uint8_t> annexB, std::string* error);
    // Of the last picture; 0 before the first one.
    int width() const;
    int height() const;
    // A sample of the last picture's luma: differs when the picture changed.
    std::uint64_t fingerprint() const;
    bool savePng(const std::string& path, std::string* error) const;

 private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ed::fake
