// SPDX-License-Identifier: GPL-3.0-only
// The small compute task of the low latency mode (docs/02-architecture.md section 3.5, ADR-009).
#pragma once

#include <windows.h>

#include <d3d11.h>
#include <wrl/client.h>

#include <memory>
#include <string>

namespace ed::host {

// Its own device on the encoder's adapter: the same work submitted on the encoding device gains nothing.
class GpuAssist {
public:
    static std::unique_ptr<GpuAssist> create(const LUID& adapter, std::string* err);
    // Submits one dispatch and never waits for it. False: the device is gone, drop this object.
    bool submit();

private:
    GpuAssist() = default;

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
};

}  // namespace ed::host
