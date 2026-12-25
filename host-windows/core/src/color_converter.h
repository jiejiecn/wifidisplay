// SPDX-License-Identifier: GPL-3.0-only
// BGRA -> NV12 (BT.709 limited range) with scaling and letterbox, on the D3D11 video processor.
#pragma once

#include <windows.h>

#include <d3d11_1.h>
#include <wrl/client.h>

#include <array>
#include <string>

namespace ed::host {

// Largest even-aligned rectangle with the aspect of the source, centred in the destination.
RECT letterboxRect(int sourceWidth, int sourceHeight, int width, int height) noexcept;

class ColorConverter {
public:
    // `device` must support video; `width` and `height` are even.
    bool init(ID3D11Device* device, int width, int height, int fps, std::string* err);

    // `bgra` belongs to `device`. The result stays valid for the next few calls.
    ID3D11Texture2D* convert(ID3D11Texture2D* bgra, std::string* err);
    // Whether the last convert() read the caller's texture without copying it first.
    bool readsDirectly() const noexcept { return directView_ != nullptr; }

private:
    bool prepare(UINT sourceWidth, UINT sourceHeight, std::string* err);
    // The view the video processor reads `bgra` through: on the texture itself, or on our copy of it.
    ID3D11VideoProcessorInputView* inputFor(ID3D11Texture2D* bgra, const D3D11_TEXTURE2D_DESC& desc,
                                            std::string* err);

    static constexpr size_t kRing = 4;  // an encoder may still hold the previous picture

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11VideoDevice> videoDevice_;
    Microsoft::WRL::ComPtr<ID3D11VideoContext1> videoContext_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorEnumerator> enumerator_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessor> processor_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> input_;  // copy, only for textures that cannot be read directly
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorInputView> inputView_;
    // The last texture a direct view was tried on (held, so that its address cannot be reused) and that view,
    // null when the texture has to be copied.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> direct_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorInputView> directView_;
    std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>, kRing> outputs_;
    std::array<Microsoft::WRL::ComPtr<ID3D11VideoProcessorOutputView>, kRing> outputViews_;
    UINT sourceWidth_ = 0;
    UINT sourceHeight_ = 0;
    int width_ = 0;
    int height_ = 0;
    int fps_ = 30;
    size_t next_ = 0;
};

}  // namespace ed::host
