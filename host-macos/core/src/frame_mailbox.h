// SPDX-License-Identifier: GPL-3.0-only
// The newest captured picture, handed from the capture queue to the media thread with the semantics of
// IFrameSource::acquire().
#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>

#include "ed/host/clock.h"
#include "ed/host/frame_source.h"

namespace ed::host::mac {

class FrameMailbox {
public:
    // Only the newest is kept. ScreenCaptureKit's time stamps can lie a little ahead of now: latencies
    // are measured from captureUs, so it is clamped.
    void put(FrameTexture texture, std::uint64_t captureUs) {
        {
            std::lock_guard lock(mutex_);
            texture_ = std::move(texture);
            captureUs_ = std::min(captureUs, qpcNowUs());
            fresh_ = true;
        }
        arrived_.notify_all();
    }

    std::optional<CapturedFrame> take(int timeoutMs) {
        std::unique_lock lock(mutex_);
        arrived_.wait_for(lock, std::chrono::milliseconds(std::max(timeoutMs, 0)), [this] { return fresh_; });
        if (!texture_) return std::nullopt;
        CapturedFrame frame;
        frame.texture = texture_;
        frame.changed = fresh_;
        frame.captureUs = fresh_ ? captureUs_ : qpcNowUs();
        fresh_ = false;
        return frame;
    }

    void clear() {
        std::lock_guard lock(mutex_);
        texture_ = {};
        fresh_ = false;
    }

private:
    std::mutex mutex_;
    std::condition_variable arrived_;
    FrameTexture texture_;
    std::uint64_t captureUs_ = 0;
    bool fresh_ = false;
};

}  // namespace ed::host::mac
