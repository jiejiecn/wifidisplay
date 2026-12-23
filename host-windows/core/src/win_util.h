// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <string>
#include <string_view>

namespace ed::host {

std::string narrow(std::wstring_view text);                  // UTF-8
std::string hrText(const char* what, HRESULT hr);            // "what failed (0x8xxxxxxx)"
bool sameLuid(const LUID& a, const LUID& b) noexcept;

// Sets *err (when given) and returns false.
bool fail(std::string* err, std::string text);
bool failHr(std::string* err, const char* what, HRESULT hr);

Microsoft::WRL::ComPtr<IDXGIAdapter1> findAdapter(const LUID& luid);

// D3D11 device on the adapter, with BGRA and video support and multithread protection (Media Foundation
// uses it from its own threads).
Microsoft::WRL::ComPtr<ID3D11Device> createDevice(IDXGIAdapter1* adapter, std::string* err);

LUID adapterLuidOf(ID3D11Device* device) noexcept;           // {0,0} when unknown

}  // namespace ed::host
