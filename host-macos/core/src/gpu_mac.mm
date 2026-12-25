// SPDX-License-Identifier: GPL-3.0-only
// The system's default GPU and the displays of the desktop.
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <VideoToolbox/VideoToolbox.h>

#include "ed/host/gpu.h"

namespace ed::host {
namespace {

std::wstring widen(NSString* text) {
    NSData* utf32 = [text dataUsingEncoding:NSUTF32LittleEndianStringEncoding];
    return std::wstring(static_cast<const wchar_t*>(utf32.bytes), utf32.length / sizeof(wchar_t));
}

bool hasHardwareEncoder() {
    NSDictionary* spec =
        @{(__bridge NSString*)kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder : @YES};
    VTCompressionSessionRef session = nullptr;
    const OSStatus status =
        VTCompressionSessionCreate(nullptr, 1280, 720, kCMVideoCodecType_H264, (__bridge CFDictionaryRef)spec, nullptr,
                                   nullptr, nullptr, nullptr, &session);
    if (status != noErr) return false;
    VTCompressionSessionInvalidate(session);
    CFRelease(session);
    return true;
}

LUID luidOf(std::uint64_t registryId) {
    return {static_cast<std::uint32_t>(registryId), static_cast<std::int32_t>(registryId >> 32)};
}

}  // namespace

std::vector<GpuInfo> enumerateGpus() {
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (!device) return {};
        GpuInfo gpu;
        gpu.name = widen(device.name);
        if ([device.name containsString:@"Intel"]) gpu.vendor = codec::GpuVendor::Intel;
        if ([device.name containsString:@"AMD"]) gpu.vendor = codec::GpuVendor::Amd;
        if ([device.name containsString:@"NVIDIA"]) gpu.vendor = codec::GpuVendor::Nvidia;
        gpu.luid = luidOf(device.registryID);
        gpu.h264Encoder = hasHardwareEncoder();
        return {gpu};
    }
}

// The task of the low latency mode has not been shown to help on a Mac, nor can the GPU that VideoToolbox
// encodes on be told yet (ADR-009, task card D): offer nothing that may do nothing.
bool lowLatencyOffered() { return false; }

std::wstring preferredRenderGpu() { return L"default"; }  // macOS has no driver to tell

std::vector<OutputInfo> enumerateOutputs() {
    std::vector<OutputInfo> outputs;
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        CGDirectDisplayID ids[32];
        std::uint32_t count = 0;
        // Online, not active: a sleeping display is still part of the desktop.
        if (CGGetOnlineDisplayList(32, ids, &count) != kCGErrorSuccess) return outputs;
        for (std::uint32_t i = 0; i < count; ++i) {
            const CGRect b = CGDisplayBounds(ids[i]);
            if (CGDisplayMirrorsDisplay(ids[i]) != kCGNullDirectDisplay || b.size.width <= 1) continue;
            OutputInfo info;
            info.deviceName = std::to_wstring(ids[i]);
            info.adapter = luidOf(device.registryID);
            info.rect = {static_cast<LONG>(b.origin.x), static_cast<LONG>(b.origin.y),
                         static_cast<LONG>(b.origin.x + b.size.width), static_cast<LONG>(b.origin.y + b.size.height)};
            info.primary = CGDisplayIsMain(ids[i]);
            outputs.push_back(std::move(info));
        }
    }
    return outputs;
}

}  // namespace ed::host
