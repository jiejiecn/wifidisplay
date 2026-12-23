// SPDX-License-Identifier: GPL-3.0-only
#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <VideoToolbox/VideoToolbox.h>

#include <algorithm>
#include <vector>

#include "video_decoder.h"

namespace ed::fake {
namespace {

using Nal = std::span<const std::uint8_t>;

std::vector<Nal> split(std::span<const std::uint8_t> data) {
    std::vector<std::size_t> starts;
    for (std::size_t i = 0; i + 2 < data.size(); ++i)
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
            starts.push_back(i + 3);
            i += 2;
        }
    std::vector<Nal> out;
    for (std::size_t k = 0; k < starts.size(); ++k) {
        std::size_t end = k + 1 < starts.size() ? starts[k + 1] - 3 : data.size();
        while (end > starts[k] && data[end - 1] == 0) --end;  // the leading zero of a 4 byte start code
        if (end > starts[k]) out.push_back(data.subspan(starts[k], end - starts[k]));
    }
    return out;
}

bool fail(std::string* error, std::string text) {
    if (error) *error = std::move(text);
    return false;
}

}  // namespace

struct VideoDecoder::Impl {
    CMVideoFormatDescriptionRef format = nullptr;
    VTDecompressionSessionRef session = nullptr;
    CVPixelBufferRef picture = nullptr;
    std::vector<std::uint8_t> sps, pps;

    ~Impl() {
        closeSession();
        if (format) CFRelease(format);
        if (picture) CVPixelBufferRelease(picture);
    }
    void closeSession() {
        if (!session) return;
        VTDecompressionSessionInvalidate(session);
        CFRelease(session);
        session = nullptr;
    }

    bool configure(Nal newSps, Nal newPps, std::string* error) {
        if (session && std::ranges::equal(newSps, sps) && std::ranges::equal(newPps, pps)) return true;
        const std::uint8_t* sets[] = {newSps.data(), newPps.data()};
        const std::size_t sizes[] = {newSps.size(), newPps.size()};
        CMVideoFormatDescriptionRef next = nullptr;
        OSStatus status = CMVideoFormatDescriptionCreateFromH264ParameterSets(nullptr, 2, sets, sizes, 4, &next);
        if (status != noErr) return fail(error, "bad parameter sets " + std::to_string(status));
        if (format) CFRelease(format);
        format = next;
        sps.assign(newSps.begin(), newSps.end());
        pps.assign(newPps.begin(), newPps.end());
        if (session && VTDecompressionSessionCanAcceptFormatDescription(session, format)) return true;
        closeSession();
        NSDictionary* attributes = @{
            (__bridge NSString*)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
            (__bridge NSString*)kCVPixelBufferIOSurfacePropertiesKey : @{}
        };
        status = VTDecompressionSessionCreate(nullptr, format, nullptr, (__bridge CFDictionaryRef)attributes, nullptr,
                                              &session);
        if (status != noErr) return fail(error, "no decoder " + std::to_string(status));
        return true;
    }
};

VideoDecoder::VideoDecoder() : impl_(std::make_unique<Impl>()) {}
VideoDecoder::~VideoDecoder() = default;

bool VideoDecoder::decode(std::span<const std::uint8_t> annexB, std::string* error) {
    Nal sps, pps;
    std::vector<std::uint8_t> avcc;  // every other NAL with a 4 byte length in front
    for (const Nal nal : split(annexB)) {
        const int type = nal[0] & 0x1F;
        if (type == 7)
            sps = nal;
        else if (type == 8)
            pps = nal;
        else if (type != 9) {
            const auto size = static_cast<std::uint32_t>(nal.size());
            for (int shift = 24; shift >= 0; shift -= 8) avcc.push_back(static_cast<std::uint8_t>(size >> shift));
            avcc.insert(avcc.end(), nal.begin(), nal.end());
        }
    }
    if (!sps.empty() && !pps.empty() && !impl_->configure(sps, pps, error)) return false;
    if (!impl_->session) return fail(error, "no SPS / PPS yet");
    if (avcc.empty()) return fail(error, "no picture data");

    CMBlockBufferRef block = nullptr;
    OSStatus status = CMBlockBufferCreateWithMemoryBlock(nullptr, avcc.data(), avcc.size(), kCFAllocatorNull, nullptr, 0,
                                                         avcc.size(), 0, &block);
    if (status != noErr) return fail(error, "block buffer " + std::to_string(status));
    CMSampleBufferRef sample = nullptr;
    const std::size_t size = avcc.size();
    status = CMSampleBufferCreateReady(nullptr, block, impl_->format, 1, 0, nullptr, 1, &size, &sample);
    CFRelease(block);
    if (status != noErr) return fail(error, "sample buffer " + std::to_string(status));

    __block OSStatus result = noErr;
    __block CVPixelBufferRef output = nullptr;
    // No asynchronous flag: the handler has run when this returns.
    status = VTDecompressionSessionDecodeFrameWithOutputHandler(
        impl_->session, sample, 0, nullptr,
        ^(OSStatus s, VTDecodeInfoFlags, CVImageBufferRef image, CMTime, CMTime) {
            result = s;
            if (image) output = CVPixelBufferRetain(image);
        });
    CFRelease(sample);
    if (status != noErr || result != noErr || !output) {
        if (output) CVPixelBufferRelease(output);
        return fail(error, "decoding failed " + std::to_string(status != noErr ? status : result));
    }
    if (impl_->picture) CVPixelBufferRelease(impl_->picture);
    impl_->picture = output;
    return true;
}

int VideoDecoder::width() const {
    return impl_->picture ? static_cast<int>(CVPixelBufferGetWidth(impl_->picture)) : 0;
}
int VideoDecoder::height() const {
    return impl_->picture ? static_cast<int>(CVPixelBufferGetHeight(impl_->picture)) : 0;
}

std::uint64_t VideoDecoder::fingerprint() const {
    CVPixelBufferRef picture = impl_->picture;
    if (!picture || CVPixelBufferLockBaseAddress(picture, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return 0;
    const auto* row = static_cast<const std::uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(picture, 0));
    const std::size_t stride = CVPixelBufferGetBytesPerRowOfPlane(picture, 0);
    const std::size_t rows = CVPixelBufferGetHeightOfPlane(picture, 0);
    const std::size_t columns = CVPixelBufferGetWidthOfPlane(picture, 0);
    std::uint64_t hash = 1469598103934665603ull;
    for (std::size_t y = 0; y < rows; y += 8)
        for (std::size_t x = 0; x < columns; x += 8) hash = (hash ^ row[y * stride + x]) * 1099511628211ull;
    CVPixelBufferUnlockBaseAddress(picture, kCVPixelBufferLock_ReadOnly);
    return hash;
}

bool VideoDecoder::savePng(const std::string& path, std::string* error) const {
    if (!impl_->picture) return fail(error, "no picture");
    CGImageRef image = nullptr;
    const OSStatus status = VTCreateCGImageFromCVPixelBuffer(impl_->picture, nullptr, &image);
    if (status != noErr) return fail(error, "no image " + std::to_string(status));
    NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]];
    CGImageDestinationRef destination =
        CGImageDestinationCreateWithURL((__bridge CFURLRef)url, CFSTR("public.png"), 1, nullptr);
    bool written = false;
    if (destination) {
        CGImageDestinationAddImage(destination, image, nullptr);
        written = CGImageDestinationFinalize(destination);
        CFRelease(destination);
    }
    CGImageRelease(image);
    return written || fail(error, "cannot write " + path);
}

}  // namespace ed::fake
