// SPDX-License-Identifier: GPL-3.0-only
// Decodes an Annex-B stream of the encoder with VideoToolbox, so that the tests can look at the pictures.
#pragma once

#import <CoreMedia/CoreMedia.h>
#import <VideoToolbox/VideoToolbox.h>

#include <cstdint>
#include <vector>

#include "annexb.h"

namespace ed::host::test {

struct Yuv {
    int y = -1, cb = -1, cr = -1;
};

struct Picture {
    int width = 0, height = 0;
    std::vector<std::uint8_t> luma, chroma;  // packed rows
    Yuv at(int x, int y) const {
        const std::size_t c = static_cast<std::size_t>(y / 2 * width + x / 2 * 2);
        return {luma[static_cast<std::size_t>(y * width + x)], chroma[c], chroma[c + 1]};
    }
};

class Decoder {
public:
    ~Decoder() {
        if (session_) {
            VTDecompressionSessionInvalidate(session_);
            CFRelease(session_);
        }
        if (format_) CFRelease(format_);
    }

    // One access unit; false: it cannot be decoded.
    bool decode(const std::vector<std::uint8_t>& annexB, Picture& out) {
        std::vector<std::uint8_t> avcc;
        const std::uint8_t* sets[2] = {};
        std::size_t sizes[2] = {};
        for (const NalUnit& unit : splitAnnexB(annexB)) {
            std::size_t start = unit.offset;
            while (annexB[start] == 0) ++start;
            ++start;  // the 01
            const std::size_t size = unit.offset + unit.size - start;
            if (unit.type == 7 || unit.type == 8) {
                sets[unit.type - 7] = annexB.data() + start;
                sizes[unit.type - 7] = size;
                continue;
            }
            for (int shift = 24; shift >= 0; shift -= 8) avcc.push_back(static_cast<std::uint8_t>(size >> shift));
            avcc.insert(avcc.end(), annexB.begin() + static_cast<std::ptrdiff_t>(start),
                        annexB.begin() + static_cast<std::ptrdiff_t>(start + size));
        }
        if (sets[0] && sets[1] && !open(sets, sizes)) return false;
        if (!session_ || avcc.empty()) return false;

        CMBlockBufferRef block = nullptr;
        if (CMBlockBufferCreateWithMemoryBlock(nullptr, avcc.data(), avcc.size(), kCFAllocatorNull, nullptr, 0,
                                               avcc.size(), 0, &block) != noErr)
            return false;
        CMSampleBufferRef sample = nullptr;
        const std::size_t length = avcc.size();
        const OSStatus made = CMSampleBufferCreateReady(nullptr, block, format_, 1, 0, nullptr, 1, &length, &sample);
        CFRelease(block);
        if (made != noErr) return false;
        __block bool ok = false;
        Picture* picture = &out;
        VTDecodeInfoFlags info = 0;
        const OSStatus status = VTDecompressionSessionDecodeFrameWithOutputHandler(
            session_, sample, 0, &info,
            ^(OSStatus result, VTDecodeInfoFlags, CVImageBufferRef image, CMTime, CMTime) {
                if (result != noErr || !image) return;
                read(image, *picture);
                ok = true;
            });
        VTDecompressionSessionWaitForAsynchronousFrames(session_);
        CFRelease(sample);
        return status == noErr && ok;
    }

private:
    bool open(const std::uint8_t* const* sets, const std::size_t* sizes) {
        CMVideoFormatDescriptionRef format = nullptr;
        if (CMVideoFormatDescriptionCreateFromH264ParameterSets(nullptr, 2, sets, sizes, 4, &format) != noErr)
            return false;
        if (format_ && CMFormatDescriptionEqual(format, format_)) {
            CFRelease(format);
            return true;
        }
        if (session_) {
            VTDecompressionSessionInvalidate(session_);
            CFRelease(session_);
            session_ = nullptr;
        }
        if (format_) CFRelease(format_);
        format_ = format;
        NSDictionary* attributes = @{
            (__bridge NSString*)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)
        };
        return VTDecompressionSessionCreate(nullptr, format_, nullptr, (__bridge CFDictionaryRef)attributes, nullptr,
                                            &session_) == noErr;
    }

    static void read(CVPixelBufferRef image, Picture& out) {
        CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        out.width = static_cast<int>(CVPixelBufferGetWidth(image));
        out.height = static_cast<int>(CVPixelBufferGetHeight(image));
        std::vector<std::uint8_t>* planes[] = {&out.luma, &out.chroma};
        for (std::size_t p = 0; p < 2; ++p) {
            const auto* base = static_cast<const std::uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(image, p));
            const std::size_t stride = CVPixelBufferGetBytesPerRowOfPlane(image, p);
            planes[p]->clear();
            for (std::size_t y = 0; y < CVPixelBufferGetHeightOfPlane(image, p); ++y)
                planes[p]->insert(planes[p]->end(), base + y * stride, base + y * stride + out.width);
        }
        CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
    }

    CMVideoFormatDescriptionRef format_ = nullptr;
    VTDecompressionSessionRef session_ = nullptr;
};

}  // namespace ed::host::test
