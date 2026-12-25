// SPDX-License-Identifier: GPL-3.0-only
#include "gpu_assist.h"

#include <d3dcompiler.h>

#include "win_util.h"

namespace ed::host {

using Microsoft::WRL::ComPtr;

namespace {

constexpr UINT kGroups = 16;
constexpr UINT kElements = kGroups * 64;  // one per thread

constexpr char kShader[] = R"(
RWStructuredBuffer<float> values : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    float x = values[id.x];
    for (int i = 0; i < 256; ++i) x = mad(x, 1.0001, 0.5);
    values[id.x] = x;
}
)";

struct Shader {
    ComPtr<ID3DBlob> code;
    HRESULT result = S_OK;
};

// Compiled once per process; the initialisation of a local static is thread safe.
const Shader& shader() {
    static const Shader compiled = [] {
        Shader out;
        ComPtr<ID3DBlob> messages;
        out.result = D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, "main", "cs_5_0",
                                D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &out.code, &messages);
        return out;
    }();
    return compiled;
}

}  // namespace

std::unique_ptr<GpuAssist> GpuAssist::create(const LUID& adapter, std::string* err) {
    if (FAILED(shader().result)) {
        failHr(err, "D3DCompile", shader().result);
        return nullptr;
    }
    const ComPtr<IDXGIAdapter1> dxgi = findAdapter(adapter);
    if (!dxgi) {
        fail(err, "adapter not found");
        return nullptr;
    }
    std::unique_ptr<GpuAssist> assist(new GpuAssist);
    assist->device_ = createDevice(dxgi.Get(), err);
    if (!assist->device_) return nullptr;
    assist->device_->GetImmediateContext(&assist->context_);

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = kElements * sizeof(float);
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = sizeof(float);
    ComPtr<ID3D11ComputeShader> compute;
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11UnorderedAccessView> view;
    HRESULT hr = assist->device_->CreateComputeShader(shader().code->GetBufferPointer(),
                                                      shader().code->GetBufferSize(), nullptr, &compute);
    if (SUCCEEDED(hr)) hr = assist->device_->CreateBuffer(&desc, nullptr, &buffer);
    if (SUCCEEDED(hr)) hr = assist->device_->CreateUnorderedAccessView(buffer.Get(), nullptr, &view);
    if (FAILED(hr)) {
        failHr(err, "creating the compute task", hr);
        return nullptr;
    }
    // The context keeps both bound, and alive, for every dispatch to come.
    assist->context_->CSSetShader(compute.Get(), nullptr, 0);
    assist->context_->CSSetUnorderedAccessViews(0, 1, view.GetAddressOf(), nullptr);
    return assist;
}

bool GpuAssist::submit() {
    context_->Dispatch(kGroups, 1, 1);
    context_->Flush();
    return device_->GetDeviceRemovedReason() == S_OK;
}

}  // namespace ed::host
