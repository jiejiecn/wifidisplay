// SPDX-License-Identifier: GPL-3.0-only
// The few platform types in the Host's shared interfaces (docs/02-architecture.md section 3.4).
#pragma once

#ifdef _WIN32

#include <windows.h>

#include <d3d11.h>
#include <wrl/client.h>

namespace ed::host {

using FrameTexture = Microsoft::WRL::ComPtr<ID3D11Texture2D>;
using FrameDevice = ID3D11Device;

}  // namespace ed::host

#else

#include <CoreVideo/CVPixelBuffer.h>

#include <cstdint>
#include <utility>

// The Windows names the shared sources use, with the same fields.
using LONG = std::int32_t;
struct LUID {
    std::uint32_t LowPart;
    std::int32_t HighPart;
};
struct POINT {
    LONG x, y;
};
struct RECT {
    LONG left, top, right, bottom;
};

namespace ed::host {

// Holds one reference to a CVPixelBuffer. Users link CoreVideo.
class FrameTexture {
 public:
    FrameTexture() = default;
    explicit FrameTexture(CVPixelBufferRef buffer) : buffer_(CVPixelBufferRetain(buffer)) {}
    FrameTexture(const FrameTexture& other) : buffer_(CVPixelBufferRetain(other.buffer_)) {}
    FrameTexture(FrameTexture&& other) noexcept : buffer_(std::exchange(other.buffer_, nullptr)) {}
    FrameTexture& operator=(FrameTexture other) noexcept {  // by value: copy and move
        std::swap(buffer_, other.buffer_);
        return *this;
    }
    ~FrameTexture() { CVPixelBufferRelease(buffer_); }

    CVPixelBufferRef get() const { return buffer_; }
    explicit operator bool() const { return buffer_ != nullptr; }

 private:
    CVPixelBufferRef buffer_ = nullptr;
};

// The GPU device of captured frames has no counterpart here: device() returns nullptr.
class FrameDevice;

}  // namespace ed::host

#endif
