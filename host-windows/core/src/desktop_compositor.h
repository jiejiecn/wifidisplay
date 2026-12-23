// SPDX-License-Identifier: GPL-3.0-only
// Keeps the desktop picture in its logical orientation and draws the mouse pointer over it, on the GPU.
#pragma once

#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <string>

#include "pointer_shape.h"

namespace ed::host {

class DesktopCompositor {
public:
    bool init(ID3D11Device* device, std::string* err);

    // `image` is the duplicated desktop in panel orientation; `rotation` turns it into the desktop one.
    bool updateDesktop(ID3D11Texture2D* image, DXGI_MODE_ROTATION rotation, std::string* err);
    bool setPointerShape(const PointerImage& image, std::string* err);

    // Builds the output from the desktop picture and, when visible, the pointer with its top-left corner at
    // (x, y) in desktop-oriented pixels of this output.
    bool compose(bool pointerVisible, int x, int y, std::string* err);

    bool hasDesktop() const noexcept { return desktop_ != nullptr; }
    ID3D11Texture2D* output() const noexcept { return output_.Get(); }  // null before the first compose()

private:
    bool ensureTargets(UINT width, UINT height, std::string* err);
    void draw(ID3D11PixelShader* shader, ID3D11RenderTargetView* target, const D3D11_VIEWPORT& viewport,
              ID3D11ShaderResourceView* first, ID3D11ShaderResourceView* second, const int (&constants)[4]);

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> rotateShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pointerShader_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> panel_;  // copy of a rotated desktop image
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> panelView_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> desktop_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> desktopView_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> desktopTarget_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> output_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> outputTarget_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> pointerView_;
    int pointerWidth_ = 0;
    int pointerHeight_ = 0;
    bool pointerHasXor_ = false;
};

}  // namespace ed::host
