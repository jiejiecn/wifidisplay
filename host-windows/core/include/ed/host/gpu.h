// SPDX-License-Identifier: GPL-3.0-only
// GPUs and desktop outputs of this machine (docs/02-architecture.md sections 3.1 and 3.2).
#pragma once

#include <string>
#include <vector>

#include "ed/codec/codec_options.h"
#include "ed/host/platform_types.h"

namespace ed::host {

struct GpuInfo {
    std::wstring name;
    codec::GpuVendor vendor = codec::GpuVendor::Other;
    LUID luid{};
    bool h264Encoder = false;  // a hardware H.264 encoder MFT could be activated and configured
};

// Hardware adapters in DXGI order; identical hardware ids are listed once. Probing activates the encoder
// MFTs, so a call can take some hundred milliseconds.
std::vector<GpuInfo> enumerateGpus();

// Whether this computer offers the low latency mode (section 3.5). Windows: it has an Intel GPU, whether or not
// that one can encode. macOS: false until verified on an Intel Mac (ADR-009). Probes no encoder; any thread.
bool lowLatencyOffered();

// DXGI description of the adapter that should render the virtual screens: the first one with a hardware
// H.264 encoder, else L"default". For `wifidisplay-driver-setup install --gpu`. Probes like enumerateGpus().
std::wstring preferredRenderGpu();

struct OutputInfo {
    std::wstring deviceName;  // "\\.\DISPLAY1"
    LUID adapter{};           // adapter that owns the output; may be one that enumerateGpus() deduplicated
    RECT rect{};              // desktop coordinates, as seen with the caller's DPI awareness
    bool primary = false;
};

// Outputs attached to the desktop, of all adapters.
std::vector<OutputInfo> enumerateOutputs();

}  // namespace ed::host
