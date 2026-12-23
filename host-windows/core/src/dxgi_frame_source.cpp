// SPDX-License-Identifier: GPL-3.0-only
// DXGI Desktop Duplication (ADR-002).
#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>

#include <algorithm>
#include <vector>

#include "desktop_compositor.h"
#include "ed/host/clock.h"
#include "ed/host/frame_source.h"
#include "ed/log/log.h"
#include "test_hooks.h"
#include "win_util.h"

namespace ed::host {
namespace {

constexpr std::uint64_t kRetryUs = 200'000;

class DxgiFrameSource final : public IFrameSource {
public:
    bool start(const OutputInfo& output, std::string* err) override {
        info_ = output;
        duplication_.Reset();
        device_.Reset();
        compositor_ = DesktopCompositor{};
        pointerVisible_ = false;
        lost_ = false;

        const ComPtr<IDXGIAdapter1> adapter = findAdapter(output.adapter);
        if (!adapter) return fail(err, "the adapter of the output is gone");
        device_ = createDevice(adapter.Get(), err);
        if (!device_ || !compositor_.init(device_.Get(), err) || !duplicate(err)) {
            device_.Reset();
            return false;
        }
        return true;
    }

    ID3D11Device* device() override { return device_.Get(); }
    bool lost() const override { return lost_; }

    void lose() {
        duplication_.Reset();
        if (!lost_) log::warn("desktop duplication of {} lost, re-creating it", narrow(info_.deviceName));
        lost_ = true;
        nextRetryUs_ = qpcNowUs() + kRetryUs;
    }

    std::optional<CapturedFrame> acquire(int timeoutMs) override {
        if (!device_) return std::nullopt;
        const std::uint64_t deadline = qpcNowUs() + static_cast<std::uint64_t>(std::max(timeoutMs, 0)) * 1000;
        for (;;) {
            const std::uint64_t now = qpcNowUs();
            const std::uint64_t leftUs = now < deadline ? deadline - now : 0;
            if (!duplication_ && now >= nextRetryUs_) {
                std::string error;
                if (duplicate(&error)) {
                    log::info("desktop duplication of {} restored", narrow(info_.deviceName));
                    lost_ = false;
                } else {
                    log::debug("re-creating desktop duplication: {}", error);
                    nextRetryUs_ = now + kRetryUs;
                }
            }
            if (!duplication_) {
                if (leftUs == 0) return lastFrame();
                Sleep(static_cast<DWORD>(std::min<std::uint64_t>(leftUs / 1000 + 1, 10)));
                continue;
            }

            DXGI_OUTDUPL_FRAME_INFO frame{};
            ComPtr<IDXGIResource> resource;
            const HRESULT hr =
                duplication_->AcquireNextFrame(static_cast<UINT>((leftUs + 999) / 1000), &frame, &resource);
            if (hr == DXGI_ERROR_WAIT_TIMEOUT) return lastFrame();
            if (FAILED(hr)) {
                lose();
                continue;
            }
            std::uint64_t captureUs = 0;
            const bool changed = take(frame, resource.Get(), captureUs);
            resource.Reset();
            if (FAILED(duplication_->ReleaseFrame())) lose();
            if (changed) return CapturedFrame{compositor_.output(), captureUs, true};
            if (leftUs == 0) return lastFrame();
        }
    }

private:
    std::optional<CapturedFrame> lastFrame() {
        if (!compositor_.output()) return std::nullopt;
        return CapturedFrame{compositor_.output(), qpcNowUs(), false};
    }

    // (Re-)creates the duplication; the output is looked up again as a mode change invalidates it.
    bool duplicate(std::string* err) {
        const ComPtr<IDXGIAdapter1> adapter = findAdapter(info_.adapter);
        if (!adapter) return fail(err, "the adapter of the output is gone");
        for (UINT i = 0;; ++i) {
            ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(i, &output) != S_OK)
                return fail(err, "output " + narrow(info_.deviceName) + " not found");
            DXGI_OUTPUT_DESC desc{};
            if (FAILED(output->GetDesc(&desc)) || info_.deviceName != desc.DeviceName) continue;
            ComPtr<IDXGIOutput1> output1;
            HRESULT hr = output.As(&output1);
            if (SUCCEEDED(hr)) hr = output1->DuplicateOutput(device_.Get(), &duplication_);
            if (FAILED(hr)) return failHr(err, "DuplicateOutput", hr);
            DXGI_OUTDUPL_DESC duplication{};
            duplication_->GetDesc(&duplication);
            rotation_ = duplication.Rotation;
            needImage_ = true;
            return true;
        }
    }

    // Applies one acquired frame; true when the picture changed.
    bool take(const DXGI_OUTDUPL_FRAME_INFO& frame, IDXGIResource* resource, std::uint64_t& captureUs) {
        std::string error;
        bool desktopChanged = false;
        if ((frame.LastPresentTime.QuadPart != 0 || needImage_) && resource) {
            ComPtr<ID3D11Texture2D> image;
            if (SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&image)))) {
                desktopChanged = compositor_.updateDesktop(image.Get(), rotation_, &error);
                if (desktopChanged) needImage_ = false;
                else log::warn("capture: {}", error);
            }
        }

        bool pointerChanged = false;
        if (frame.PointerShapeBufferSize != 0) pointerChanged = readPointerShape(frame.PointerShapeBufferSize);
        if (frame.LastMouseUpdateTime.QuadPart != 0) {
            const bool visible = frame.PointerPosition.Visible != FALSE;
            const POINT position = frame.PointerPosition.Position;  // top-left of the shape
            if (visible != pointerVisible_ ||
                (visible && (position.x != pointerPosition_.x || position.y != pointerPosition_.y)))
                pointerChanged = true;
            pointerVisible_ = visible;
            if (visible) pointerPosition_ = position;
        }
        if (!compositor_.hasDesktop() || !(desktopChanged || pointerChanged)) return false;
        if (!desktopChanged && !pointerVisible_ && !pointerWasDrawn_) return false;  // hidden shape changed
        if (!compositor_.compose(pointerVisible_, pointerPosition_.x, pointerPosition_.y, &error)) {
            log::warn("capture: {}", error);
            return false;
        }
        pointerWasDrawn_ = pointerVisible_;

        const LARGE_INTEGER time = frame.LastPresentTime.QuadPart != 0 ? frame.LastPresentTime
                                                                       : frame.LastMouseUpdateTime;
        captureUs = time.QuadPart != 0 ? qpcToUs(time.QuadPart) : qpcNowUs();
        return true;
    }

    bool readPointerShape(UINT size) {
        shape_.resize(size);
        UINT required = 0;
        DXGI_OUTDUPL_POINTER_SHAPE_INFO shape{};
        if (FAILED(duplication_->GetFramePointerShape(size, shape_.data(), &required, &shape))) return false;
        std::string error;
        const PointerImage image =
            decodePointerShape(shape.Type, static_cast<int>(shape.Width), static_cast<int>(shape.Height),
                               static_cast<int>(shape.Pitch), shape_);
        if (!compositor_.setPointerShape(image, &error)) {
            log::warn("capture: {}", error);
            return false;
        }
        return true;
    }

    OutputInfo info_;
    ComPtr<ID3D11Device> device_;
    ComPtr<IDXGIOutputDuplication> duplication_;
    DesktopCompositor compositor_;
    DXGI_MODE_ROTATION rotation_ = DXGI_MODE_ROTATION_IDENTITY;
    std::vector<std::uint8_t> shape_;
    POINT pointerPosition_{};
    bool pointerVisible_ = false;
    bool pointerWasDrawn_ = false;
    bool needImage_ = true;
    bool lost_ = false;
    std::uint64_t nextRetryUs_ = 0;
};

}  // namespace

std::unique_ptr<IFrameSource> createDxgiFrameSource() { return std::make_unique<DxgiFrameSource>(); }

void testing::loseDuplication(IFrameSource& source) { static_cast<DxgiFrameSource&>(source).lose(); }

}  // namespace ed::host
