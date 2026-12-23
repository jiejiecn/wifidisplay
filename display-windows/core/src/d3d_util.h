// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <cstdint>
#include <format>
#include <optional>
#include <string>

namespace ed::display::detail {

inline std::uint64_t nowUs() {
  LARGE_INTEGER f, c;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&c);
  const auto freq = static_cast<std::uint64_t>(f.QuadPart);
  const auto ticks = static_cast<std::uint64_t>(c.QuadPart);
  return ticks / freq * 1000000u + ticks % freq * 1000000u / freq;
}

inline std::string hrText(const char* what, HRESULT hr) {
  return std::format("{} failed (0x{:08X})", what, static_cast<std::uint32_t>(hr));
}

inline bool isDeviceLost(HRESULT hr) {
  return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
         hr == DXGI_ERROR_DEVICE_HUNG || hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

// Adapter with the given LUID, or null.
Microsoft::WRL::ComPtr<IDXGIAdapter1> findAdapter(const LUID& luid);

// Device with multithread protection on. `adapter` null = default hardware adapter.
HRESULT createDevice(IDXGIAdapter1* adapter, UINT flags,
                     Microsoft::WRL::ComPtr<ID3D11Device>& device,
                     Microsoft::WRL::ComPtr<ID3D11DeviceContext>& context);

}  // namespace ed::display::detail
