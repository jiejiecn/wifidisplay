// SPDX-License-Identifier: GPL-3.0-only
// H.264 on VideoToolbox (ADR-008): real time, no B frames, one frame in, one frame out. encode() waits for
// the output, so it is delivered before it returns. Keyframes are those asked for plus one every 10 s.
#import <CoreMedia/CoreMedia.h>
#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>

#include "annexb.h"
#include "ed/host/clock.h"
#include "ed/host/encoder.h"
#include "ed/log/log.h"
#include "h264_stream.h"
#include "test_hooks.h"

namespace ed::host {
namespace {

using codec::EncoderKind;

constexpr std::uint64_t kIdrIntervalUs = 10'000'000;
constexpr int kMinKbps = 100;
constexpr int kMaxKbps = 200'000;
constexpr std::int64_t kOutputTimeoutNs = NSEC_PER_SEC;
// Hardware sessions use low-latency rate control, and nothing else. Without it a session holds a frame back
// (encode() has to deliver before it returns), and finishing each one with CompleteFrames turns every frame
// into an IDR (measured on Intel). Where it is not offered, the software encoder takes over.
constexpr bool kLowLatencyDefault = true;

bool fail(std::string* err, std::string text) {
    if (err) *err = std::move(text);
    return false;
}

std::string kindName(EncoderKind kind) { return std::string(codec::toId(kind)); }

// macOS lists only "hardware" and "software"; anything else means automatic.
std::vector<EncoderKind> attemptOrder(EncoderKind preferred) {
    if (preferred == EncoderKind::Software) return {EncoderKind::Software, EncoderKind::SystemHardware};
    return {EncoderKind::SystemHardware, EncoderKind::Software};
}

// The result of one frame; a late callback keeps it alive.
struct Output {
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    OSStatus status = noErr;
    bool dropped = false;
    std::vector<std::uint8_t> data;
};

OSStatus toAnnexB(CMSampleBufferRef sample, std::vector<std::uint8_t>& out) {
    CMFormatDescriptionRef format = CMSampleBufferGetFormatDescription(sample);
    std::size_t sets = 0;
    int lengthSize = 0;
    OSStatus status =
        CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, 0, nullptr, nullptr, &sets, &lengthSize);
    if (status != noErr) return status;
    bool sync = true;
    CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sample, false);
    if (attachments && CFArrayGetCount(attachments)) {
        auto first = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(attachments, 0));
        sync = !CFDictionaryContainsKey(first, kCMSampleAttachmentKey_NotSync);
    }
    for (std::size_t i = 0; sync && i < sets; ++i) {
        const std::uint8_t* set = nullptr;
        std::size_t size = 0;
        status = CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, i, &set, &size, nullptr, nullptr);
        if (status != noErr) return status;
        mac::appendNal({set, size}, out);
    }
    CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
    std::vector<std::uint8_t> avcc(CMBlockBufferGetDataLength(block));
    status = CMBlockBufferCopyDataBytes(block, 0, avcc.size(), avcc.data());
    if (status != noErr) return status;
    return mac::appendAnnexB(avcc, lengthSize, out) ? static_cast<OSStatus>(noErr) : static_cast<OSStatus>(kVTVideoEncoderMalfunctionErr);
}

struct Backend {
    EncoderKind kind = EncoderKind::Auto;
    VTCompressionSessionRef session = nullptr;
    bool lowLatency = false;

    Backend() = default;
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;
    ~Backend() {
        if (!session) return;
        VTCompressionSessionInvalidate(session);
        CFRelease(session);
    }

    OSStatus set(CFStringRef key, id value) const {
        return VTSessionSetProperty(session, key, (__bridge CFTypeRef)value);
    }

    bool setBitrate(int kbps) const {
        if (set(kVTCompressionPropertyKey_AverageBitRate, @(kbps * 1000)) != noErr) return false;
        // Caps bursts at 1.5 times the average per second; not every rate control takes it.
        set(kVTCompressionPropertyKey_DataRateLimits, @[ @(kbps * 1000 / 8 * 3 / 2), @1.0 ]);
        return true;
    }
};

class VideoToolboxEncoder final : public IEncoder {
public:
    bool configure(FrameDevice*, const EncodeConfig& config, std::string* err) override {
        std::lock_guard lock(mutex_);
        backend_.reset();
        order_.clear();
        active_ = EncoderKind::Auto;
        if (config.width < 64 || config.height < 64 || config.width % 2 || config.height % 2 || config.width > 4096 ||
            config.height > 4096)
            return fail(err, "unsupported picture size");
        if (config.fps < 1 || config.fps > 240) return fail(err, "unsupported frame rate");
        if (config.kbps < kMinKbps || config.kbps > kMaxKbps) return fail(err, "unsupported bit rate");
        config_ = config;
        bitrate_ = config.kbps;
        order_ = attemptOrder(config.encoder);
        std::string errors;
        @autoreleasepool {
            if (openFrom(0, errors)) return true;
        }
        order_.clear();
        return fail(err, "no encoder could be opened: " + errors);
    }

    bool encode(const CapturedFrame& frame, const std::function<void(EncodedFrame&&)>& sink) override {
        std::lock_guard lock(mutex_);
        if (!frame.texture || order_.empty()) return false;
        @autoreleasepool {
            std::string errors;
            while (backend_) {
                std::string error;
                if (encodeWith(*backend_, frame, sink, &error)) return true;
                const std::size_t next = index_ + 1;
                log::warn("encoder '{}' failed: {}", kindName(backend_->kind), error);
                // The last resort is opened again rather than given up for good.
                openFrom(std::min(next, order_.size() - 1), errors);
                if (next >= order_.size()) return false;
            }
            return openFrom(order_.size() - 1, errors) && encodeWith(*backend_, frame, sink, &errors);
        }
    }

    void requestIdr() override { idrRequested_ = true; }

    bool setBitrate(int kbps) override {
        if (kbps < kMinKbps || kbps > kMaxKbps) return false;
        bitrate_ = kbps;
        return true;
    }

    EncoderKind active() const override { return active_; }

    void failNext() { failNext_ = true; }
    void setLowLatency(bool on) { lowLatency_ = on; }
    void setCompleteFrames(bool on) { completeFrames_ = on; }

private:
    bool openFrom(std::size_t first, std::string& errors) {
        backend_.reset();
        active_ = EncoderKind::Auto;
        for (std::size_t i = first; i < order_.size(); ++i) {
            std::string error;
            auto backend = open(order_[i], lowLatency_, &error);
            if (!backend) {
                log::warn("encoder '{}' could not be opened: {}", kindName(order_[i]), error);
                errors += (errors.empty() ? "" : "; ") + kindName(order_[i]) + ": " + error;
                continue;
            }
            backend_ = std::move(backend);
            index_ = i;
            active_ = order_[i];
            idrRequested_ = true;
            sets_ = {};
            lastIdrUs_ = 0;
            log::info("encoder '{}': VideoToolbox{}, {}x{}@{} {} kbps", kindName(order_[i]),
                      backend_->lowLatency ? " low latency" : "", config_.width, config_.height, config_.fps,
                      bitrate_.load());
            return true;
        }
        return false;
    }

    std::unique_ptr<Backend> open(EncoderKind kind, bool lowLatency, std::string* err) {
        const bool hardware = kind != EncoderKind::Software;
        NSMutableDictionary* spec = [NSMutableDictionary dictionary];
        if (hardware) {
            spec[(__bridge NSString*)kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder] = @YES;
            if (lowLatency)
                spec[(__bridge NSString*)kVTVideoEncoderSpecification_EnableLowLatencyRateControl] = @YES;
        } else {
            spec[(__bridge NSString*)kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder] = @NO;
        }
        auto backend = std::make_unique<Backend>();
        backend->kind = kind;
        backend->lowLatency = hardware && lowLatency;
        OSStatus status = VTCompressionSessionCreate(nullptr, config_.width, config_.height, kCMVideoCodecType_H264,
                                                     (__bridge CFDictionaryRef)spec, nullptr, nullptr, nullptr,
                                                     nullptr, &backend->session);
        if (status != noErr) {
            fail(err, "VTCompressionSessionCreate " + std::to_string(status));
            return nullptr;
        }
        const Backend& b = *backend;
        b.set(kVTCompressionPropertyKey_RealTime, @YES);
        b.set(kVTCompressionPropertyKey_AllowFrameReordering, @NO);
        b.set(kVTCompressionPropertyKey_MaxFrameDelayCount, @0);
        if (b.set(kVTCompressionPropertyKey_ProfileLevel, (__bridge id)kVTProfileLevel_H264_High_AutoLevel) != noErr)
            b.set(kVTCompressionPropertyKey_ProfileLevel, (__bridge id)kVTProfileLevel_H264_Main_AutoLevel);
        b.set(kVTCompressionPropertyKey_ExpectedFrameRate, @(config_.fps));
        // Keyframes are forced here; the encoder's own interval only must not add any.
        b.set(kVTCompressionPropertyKey_MaxKeyFrameInterval, @(config_.fps * 3600));
        b.set(kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration, @3600);
        b.set(kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, @YES);
        b.set(kVTCompressionPropertyKey_ColorPrimaries, (__bridge id)kCVImageBufferColorPrimaries_ITU_R_709_2);
        b.set(kVTCompressionPropertyKey_TransferFunction, (__bridge id)kCVImageBufferTransferFunction_ITU_R_709_2);
        b.set(kVTCompressionPropertyKey_YCbCrMatrix, (__bridge id)kCVImageBufferYCbCrMatrix_ITU_R_709_2);
        // A picture of another shape keeps it, with black bars.
        status = b.set(kVTCompressionPropertyKey_PixelTransferProperties, @{
            (__bridge NSString*)kVTPixelTransferPropertyKey_ScalingMode : (__bridge NSString*)kVTScalingMode_Letterbox
        });
        if (status != noErr) {
            fail(err, "letterboxing refused " + std::to_string(status));
            return nullptr;
        }
        if (!b.setBitrate(bitrate_)) {
            fail(err, "bit rate refused");
            return nullptr;
        }
        status = VTCompressionSessionPrepareToEncodeFrames(b.session);
        if (status != noErr) {
            fail(err, "preparing " + std::to_string(status));
            return nullptr;
        }
        appliedKbps_ = bitrate_;
        return backend;
    }

    bool encodeWith(Backend& backend, const CapturedFrame& frame, const std::function<void(EncodedFrame&&)>& sink,
                    std::string* err) {
        if (failNext_) {
            failNext_ = false;
            return fail(err, "injected failure");
        }
        const int kbps = bitrate_;
        if (kbps != appliedKbps_) {
            if (!backend.setBitrate(kbps)) log::warn("the encoder refused {} kbps", kbps);
            appliedKbps_ = kbps;
        }
        // Strictly increasing; repeated pictures get their own time.
        const std::uint64_t now = qpcNowUs();
        const auto time = std::max<std::int64_t>(static_cast<std::int64_t>(now), lastTimeUs_ + 1);
        lastTimeUs_ = time;
        const bool idr = idrRequested_.exchange(false) || (lastIdrUs_ != 0 && now - lastIdrUs_ >= kIdrIntervalUs);
        NSDictionary* properties =
            idr ? @{(__bridge NSString*)kVTEncodeFrameOptionKey_ForceKeyFrame : @YES} : nil;

        auto output = std::make_shared<Output>();
        const CMTime pts = CMTimeMake(time, 1'000'000);
        OSStatus status = VTCompressionSessionEncodeFrameWithOutputHandler(
            backend.session, frame.texture.get(), pts, CMTimeMake(1, config_.fps),
            (__bridge CFDictionaryRef)properties, nullptr,
            ^(OSStatus result, VTEncodeInfoFlags flags, CMSampleBufferRef sample) {
                output->status = result;
                output->dropped = (flags & kVTEncodeInfo_FrameDropped) != 0;
                if (result == noErr && !output->dropped && sample) output->status = toAnnexB(sample, output->data);
                dispatch_semaphore_signal(output->done);
            });
        // The other sessions (software) hold a frame back until they are told to finish it.
        if (status == noErr && (completeFrames_ || !backend.lowLatency))
            status = VTCompressionSessionCompleteFrames(backend.session, pts);
        if (status != noErr) {
            if (idr) idrRequested_ = true;
            return fail(err, "encoding failed " + std::to_string(status));
        }
        if (dispatch_semaphore_wait(output->done, dispatch_time(DISPATCH_TIME_NOW, kOutputTimeoutNs)) != 0) {
            if (idr) idrRequested_ = true;
            return fail(err, "the encoder gave no output");
        }
        if (output->status != noErr) {
            if (idr) idrRequested_ = true;
            return fail(err, "encoding failed " + std::to_string(output->status));
        }
        if (output->dropped || output->data.empty()) {  // rate control; a keyframe asked for is still owed
            if (idr) idrRequested_ = true;
            return true;
        }
        EncodedFrame encoded;
        encoded.encodedUs = qpcNowUs();
        encoded.captureUs = frame.captureUs;
        encoded.annexB = std::move(output->data);
        encoded.keyframe = sets_.complete(encoded.annexB);
        if (encoded.keyframe) lastIdrUs_ = now;
        sink(std::move(encoded));
        return true;
    }

    mutable std::mutex mutex_;
    EncodeConfig config_;
    std::vector<EncoderKind> order_;
    std::size_t index_ = 0;
    std::unique_ptr<Backend> backend_;
    ParameterSets sets_;
    std::int64_t lastTimeUs_ = 0;
    std::uint64_t lastIdrUs_ = 0;
    int appliedKbps_ = 0;
    bool failNext_ = false;
    bool lowLatency_ = kLowLatencyDefault;
    bool completeFrames_ = false;
    std::atomic<int> bitrate_{codec::kDefaultKbps};
    std::atomic<bool> idrRequested_{false};
    std::atomic<EncoderKind> active_{EncoderKind::Auto};
};

}  // namespace

std::unique_ptr<IEncoder> createVideoToolboxEncoder() { return std::make_unique<VideoToolboxEncoder>(); }

void testing::failNextEncode(IEncoder& encoder) { static_cast<VideoToolboxEncoder&>(encoder).failNext(); }
void testing::setLowLatency(IEncoder& encoder, bool on) {
    static_cast<VideoToolboxEncoder&>(encoder).setLowLatency(on);
}
void testing::setCompleteFrames(IEncoder& encoder, bool on) {
    static_cast<VideoToolboxEncoder&>(encoder).setCompleteFrames(on);
}

}  // namespace ed::host
