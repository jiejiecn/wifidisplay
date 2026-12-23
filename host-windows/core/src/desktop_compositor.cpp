// SPDX-License-Identifier: GPL-3.0-only
#include "desktop_compositor.h"

#include <d3dcompiler.h>

#include <cstring>

#include "win_util.h"

namespace ed::host {

using Microsoft::WRL::ComPtr;

namespace {

constexpr char kShaders[] = R"(
cbuffer Constants : register(b0) { int4 args; };
Texture2D first : register(t0);
Texture2D second : register(t1);

float4 vertex(uint id : SV_VertexID) : SV_Position {
    return float4((id == 2) ? 3.0 : -1.0, (id == 1) ? 3.0 : -1.0, 0.0, 1.0);
}

// args: rotation (DXGI_MODE_ROTATION), panel width, panel height.
float4 rotate(float4 position : SV_Position) : SV_Target {
    int2 p = int2(position.xy);
    int2 s = p;
    if (args.x == 2) s = int2(p.y, args.z - 1 - p.x);
    else if (args.x == 3) s = int2(args.y - 1 - p.x, args.z - 1 - p.y);
    else if (args.x == 4) s = int2(args.y - 1 - p.y, p.x);
    return first.Load(int3(s, 0));
}

// args: pointer left, pointer top, has XOR pixels. first: desktop, second: pointer.
float4 pointer(float4 position : SV_Position) : SV_Target {
    int2 p = int2(position.xy);
    float4 screen = first.Load(int3(p, 0));
    float4 cursor = second.Load(int3(p - args.xy, 0));
    if (args.z == 0) return float4(lerp(screen.rgb, cursor.rgb, cursor.a), 1.0);
    uint mode = (uint)(cursor.a * 255.0 + 0.5);
    if (mode == 0) return screen;
    if (mode == 255) return float4(cursor.rgb, 1.0);
    uint3 mixed = (uint3)(screen.rgb * 255.0 + 0.5) ^ (uint3)(cursor.rgb * 255.0 + 0.5);
    return float4(mixed / 255.0, 1.0);
}
)";

ComPtr<ID3DBlob> compile(const char* entry, const char* target, std::string* err) {
    ComPtr<ID3DBlob> code, messages;
    const HRESULT hr = D3DCompile(kShaders, sizeof(kShaders) - 1, nullptr, nullptr, nullptr, entry, target,
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &messages);
    if (FAILED(hr)) {
        failHr(err, "D3DCompile", hr);
        return nullptr;
    }
    return code;
}

}  // namespace

bool DesktopCompositor::init(ID3D11Device* device, std::string* err) {
    device_ = device;
    device_->GetImmediateContext(&context_);
    const auto vs = compile("vertex", "vs_4_0", err);
    const auto rotate = compile("rotate", "ps_4_0", err);
    const auto pointer = compile("pointer", "ps_4_0", err);
    if (!vs || !rotate || !pointer) return false;
    HRESULT hr = device_->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertexShader_);
    if (SUCCEEDED(hr))
        hr = device_->CreatePixelShader(rotate->GetBufferPointer(), rotate->GetBufferSize(), nullptr, &rotateShader_);
    if (SUCCEEDED(hr))
        hr = device_->CreatePixelShader(pointer->GetBufferPointer(), pointer->GetBufferSize(), nullptr,
                                        &pointerShader_);
    const D3D11_BUFFER_DESC buffer{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&buffer, nullptr, &constants_);
    return SUCCEEDED(hr) || failHr(err, "creating compositor shaders", hr);
}

bool DesktopCompositor::ensureTargets(UINT width, UINT height, std::string* err) {
    if (desktop_) {
        D3D11_TEXTURE2D_DESC current{};
        desktop_->GetDesc(&current);
        if (current.Width == width && current.Height == height) return true;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desktopView_.Reset();
    desktopTarget_.Reset();
    outputTarget_.Reset();
    output_.Reset();
    HRESULT hr = device_->CreateTexture2D(&desc, nullptr, desktop_.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(desktop_.Get(), nullptr, &desktopView_);
    if (SUCCEEDED(hr)) hr = device_->CreateRenderTargetView(desktop_.Get(), nullptr, &desktopTarget_);
    if (SUCCEEDED(hr)) hr = device_->CreateTexture2D(&desc, nullptr, &output_);
    if (SUCCEEDED(hr)) hr = device_->CreateRenderTargetView(output_.Get(), nullptr, &outputTarget_);
    if (FAILED(hr)) {
        desktop_.Reset();
        output_.Reset();
        return failHr(err, "creating the desktop textures", hr);
    }
    return true;
}

void DesktopCompositor::draw(ID3D11PixelShader* shader, ID3D11RenderTargetView* target, const D3D11_VIEWPORT& viewport,
                             ID3D11ShaderResourceView* first, ID3D11ShaderResourceView* second,
                             const int (&constants)[4]) {
    context_->ClearState();
    context_->UpdateSubresource(constants_.Get(), 0, nullptr, constants, 0, 0);
    ID3D11ShaderResourceView* views[] = {first, second};
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->VSSetShader(vertexShader_.Get(), nullptr, 0);
    context_->PSSetShader(shader, nullptr, 0);
    context_->PSSetConstantBuffers(0, 1, constants_.GetAddressOf());
    context_->PSSetShaderResources(0, 2, views);
    context_->RSSetViewports(1, &viewport);
    context_->OMSetRenderTargets(1, &target, nullptr);
    context_->Draw(3, 0);
    context_->ClearState();
}

bool DesktopCompositor::updateDesktop(ID3D11Texture2D* image, DXGI_MODE_ROTATION rotation, std::string* err) {
    D3D11_TEXTURE2D_DESC source{};
    image->GetDesc(&source);
    const bool quarter = rotation == DXGI_MODE_ROTATION_ROTATE90 || rotation == DXGI_MODE_ROTATION_ROTATE270;
    if (!ensureTargets(quarter ? source.Height : source.Width, quarter ? source.Width : source.Height, err))
        return false;
    if (rotation != DXGI_MODE_ROTATION_ROTATE90 && rotation != DXGI_MODE_ROTATION_ROTATE180 &&
        rotation != DXGI_MODE_ROTATION_ROTATE270) {
        context_->CopyResource(desktop_.Get(), image);
        return true;
    }
    D3D11_TEXTURE2D_DESC current{};
    if (panel_) panel_->GetDesc(&current);
    if (current.Width != source.Width || current.Height != source.Height) {
        D3D11_TEXTURE2D_DESC desc = source;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = 0;
        desc.MiscFlags = 0;
        panelView_.Reset();
        HRESULT hr = device_->CreateTexture2D(&desc, nullptr, panel_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(panel_.Get(), nullptr, &panelView_);
        if (FAILED(hr)) {
            panel_.Reset();
            return failHr(err, "creating the rotation texture", hr);
        }
    }
    context_->CopyResource(panel_.Get(), image);
    D3D11_TEXTURE2D_DESC size{};
    desktop_->GetDesc(&size);
    const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(size.Width), static_cast<float>(size.Height), 0, 1};
    draw(rotateShader_.Get(), desktopTarget_.Get(), viewport, panelView_.Get(), nullptr,
         {static_cast<int>(rotation), static_cast<int>(source.Width), static_cast<int>(source.Height), 0});
    return true;
}

bool DesktopCompositor::setPointerShape(const PointerImage& image, std::string* err) {
    pointerView_.Reset();
    if (image.width <= 0 || image.height <= 0) return fail(err, "unusable pointer shape");
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(image.width);
    desc.Height = static_cast<UINT>(image.height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA data{image.bgra.data(), static_cast<UINT>(image.width) * 4, 0};
    ComPtr<ID3D11Texture2D> texture;
    HRESULT hr = device_->CreateTexture2D(&desc, &data, &texture);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(texture.Get(), nullptr, &pointerView_);
    if (FAILED(hr)) return failHr(err, "creating the pointer texture", hr);
    pointerWidth_ = image.width;
    pointerHeight_ = image.height;
    pointerHasXor_ = image.hasXor;
    return true;
}

bool DesktopCompositor::compose(bool pointerVisible, int x, int y, std::string* err) {
    if (!desktop_) return fail(err, "no desktop picture yet");
    context_->CopyResource(output_.Get(), desktop_.Get());
    if (!pointerVisible || !pointerView_) return true;
    // The render target clips a pointer that hangs over an edge.
    const D3D11_VIEWPORT viewport{static_cast<float>(x), static_cast<float>(y), static_cast<float>(pointerWidth_),
                                  static_cast<float>(pointerHeight_), 0, 1};
    draw(pointerShader_.Get(), outputTarget_.Get(), viewport, desktopView_.Get(), pointerView_.Get(),
         {x, y, pointerHasXor_ ? 1 : 0, 0});
    return true;
}

}  // namespace ed::host
