// SPDX-License-Identifier: GPL-3.0-only
#include <algorithm>
#include <array>
#include <iterator>
#include <vector>

#include <d3d11_4.h>

#include "d3d_util.h"
#include "ed/display/decoder.h"

using Microsoft::WRL::ComPtr;

namespace ed::display {
namespace detail {

ComPtr<IDXGIAdapter1> findAdapter(const LUID& luid) {
  ComPtr<IDXGIFactory1> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return nullptr;
  for (UINT i = 0;; ++i) {
    ComPtr<IDXGIAdapter1> adapter;
    if (FAILED(factory->EnumAdapters1(i, &adapter))) return nullptr;
    DXGI_ADAPTER_DESC1 d{};
    if (SUCCEEDED(adapter->GetDesc1(&d)) && d.AdapterLuid.LowPart == luid.LowPart &&
        d.AdapterLuid.HighPart == luid.HighPart)
      return adapter;
  }
}

HRESULT createDevice(IDXGIAdapter1* adapter, UINT flags, ComPtr<ID3D11Device>& device,
                     ComPtr<ID3D11DeviceContext>& context) {
  static const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                             D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_3,
                                             D3D_FEATURE_LEVEL_9_1};
  HRESULT hr = D3D11CreateDevice(
      adapter, adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
      static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &device, nullptr, &context);
  if (FAILED(hr)) return hr;
  // Decoder and presenter may use one device from different threads.
  ComPtr<ID3D11Multithread> mt;  // same IID as ID3D10Multithread, present on Windows 7
  hr = device.As(&mt);
  if (SUCCEEDED(hr)) mt->SetMultithreadProtected(TRUE);
  return hr;
}

}  // namespace detail

std::vector<AdapterInfo> enumerateAdapters() {
  std::vector<AdapterInfo> out;
  ComPtr<IDXGIFactory1> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return out;
  std::vector<std::array<UINT, 4>> listed;
  for (UINT i = 0;; ++i) {
    ComPtr<IDXGIAdapter1> adapter;
    if (FAILED(factory->EnumAdapters1(i, &adapter))) break;
    DXGI_ADAPTER_DESC1 d{};
    if (FAILED(adapter->GetDesc1(&d))) continue;
    // Software adapters, including the Microsoft Basic Render Driver (1414:008C).
    if ((d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) || (d.VendorId == 0x1414 && d.DeviceId == 0x8C)) continue;
    const std::array<UINT, 4> id{d.VendorId, d.DeviceId, d.SubSysId, d.Revision};
    if (std::find(listed.begin(), listed.end(), id) != listed.end()) continue;
    listed.push_back(id);
    out.push_back({d.Description, codec::vendorFromPciId(d.VendorId), d.AdapterLuid});
  }
  return out;
}

}  // namespace ed::display
