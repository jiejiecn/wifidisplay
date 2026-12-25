// SPDX-License-Identifier: GPL-3.0-only
#include "gpu_probe.h"

#include <d3d11.h>
#include <dxgi1_2.h>

#include <algorithm>
#include <array>

#include "ed/log/log.h"
#include "h264_transform.h"
#include "win_util.h"

namespace ed::host {

using Microsoft::WRL::ComPtr;

namespace {

// Activates and configures the encoder the way a stream would; registration alone proves nothing (a GPU
// without an encode engine can still have the vendor's MFT installed).
bool probeEncoder(IDXGIAdapter1* adapter, const DXGI_ADAPTER_DESC1& desc, std::string* reason) {
    const auto activates = hardwareH264Encoders(desc.AdapterLuid, desc.VendorId);
    if (activates.empty()) return fail(reason, "no hardware H.264 encoder MFT registered for this adapter");
    ComPtr<ID3D11Device> device = createDevice(adapter, reason);
    if (!device) return false;
    ComPtr<IMFDXGIDeviceManager> manager;
    UINT token = 0;
    HRESULT hr = MFCreateDXGIDeviceManager(&token, &manager);
    if (SUCCEEDED(hr)) hr = manager->ResetDevice(device.Get(), token);
    if (FAILED(hr)) return failHr(reason, "DXGI device manager", hr);
    std::string errors;
    for (const auto& activate : activates) {
        H264Transform transform;
        std::string error;
        if (transform.openHardware(activate.Get(), manager.Get(), {1280, 720, 30, 4000}, &error)) return true;
        errors += (errors.empty() ? "" : "; ") + transform.name() + ": " + error;
    }
    return fail(reason, errors);
}

}  // namespace

std::vector<ProbedGpu> probeGpus() {
    std::vector<ProbedGpu> gpus;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return gpus;
    const MfRuntime runtime;
    std::vector<std::array<UINT, 4>> listed;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(i, &adapter) != S_OK) break;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
        // Section 3.1: a virtual display driver lists its GPU a second time under another LUID.
        const std::array<UINT, 4> id{desc.VendorId, desc.DeviceId, desc.SubSysId, desc.Revision};
        if (std::find(listed.begin(), listed.end(), id) != listed.end()) continue;
        listed.push_back(id);

        ProbedGpu gpu;
        gpu.info.name = desc.Description;
        gpu.info.vendor = codec::vendorFromPciId(desc.VendorId);
        gpu.info.luid = desc.AdapterLuid;
        gpu.vendorId = desc.VendorId;
        gpu.info.h264Encoder = runtime.ok() && probeEncoder(adapter.Get(), desc, &gpu.reason);
        if (!runtime.ok()) gpu.reason = "Media Foundation is not available";
        if (!gpu.info.h264Encoder)
            log::debug("{}: no usable hardware H.264 encoder: {}", narrow(gpu.info.name), gpu.reason);
        gpus.push_back(std::move(gpu));
    }
    return gpus;
}

bool lowLatencyOffered() {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(i, &adapter) != S_OK) return false;
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
            codec::vendorFromPciId(desc.VendorId) == codec::GpuVendor::Intel)
            return true;
    }
}

std::vector<GpuInfo> enumerateGpus() {
    std::vector<GpuInfo> result;
    for (ProbedGpu& gpu : probeGpus()) result.push_back(std::move(gpu.info));
    return result;
}

std::wstring preferredRenderGpu() {
    for (const GpuInfo& gpu : enumerateGpus()) {
        if (gpu.h264Encoder) return gpu.name;
    }
    return L"default";
}

std::vector<OutputInfo> enumerateOutputs() {
    std::vector<OutputInfo> outputs;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return outputs;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(i, &adapter) != S_OK) break;
        DXGI_ADAPTER_DESC1 adapterDesc{};
        if (FAILED(adapter->GetDesc1(&adapterDesc))) continue;
        for (UINT j = 0;; ++j) {
            ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(j, &output) != S_OK) break;
            DXGI_OUTPUT_DESC desc{};
            if (FAILED(output->GetDesc(&desc)) || !desc.AttachedToDesktop) continue;
            OutputInfo info;
            info.deviceName = desc.DeviceName;
            info.adapter = adapterDesc.AdapterLuid;
            info.rect = desc.DesktopCoordinates;
            MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
            info.primary = GetMonitorInfoW(desc.Monitor, &monitor) && (monitor.dwFlags & MONITORINFOF_PRIMARY);
            outputs.push_back(std::move(info));
        }
    }
    return outputs;
}

}  // namespace ed::host
