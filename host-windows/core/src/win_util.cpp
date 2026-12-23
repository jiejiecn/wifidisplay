// SPDX-License-Identifier: GPL-3.0-only
#include "win_util.h"

#include <d3d11_4.h>  // ID3D11Multithread

#include <format>

#include "ed/host/clock.h"

namespace ed::host {

using Microsoft::WRL::ComPtr;

std::uint64_t qpcToUs(std::int64_t ticks) noexcept {
    static const std::int64_t frequency = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    // Split so that the multiplication cannot overflow.
    return static_cast<std::uint64_t>(ticks / frequency * 1'000'000 + ticks % frequency * 1'000'000 / frequency);
}

std::uint64_t qpcNowUs() noexcept {
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return qpcToUs(t.QuadPart);
}

std::string narrow(std::wstring_view text) {
    if (text.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                           nullptr, nullptr);
    std::string out(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length, nullptr, nullptr);
    return out;
}

std::string hrText(const char* what, HRESULT hr) {
    return std::format("{} failed (0x{:08X})", what, static_cast<unsigned long>(hr));
}

bool sameLuid(const LUID& a, const LUID& b) noexcept { return a.LowPart == b.LowPart && a.HighPart == b.HighPart; }

bool fail(std::string* err, std::string text) {
    if (err) *err = std::move(text);
    return false;
}

bool failHr(std::string* err, const char* what, HRESULT hr) { return fail(err, hrText(what, hr)); }

ComPtr<IDXGIAdapter1> findAdapter(const LUID& luid) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return nullptr;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(i, &adapter) != S_OK) return nullptr;
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && sameLuid(desc.AdapterLuid, luid)) return adapter;
    }
}

ComPtr<ID3D11Device> createDevice(IDXGIAdapter1* adapter, std::string* err) {
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                        D3D_FEATURE_LEVEL_10_0};
    ComPtr<ID3D11Device> device;
    const HRESULT hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                         D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, levels,
                                         ARRAYSIZE(levels), D3D11_SDK_VERSION, &device, nullptr, nullptr);
    if (FAILED(hr)) {
        failHr(err, "D3D11CreateDevice", hr);
        return nullptr;
    }
    ComPtr<ID3D11Multithread> multithread;
    if (SUCCEEDED(device.As(&multithread))) multithread->SetMultithreadProtected(TRUE);
    return device;
}

LUID adapterLuidOf(ID3D11Device* device) noexcept {
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if (!device || FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)) ||
        FAILED(adapter->GetDesc(&desc)))
        return {};
    return desc.AdapterLuid;
}

}  // namespace ed::host
