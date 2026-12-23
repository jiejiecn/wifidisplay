// SPDX-License-Identifier: GPL-3.0-only
// Screen capture (docs/02-architecture.md section 3.2, ADR-002).
//
// Threading: an IFrameSource is used by one thread at a time. acquire() and IEncoder::encode() of the frames
// share the D3D11 immediate context, so call both from the same (media) thread.
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "ed/host/gpu.h"

namespace ed::host {

using Microsoft::WRL::ComPtr;

struct CapturedFrame {
    // BGRA, desktop orientation, mouse pointer included. Owned by the source and overwritten by the next
    // acquire(); copy it to keep it.
    ComPtr<ID3D11Texture2D> texture;
    // QPC microseconds (ed/host/clock.h). Changed frame: when the desktop was presented (or the pointer
    // moved). Unchanged frame: the time of the acquire() call, as the content is still current then.
    std::uint64_t captureUs = 0;
    bool changed = false;  // false: same picture as the previous frame
};

struct IFrameSource {
    virtual ~IFrameSource() = default;
    virtual bool start(const OutputInfo& output, std::string* err) = 0;
    // Returns as soon as the picture changes, or after timeoutMs with the last frame (changed == false).
    // Also the last frame while duplication is lost (mode change, secure desktop) and being re-created.
    // Empty only when no frame has been captured yet.
    virtual std::optional<CapturedFrame> acquire(int timeoutMs) = 0;
    // Device of the captured textures (on the output's adapter); null before start().
    virtual ID3D11Device* device() = 0;
    // True while the output cannot be captured and acquire() repeats the last frame.
    virtual bool lost() const { return false; }
};

std::unique_ptr<IFrameSource> createDxgiFrameSource();

}  // namespace ed::host
