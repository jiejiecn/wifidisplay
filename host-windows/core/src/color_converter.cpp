// SPDX-License-Identifier: GPL-3.0-only
#include "color_converter.h"

#include <algorithm>

#include "win_util.h"

namespace ed::host {

RECT letterboxRect(int sourceWidth, int sourceHeight, int width, int height) noexcept {
    int w = width;
    int h = height;
    if (sourceWidth > 0 && sourceHeight > 0) {
        if (static_cast<long long>(sourceWidth) * height >= static_cast<long long>(sourceHeight) * width)
            h = static_cast<int>(static_cast<long long>(width) * sourceHeight / sourceWidth);
        else
            w = static_cast<int>(static_cast<long long>(height) * sourceWidth / sourceHeight);
    }
    w = std::max(2, w & ~1);  // NV12 chroma is subsampled
    h = std::max(2, h & ~1);
    const int left = ((width - w) / 2) & ~1;
    const int top = ((height - h) / 2) & ~1;
    return {left, top, left + w, top + h};
}

bool ColorConverter::init(ID3D11Device* device, int width, int height, int fps, std::string* err) {
    device_ = device;
    device_->GetImmediateContext(&context_);
    width_ = width;
    height_ = height;
    fps_ = fps;
    sourceWidth_ = sourceHeight_ = 0;
    HRESULT hr = device_.As(&videoDevice_);
    if (SUCCEEDED(hr)) hr = context_.As(&videoContext_);
    return SUCCEEDED(hr) || failHr(err, "D3D11 video support", hr);
}

bool ColorConverter::prepare(UINT sourceWidth, UINT sourceHeight, std::string* err) {
    if (sourceWidth == sourceWidth_ && sourceHeight == sourceHeight_) return true;
    sourceWidth_ = sourceHeight_ = 0;
    inputView_.Reset();
    input_.Reset();
    directView_.Reset();
    direct_.Reset();
    processor_.Reset();

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
    content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    content.InputFrameRate = {static_cast<UINT>(fps_), 1};
    content.InputWidth = sourceWidth;
    content.InputHeight = sourceHeight;
    content.OutputFrameRate = content.InputFrameRate;
    content.OutputWidth = static_cast<UINT>(width_);
    content.OutputHeight = static_cast<UINT>(height_);
    content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
    HRESULT hr = videoDevice_->CreateVideoProcessorEnumerator(&content, enumerator_.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr)) hr = videoDevice_->CreateVideoProcessor(enumerator_.Get(), 0, &processor_);
    if (FAILED(hr)) return failHr(err, "creating the video processor", hr);

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width_);
    desc.Height = static_cast<UINT>(height_);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_NV12;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    const D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outputDesc{D3D11_VPOV_DIMENSION_TEXTURE2D, {}};
    for (size_t i = 0; i < kRing && SUCCEEDED(hr); ++i) {
        outputViews_[i].Reset();
        hr = device_->CreateTexture2D(&desc, nullptr, outputs_[i].ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr))
            hr = videoDevice_->CreateVideoProcessorOutputView(outputs_[i].Get(), enumerator_.Get(), &outputDesc,
                                                              &outputViews_[i]);
    }
    if (FAILED(hr)) return failHr(err, "creating the conversion textures", hr);

    ID3D11VideoProcessor* p = processor_.Get();
    const RECT source{0, 0, static_cast<LONG>(sourceWidth), static_cast<LONG>(sourceHeight)};
    const RECT target{0, 0, width_, height_};
    const RECT picture = letterboxRect(static_cast<int>(sourceWidth), static_cast<int>(sourceHeight), width_, height_);
    const D3D11_VIDEO_COLOR black{.RGBA = {0.0f, 0.0f, 0.0f, 1.0f}};
    videoContext_->VideoProcessorSetStreamFrameFormat(p, 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
    videoContext_->VideoProcessorSetStreamAutoProcessingMode(p, 0, FALSE);
    videoContext_->VideoProcessorSetStreamSourceRect(p, 0, TRUE, &source);
    videoContext_->VideoProcessorSetStreamDestRect(p, 0, TRUE, &picture);
    videoContext_->VideoProcessorSetOutputTargetRect(p, TRUE, &target);
    videoContext_->VideoProcessorSetOutputBackgroundColor(p, FALSE, &black);
    videoContext_->VideoProcessorSetStreamColorSpace1(p, 0, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
    videoContext_->VideoProcessorSetOutputColorSpace1(p, DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709);
    sourceWidth_ = sourceWidth;
    sourceHeight_ = sourceHeight;
    return true;
}

ID3D11VideoProcessorInputView* ColorConverter::inputFor(ID3D11Texture2D* bgra, const D3D11_TEXTURE2D_DESC& desc,
                                                        std::string* err) {
    const D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC viewDesc{0, D3D11_VPIV_DIMENSION_TEXTURE2D, {0, 0}};
    if (direct_.Get() != bgra) {
        direct_ = bgra;
        directView_.Reset();
        // An input view needs a render target (or decoder/unbound) texture; shader resource alone is refused.
        if ((desc.BindFlags & D3D11_BIND_RENDER_TARGET) &&
            FAILED(videoDevice_->CreateVideoProcessorInputView(bgra, enumerator_.Get(), &viewDesc, &directView_)))
            directView_.Reset();
    }
    if (directView_) return directView_.Get();

    if (!inputView_) {
        D3D11_TEXTURE2D_DESC own{};
        own.Width = desc.Width;
        own.Height = desc.Height;
        own.MipLevels = 1;
        own.ArraySize = 1;
        own.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        own.SampleDesc.Count = 1;
        own.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        HRESULT hr = device_->CreateTexture2D(&own, nullptr, input_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr))
            hr = videoDevice_->CreateVideoProcessorInputView(input_.Get(), enumerator_.Get(), &viewDesc, &inputView_);
        if (FAILED(hr)) {
            failHr(err, "creating the conversion input", hr);
            return nullptr;
        }
    }
    context_->CopyResource(input_.Get(), bgra);
    return inputView_.Get();
}

ID3D11Texture2D* ColorConverter::convert(ID3D11Texture2D* bgra, std::string* err) {
    D3D11_TEXTURE2D_DESC desc{};
    bgra->GetDesc(&desc);
    if (!prepare(desc.Width, desc.Height, err)) return nullptr;
    ID3D11VideoProcessorInputView* view = inputFor(bgra, desc, err);
    if (!view) return nullptr;
    const size_t slot = next_;
    next_ = (next_ + 1) % kRing;
    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.pInputSurface = view;
    const HRESULT hr = videoContext_->VideoProcessorBlt(processor_.Get(), outputViews_[slot].Get(), 0, 1, &stream);
    if (FAILED(hr)) {
        failHr(err, "VideoProcessorBlt", hr);
        return nullptr;
    }
    return outputs_[slot].Get();
}

}  // namespace ed::host
