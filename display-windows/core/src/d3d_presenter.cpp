// SPDX-License-Identifier: GPL-3.0-only
// D3D11 presenter. Only Windows 7 entry points are imported; newer DXGI features are queried as
// interfaces at run time.
#include <dxgi1_5.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

#include "d3d_util.h"
#include "ed/display/presenter.h"
#include "ed/log/log.h"
#include "psOverlay.h"
#include "psVideo.h"
#include "vsQuad.h"

using Microsoft::WRL::ComPtr;

namespace ed::display {
namespace {

using detail::hrText;

struct OverlayData {
  int x = 0, y = 0, width = 0, height = 0;
  std::vector<std::uint8_t> pixels;
};

struct OverlayTexture {
  ComPtr<ID3D11ShaderResourceView> view;
  RECT rect{};
};

class D3dPresenter final : public IPresenter {
 public:
  D3dPresenter() : repainter_([this] { repaintLoop(); }) {}

  ~D3dPresenter() override {
    {
      std::lock_guard lock(signalMutex_);
      stop_ = true;
    }
    signal_.notify_all();
    repainter_.join();
    std::lock_guard lock(mutex_);
    releaseDevice();
  }

  bool attach(HWND window) override {
    std::lock_guard lock(mutex_);
    if (window != window_) releaseSwapChain();
    window_ = window;
    return window && IsWindow(window);
  }

  PresentResult present(const DecodedFrame& frame) override {
    std::lock_guard lock(mutex_);
    if (!window_ || frame.width <= 0 || frame.height <= 0 || (!frame.texture && !frame.y)) return {};
    ComPtr<ID3D11Device> wanted;
    if (frame.texture) frame.texture->GetDevice(&wanted);
    if (!ensureDevice(wanted.Get())) return {};
    const HRESULT hr = upload(frame);
    if (FAILED(hr)) return failure(hr, "upload frame");
    return render();
  }

  void setOverlay(const OverlayBitmap* overlay) override { setOverlays(overlay, overlay ? 1 : 0); }

  void setOverlays(const OverlayBitmap* overlays, std::size_t count) override {
    std::vector<OverlayData> list;
    for (std::size_t n = 0; overlays && n < count; ++n) {
      const OverlayBitmap& o = overlays[n];
      if (!o.pixels || o.width <= 0 || o.height <= 0 || o.width > 4096 || o.height > 4096) continue;
      OverlayData data{o.x, o.y, o.width, o.height, {}};
      const std::size_t row = static_cast<std::size_t>(data.width) * 4;
      const std::size_t stride = o.stride ? static_cast<std::size_t>(o.stride) : row;
      data.pixels.resize(row * data.height);
      for (int i = 0; i < data.height; ++i)
        std::memcpy(data.pixels.data() + row * i, o.pixels + stride * i, row);
      list.push_back(std::move(data));
    }
    {
      std::lock_guard lock(signalMutex_);
      pendingOverlays_ = std::move(list);
      overlayChanged_ = true;
      dirty_ = true;
    }
    signal_.notify_all();
  }

  PresentResult clear() override {
    std::lock_guard lock(mutex_);
    hasVideo_ = false;
    if (!window_ || !ensureDevice(nullptr)) return {};
    return render();
  }

  // No mutex_ here: the present thread may hold it while waiting, and the UI thread calls this.
  void setVsync(bool on) override {
    if (vsync_.exchange(on) != on) log::info("presenter: vsync {}", on ? "on" : "off");
  }

  void invalidate() override {
    {
      std::lock_guard lock(signalMutex_);
      dirty_ = true;
    }
    signal_.notify_all();
  }

  bool snapshot(int width, int height, Snapshot& out) override {
    std::lock_guard lock(mutex_);
    if (!ensureDevice(nullptr)) return false;
    if (width <= 0 || height <= 0) {
      RECT rc{};
      if (!window_ || !GetClientRect(window_, &rc)) return false;
      width = rc.right;
      height = rc.bottom;
    }
    if (width <= 0 || height <= 0) return false;
    takeOverlay(false);

    D3D11_TEXTURE2D_DESC d{};
    d.Width = static_cast<UINT>(width);
    d.Height = static_cast<UINT>(height);
    d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target, staging;
    ComPtr<ID3D11RenderTargetView> view;
    if (FAILED(device_->CreateTexture2D(&d, nullptr, &target)) ||
        FAILED(device_->CreateRenderTargetView(target.Get(), nullptr, &view)))
      return false;
    d.BindFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(device_->CreateTexture2D(&d, nullptr, &staging))) return false;

    draw(view.Get(), width, height);
    context_->CopyResource(staging.Get(), target.Get());
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(context_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
    out.width = width;
    out.height = height;
    const std::size_t row = static_cast<std::size_t>(width) * 4;
    out.bgra.resize(row * height);
    for (int i = 0; i < height; ++i)
      std::memcpy(out.bgra.data() + row * i,
                  static_cast<const std::uint8_t*>(map.pData) + static_cast<std::size_t>(map.RowPitch) * i, row);
    context_->Unmap(staging.Get(), 0);
    return true;
  }

 private:
  // Waits for overlay/size changes that no video frame has shown yet.
  void repaintLoop() {
    using namespace std::chrono_literals;
    std::unique_lock signal(signalMutex_);
    while (!stop_) {
      signal_.wait_for(signal, 100ms, [this] { return stop_ || dirty_; });
      if (stop_) break;
      // Give a running video stream the chance to carry the change.
      if (dirty_ && signal_.wait_for(signal, 40ms, [this] { return stop_; })) break;
      const bool dirty = dirty_;
      signal.unlock();
      {
        std::lock_guard lock(mutex_);
        if (window_ && swapChain_ && (dirty || sizeChanged())) render();
        // Without a swap chain there is nothing to repaint; the new bitmap stays queued for the first frame.
      }
      signal.lock();
      if (dirty && !swapChainExists_) dirty_ = false;
    }
  }

  bool sizeChanged() const {
    RECT rc{};
    return GetClientRect(window_, &rc) && rc.right > 0 && rc.bottom > 0 &&
           (rc.right != bufferWidth_ || rc.bottom != bufferHeight_);
  }

  void releaseSwapChain() {
    if (context_) {
      context_->ClearState();
      context_->Flush();  // flip model: the window must be free before a new chain is created
    }
    renderTarget_.Reset();
    swapChain_.Reset();
    swapChainExists_ = false;
    if (waitable_) CloseHandle(waitable_);
    waitable_ = nullptr;
    bufferWidth_ = bufferHeight_ = 0;
  }

  void releaseDevice() {
    releaseSwapChain();
    lumaView_.Reset();
    chromaView_.Reset();
    luma_.Reset();
    chroma_.Reset();
    nv12_.Reset();
    overlays_.clear();
    vs_.Reset();
    psVideo_.Reset();
    psOverlay_.Reset();
    layout_.Reset();
    corners_.Reset();
    params_.Reset();
    sampler_.Reset();
    point_.Reset();
    blend_.Reset();
    context_.Reset();
    device_.Reset();
    hasVideo_ = false;
    videoWidth_ = videoHeight_ = 0;
  }

  // Uses `wanted` (the decoder's device) when given, else keeps or creates one.
  bool ensureDevice(ID3D11Device* wanted) {
    if (device_ && FAILED(device_->GetDeviceRemovedReason())) releaseDevice();
    if (device_ && (!wanted || wanted == device_.Get())) return true;
    releaseDevice();
    if (wanted) {
      if (FAILED(wanted->GetDeviceRemovedReason())) return false;
      device_ = wanted;
      device_->GetImmediateContext(&context_);
    } else {
      HRESULT hr = detail::createDevice(nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, device_, context_);
      if (FAILED(hr)) {
        log::error("presenter: {}", hrText("D3D11CreateDevice", hr));
        return false;
      }
    }
    const HRESULT hr = createPipeline();
    if (FAILED(hr)) {
      log::error("presenter: {}", hrText("create pipeline", hr));
      releaseDevice();
      return false;
    }
    // The overlay texture belongs to the old device.
    std::lock_guard lock(signalMutex_);
    overlayChanged_ = true;
    return true;
  }

  HRESULT createPipeline() {
    HRESULT hr = device_->CreateVertexShader(g_vsQuad, sizeof(g_vsQuad), nullptr, &vs_);
    if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(g_psVideo, sizeof(g_psVideo), nullptr, &psVideo_);
    if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(g_psOverlay, sizeof(g_psOverlay), nullptr, &psOverlay_);
    const D3D11_INPUT_ELEMENT_DESC element{"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0,
                                           D3D11_INPUT_PER_VERTEX_DATA, 0};
    if (SUCCEEDED(hr)) hr = device_->CreateInputLayout(&element, 1, g_vsQuad, sizeof(g_vsQuad), &layout_);
    if (FAILED(hr)) return hr;

    const float corners[] = {0, 0, 2, 0, 0, 2};
    D3D11_BUFFER_DESC b{sizeof(corners), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA init{corners, 0, 0};
    hr = device_->CreateBuffer(&b, &init, &corners_);
    b = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&b, nullptr, &params_);

    D3D11_SAMPLER_DESC s{};
    s.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.ComparisonFunc = D3D11_COMPARISON_NEVER;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    if (SUCCEEDED(hr)) hr = device_->CreateSamplerState(&s, &sampler_);
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    if (SUCCEEDED(hr)) hr = device_->CreateSamplerState(&s, &point_);

    D3D11_BLEND_DESC blend{};
    auto& rt = blend.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
    rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (SUCCEEDED(hr)) hr = device_->CreateBlendState(&blend, &blend_);
    return hr;
  }

  HRESULT createPlane(UINT width, UINT height, DXGI_FORMAT format, DXGI_FORMAT viewFormat,
                      ComPtr<ID3D11Texture2D>& texture, ComPtr<ID3D11ShaderResourceView>* view) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = width;
    d.Height = height;
    d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = format;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    HRESULT hr = device_->CreateTexture2D(&d, nullptr, &texture);
    if (FAILED(hr) || !view) return hr;
    D3D11_SHADER_RESOURCE_VIEW_DESC v{};
    v.Format = viewFormat;
    v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    v.Texture2D.MipLevels = 1;
    return device_->CreateShaderResourceView(texture.Get(), &v, view->ReleaseAndGetAddressOf());
  }

  // Keeps a private copy of the picture, so the decoder gets its surface back and repaints work.
  HRESULT upload(const DecodedFrame& f) {
    const bool hardware = f.texture != nullptr;
    const UINT w = static_cast<UINT>(f.width + 1) & ~1u;
    const UINT h = static_cast<UINT>(f.height + 1) & ~1u;
    if (static_cast<int>(w) != videoWidth_ || static_cast<int>(h) != videoHeight_ ||
        hardware != (nv12_ != nullptr)) {
      hasVideo_ = false;
      videoWidth_ = videoHeight_ = 0;
      lumaView_.Reset();
      chromaView_.Reset();
      luma_.Reset();
      chroma_.Reset();
      nv12_.Reset();
      HRESULT hr = S_OK;
      if (hardware) {
        hr = createPlane(w, h, DXGI_FORMAT_NV12, DXGI_FORMAT_R8_UNORM, nv12_, &lumaView_);
        if (SUCCEEDED(hr)) {
          D3D11_SHADER_RESOURCE_VIEW_DESC v{};
          v.Format = DXGI_FORMAT_R8G8_UNORM;
          v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
          v.Texture2D.MipLevels = 1;
          hr = device_->CreateShaderResourceView(nv12_.Get(), &v, &chromaView_);
        }
      } else {
        // Two plain textures: NV12 textures do not exist on Windows 7.
        hr = createPlane(w, h, DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8_UNORM, luma_, &lumaView_);
        if (SUCCEEDED(hr))
          hr = createPlane(w / 2, h / 2, DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_R8G8_UNORM, chroma_, &chromaView_);
      }
      if (FAILED(hr)) return hr;
      videoWidth_ = static_cast<int>(w);
      videoHeight_ = static_cast<int>(h);
    }
    if (hardware) {
      const D3D11_BOX box{static_cast<UINT>(f.cropX), static_cast<UINT>(f.cropY), 0,
                          static_cast<UINT>(f.cropX) + w, static_cast<UINT>(f.cropY) + h, 1};
      context_->CopySubresourceRegion(nv12_.Get(), 0, 0, 0, 0, f.texture.Get(), f.arraySlice, &box);
    } else {
      context_->UpdateSubresource(luma_.Get(), 0, nullptr, f.y, static_cast<UINT>(f.stride), 0);
      context_->UpdateSubresource(chroma_.Get(), 0, nullptr, f.uv, static_cast<UINT>(f.stride), 0);
    }
    hasVideo_ = true;
    return S_OK;
  }

  HRESULT createSwapChain(int width, int height) {
    ComPtr<IDXGIDevice1> dxgiDevice;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory1> factory;
    HRESULT hr = device_.As(&dxgiDevice);
    if (SUCCEEDED(hr)) hr = dxgiDevice->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return hr;

    tearing_ = false;
    ComPtr<IDXGIFactory5> factory5;
    BOOL allow = FALSE;
    if (SUCCEEDED(factory.As(&factory5)) &&
        SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow))))
      tearing_ = allow != FALSE;

    ComPtr<IDXGIFactory2> factory2;
    if (SUCCEEDED(factory.As(&factory2))) {
      DXGI_SWAP_CHAIN_DESC1 d{};
      d.Width = static_cast<UINT>(width);
      d.Height = static_cast<UINT>(height);
      d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      d.SampleDesc.Count = 1;
      d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
      d.BufferCount = 3;  // one spare, so a new frame can replace a queued one instead of waiting
      d.Scaling = DXGI_SCALING_STRETCH;
      struct Attempt {
        DXGI_SWAP_EFFECT effect;
        UINT flags;
      };
      const UINT waitable = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
      const UINT tear = tearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u;
      const Attempt attempts[] = {{DXGI_SWAP_EFFECT_FLIP_DISCARD, waitable | tear},
                                  {DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, waitable}};
      for (const Attempt& a : attempts) {
        d.SwapEffect = a.effect;
        d.Flags = a.flags;
        ComPtr<IDXGISwapChain1> chain;
        hr = factory2->CreateSwapChainForHwnd(device_.Get(), window_, &d, nullptr, nullptr, &chain);
        if (FAILED(hr)) continue;
        swapChain_ = chain;
        swapFlags_ = a.flags;
        tearing_ = (a.flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0;
        ComPtr<IDXGISwapChain2> chain2;
        if (SUCCEEDED(chain.As(&chain2)) && SUCCEEDED(chain2->SetMaximumFrameLatency(1)))
          waitable_ = chain2->GetFrameLatencyWaitableObject();
        break;
      }
    }
    flip_ = swapChain_ != nullptr;
    if (!flip_) {
      DXGI_SWAP_CHAIN_DESC d{};
      d.BufferDesc.Width = static_cast<UINT>(width);
      d.BufferDesc.Height = static_cast<UINT>(height);
      d.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      d.SampleDesc.Count = 1;
      d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
      d.BufferCount = 1;
      d.OutputWindow = window_;
      d.Windowed = TRUE;
      d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
      hr = factory->CreateSwapChain(device_.Get(), &d, &swapChain_);
      if (FAILED(hr)) return hr;
      swapFlags_ = 0;
      tearing_ = false;
      const HRESULT latency = dxgiDevice->SetMaximumFrameLatency(1);
      if (FAILED(latency)) log::warn("presenter: {}", hrText("SetMaximumFrameLatency", latency));
    }
    hr = factory->MakeWindowAssociation(window_, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    if (FAILED(hr)) log::debug("presenter: {}", hrText("MakeWindowAssociation", hr));
    bufferWidth_ = width;
    bufferHeight_ = height;
    swapChainExists_ = true;
    log::info("presenter: {} swap chain {}x{}{}{}", flip_ ? "flip model" : "bitblt", width, height,
              waitable_ ? ", waitable" : "", tearing_ ? ", tearing supported" : "");
    return S_OK;
  }

  // Moves the latest overlay from the UI thread's slot into a texture.
  void takeOverlay(bool presenting) {
    std::vector<OverlayData> list;
    bool changed = false;
    {
      std::lock_guard lock(signalMutex_);
      if (presenting) dirty_ = false;
      if (overlayChanged_) {
        overlayChanged_ = false;
        list = pendingOverlays_;  // kept: a new device needs them again
        changed = true;
      }
    }
    if (!changed) return;
    overlays_.clear();
    for (const OverlayData& data : list) {
      D3D11_TEXTURE2D_DESC d{};
      d.Width = static_cast<UINT>(data.width);
      d.Height = static_cast<UINT>(data.height);
      d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
      d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      D3D11_SUBRESOURCE_DATA init{data.pixels.data(), static_cast<UINT>(data.width) * 4, 0};
      ComPtr<ID3D11Texture2D> texture;
      OverlayTexture overlay;
      HRESULT hr = device_->CreateTexture2D(&d, &init, &texture);
      if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(texture.Get(), nullptr, &overlay.view);
      if (FAILED(hr)) {
        log::warn("presenter: {}", hrText("overlay texture", hr));
        continue;
      }
      overlay.rect = {data.x, data.y, data.x + data.width, data.y + data.height};
      overlays_.push_back(std::move(overlay));
    }
  }

  void viewport(float x, float y, float w, float h) {
    const D3D11_VIEWPORT v{x, y, w, h, 0.0f, 1.0f};
    context_->RSSetViewports(1, &v);
  }

  void draw(ID3D11RenderTargetView* target, int width, int height) {
    const float black[4] = {0, 0, 0, 1};
    context_->ClearRenderTargetView(target, black);
    context_->OMSetRenderTargets(1, &target, nullptr);
    context_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
    context_->RSSetState(nullptr);
    context_->IASetInputLayout(layout_.Get());
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const UINT stride = 2 * sizeof(float), offset = 0;
    context_->IASetVertexBuffers(0, 1, corners_.GetAddressOf(), &stride, &offset);
    context_->VSSetShader(vs_.Get(), nullptr, 0);

    if (hasVideo_) {
      // Largest centred rectangle with the picture's aspect ratio, snapped to whole pixels.
      const double scale = std::min(static_cast<double>(width) / videoWidth_,
                                    static_cast<double>(height) / videoHeight_);
      const int w = std::min(width, static_cast<int>(std::lround(videoWidth_ * scale)));
      const int h = std::min(height, static_cast<int>(std::lround(videoHeight_ * scale)));
      viewport(static_cast<float>((width - w) / 2), static_cast<float>((height - h) / 2),
               static_cast<float>(w), static_cast<float>(h));
      const float params[4] = {0.5f / static_cast<float>(videoWidth_), 0, 0, 0};
      context_->UpdateSubresource(params_.Get(), 0, nullptr, params, 0, 0);
      ID3D11ShaderResourceView* views[] = {lumaView_.Get(), chromaView_.Get()};
      context_->PSSetShader(psVideo_.Get(), nullptr, 0);
      context_->PSSetConstantBuffers(0, 1, params_.GetAddressOf());
      context_->PSSetSamplers(0, 1, sampler_.GetAddressOf());
      context_->PSSetShaderResources(0, 2, views);
      context_->Draw(3, 0);
    }
    for (const OverlayTexture& o : overlays_) {
      viewport(static_cast<float>(o.rect.left), static_cast<float>(o.rect.top),
               static_cast<float>(o.rect.right - o.rect.left), static_cast<float>(o.rect.bottom - o.rect.top));
      context_->OMSetBlendState(blend_.Get(), nullptr, 0xFFFFFFFFu);
      context_->PSSetShader(psOverlay_.Get(), nullptr, 0);
      context_->PSSetSamplers(0, 1, point_.GetAddressOf());
      context_->PSSetShaderResources(0, 1, o.view.GetAddressOf());
      context_->Draw(3, 0);
    }
    ID3D11ShaderResourceView* none[2] = {};
    context_->PSSetShaderResources(0, 2, none);
    context_->OMSetRenderTargets(0, nullptr, nullptr);
  }

  PresentResult failure(HRESULT hr, const char* what) {
    log::warn("presenter: {}", hrText(what, hr));
    if (detail::isDeviceLost(hr) || (device_ && FAILED(device_->GetDeviceRemovedReason()))) {
      releaseDevice();
      return {PresentStatus::DeviceLost, 0};
    }
    releaseSwapChain();
    return {PresentStatus::Failed, 0};
  }

  PresentResult render() {
    takeOverlay(true);
    RECT rc{};
    if (!GetClientRect(window_, &rc)) return {};
    if (rc.right <= 0 || rc.bottom <= 0 || IsIconic(window_)) return {PresentStatus::Skipped, 0};

    HRESULT hr = S_OK;
    if (!swapChain_) {
      hr = createSwapChain(rc.right, rc.bottom);
      if (FAILED(hr)) return failure(hr, "create swap chain");
    } else if (rc.right != bufferWidth_ || rc.bottom != bufferHeight_) {
      renderTarget_.Reset();
      hr = swapChain_->ResizeBuffers(0, static_cast<UINT>(rc.right), static_cast<UINT>(rc.bottom),
                                     DXGI_FORMAT_UNKNOWN, swapFlags_);
      if (FAILED(hr)) return failure(hr, "ResizeBuffers");
      bufferWidth_ = rc.right;
      bufferHeight_ = rc.bottom;
    }
    // Bounded: a window that is not composed may never signal.
    if (waitable_) WaitForSingleObjectEx(waitable_, 20, FALSE);
    if (!renderTarget_) {
      ComPtr<ID3D11Texture2D> back;
      hr = swapChain_->GetBuffer(0, IID_PPV_ARGS(&back));
      if (SUCCEEDED(hr)) hr = device_->CreateRenderTargetView(back.Get(), nullptr, &renderTarget_);
      if (FAILED(hr)) return failure(hr, "back buffer");
    }
    draw(renderTarget_.Get(), bufferWidth_, bufferHeight_);
    // Flip model: interval 0 without tearing is already synced by the compositor; interval 1 would queue
    // frames at the refresh pace. The bitblt model needs interval 1 to sync.
    const bool vsync = vsync_.load();
    hr = swapChain_->Present(vsync && !flip_ ? 1 : 0, !vsync && tearing_ ? DXGI_PRESENT_ALLOW_TEARING : 0);
    const std::uint64_t now = detail::nowUs();
    if (hr == DXGI_STATUS_OCCLUDED) return {PresentStatus::Occluded, now};
    if (FAILED(hr)) return failure(hr, "Present");
    return {PresentStatus::Ok, now};
  }

  // mutex_ guards all D3D state; signalMutex_ only the hand-over from other threads.
  // Lock order: mutex_ before signalMutex_.
  std::mutex mutex_;
  std::mutex signalMutex_;
  std::condition_variable signal_;
  std::vector<OverlayData> pendingOverlays_;
  bool overlayChanged_ = false;
  bool dirty_ = false;
  bool stop_ = false;
  std::atomic<bool> swapChainExists_{false};
  std::atomic<bool> vsync_{true};

  HWND window_ = nullptr;
  ComPtr<ID3D11Device> device_;
  ComPtr<ID3D11DeviceContext> context_;
  ComPtr<IDXGISwapChain> swapChain_;
  ComPtr<ID3D11RenderTargetView> renderTarget_;
  HANDLE waitable_ = nullptr;
  UINT swapFlags_ = 0;
  bool tearing_ = false;  // the chain allows tearing presents
  bool flip_ = false;
  int bufferWidth_ = 0;
  int bufferHeight_ = 0;

  ComPtr<ID3D11VertexShader> vs_;
  ComPtr<ID3D11PixelShader> psVideo_, psOverlay_;
  ComPtr<ID3D11InputLayout> layout_;
  ComPtr<ID3D11Buffer> corners_, params_;
  ComPtr<ID3D11SamplerState> sampler_, point_;
  ComPtr<ID3D11BlendState> blend_;

  ComPtr<ID3D11Texture2D> nv12_, luma_, chroma_;
  ComPtr<ID3D11ShaderResourceView> lumaView_, chromaView_;
  std::vector<OverlayTexture> overlays_;
  int videoWidth_ = 0;
  int videoHeight_ = 0;
  bool hasVideo_ = false;

  std::thread repainter_;  // last member: everything above exists before it starts
};

}  // namespace

std::unique_ptr<IPresenter> createPresenter() { return std::make_unique<D3dPresenter>(); }

}  // namespace ed::display
