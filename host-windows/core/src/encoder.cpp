// SPDX-License-Identifier: GPL-3.0-only
// Encoder selection, fallback and the BGRA -> NV12 -> H.264 pipeline (sections 3.1 and 3.2, ADR-007).
#include <windows.h>

#include <d3d11_4.h>  // ID3D11Multithread

#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <mutex>

#include "annexb.h"
#include "color_converter.h"
#include "ed/host/clock.h"
#include "ed/host/encoder.h"
#include "ed/log/log.h"
#include "gpu_assist.h"
#include "gpu_probe.h"
#include "h264_transform.h"
#include "test_hooks.h"
#include "win_util.h"

namespace ed::host {
namespace {

using codec::EncoderKind;
using codec::GpuVendor;

constexpr std::uint64_t kIdrIntervalUs = 10'000'000;
constexpr int kMinKbps = 100;
constexpr int kMaxKbps = 200'000;

std::string kindName(EncoderKind kind) { return std::string(codec::toId(kind)); }

GpuVendor vendorOf(EncoderKind kind) {
    switch (kind) {
        case EncoderKind::Nvenc: return GpuVendor::Nvidia;
        case EncoderKind::Qsv: return GpuVendor::Intel;
        case EncoderKind::Amf: return GpuVendor::Amd;
        default: return GpuVendor::Other;
    }
}

// Copies a texture to another device through system memory.
class SystemMemoryCopy {
public:
    ID3D11Texture2D* copy(ID3D11Device* from, ID3D11Device* to, ID3D11Texture2D* texture, std::string* err) {
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        D3D11_TEXTURE2D_DESC current{};
        if (staging_) staging_->GetDesc(&current);
        if (current.Width != desc.Width || current.Height != desc.Height) {
            D3D11_TEXTURE2D_DESC staging = desc;
            staging.Usage = D3D11_USAGE_STAGING;
            staging.BindFlags = 0;
            staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            staging.MiscFlags = 0;
            D3D11_TEXTURE2D_DESC target = desc;
            target.Usage = D3D11_USAGE_DEFAULT;
            // Render target as well, so that the video processor can read it without another copy.
            target.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            target.CPUAccessFlags = 0;
            target.MiscFlags = 0;
            HRESULT hr = from->CreateTexture2D(&staging, nullptr, staging_.ReleaseAndGetAddressOf());
            if (SUCCEEDED(hr)) hr = to->CreateTexture2D(&target, nullptr, target_.ReleaseAndGetAddressOf());
            if (FAILED(hr)) {
                staging_.Reset();
                failHr(err, "creating the cross-adapter textures", hr);
                return nullptr;
            }
        }
        ComPtr<ID3D11DeviceContext> read, write;
        from->GetImmediateContext(&read);
        to->GetImmediateContext(&write);
        read->CopyResource(staging_.Get(), texture);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT hr = read->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr)) {
            failHr(err, "reading the captured frame", hr);
            return nullptr;
        }
        write->UpdateSubresource(target_.Get(), 0, nullptr, mapped.pData, mapped.RowPitch, 0);
        read->Unmap(staging_.Get(), 0);
        return target_.Get();
    }

private:
    ComPtr<ID3D11Texture2D> staging_;
    ComPtr<ID3D11Texture2D> target_;
};

// One opened encoder: the device it runs on, the colour converter and the MFT.
struct Backend {
    EncoderKind kind = EncoderKind::Auto;
    bool hardware = false;
    ComPtr<ID3D11Device> device;
    bool crossDevice = false;
    SystemMemoryCopy transfer;
    ColorConverter converter;
    ComPtr<IMFDXGIDeviceManager> manager;
    std::unique_ptr<H264Transform> transform;
    ComPtr<ID3D11Texture2D> readback;  // NV12 staging for the software encoder
    // Low latency mode (section 3.5): only for hardware encoding on an Intel adapter.
    bool intel = false;
    LUID adapter{};  // of the hardware encoder
    std::unique_ptr<GpuAssist> assist;
    bool assistFailed = false;  // not tried again until the encoder is reopened or the mode turned on anew
};

class MfEncoder final : public IEncoder {
public:
    bool configure(ID3D11Device* source, const EncodeConfig& config, std::string* err) override {
        std::lock_guard lock(mutex_);
        backend_.reset();
        active_ = EncoderKind::Auto;
        assisting_ = false;
        if (!runtime_.ok()) return fail(err, "Media Foundation is not available (Windows N needs the media pack)");
        if (!source) return fail(err, "no source device");
        if (config.width < 64 || config.height < 64 || config.width % 2 || config.height % 2 || config.width > 4096 ||
            config.height > 4096)
            return fail(err, "unsupported picture size");
        if (config.fps < 1 || config.fps > 240) return fail(err, "unsupported frame rate");
        if (config.kbps < kMinKbps || config.kbps > kMaxKbps) return fail(err, "unsupported bit rate");

        source_ = source;
        config_ = config;
        bitrate_ = config.kbps;
        warnedCross_ = false;
        gpus_ = probeGpus();

        std::vector<GpuVendor> vendors;
        for (const ProbedGpu& gpu : gpus_)
            if (gpu.info.h264Encoder && selected(gpu)) vendors.push_back(gpu.info.vendor);
        order_ = codec::encoderAttemptOrder(config.encoder, vendors);
        if (config.encoder != EncoderKind::Auto && (order_.empty() || order_.front() != config.encoder))
            log::warn("encoder '{}' is not available: {}; using the automatic order", kindName(config.encoder),
                      unavailableReason(config.encoder));

        std::string errors;
        if (openFrom(0, errors)) return true;
        return fail(err, "no encoder could be opened: " + errors);
    }

    bool encode(const CapturedFrame& frame, const std::function<void(EncodedFrame&&)>& sink) override {
        std::lock_guard lock(mutex_);
        if (!frame.texture || order_.empty()) return false;
        while (backend_) {
            std::string error;
            if (encodeWith(*backend_, frame, sink, &error)) return true;
            const std::size_t next = index_ + 1;
            log::warn("encoder '{}' ({}) failed: {}", kindName(backend_->kind), backend_->transform->name(), error);
            std::string errors;
            // The last resort is opened again rather than given up for good.
            openFrom(std::min(next, order_.size() - 1), errors);
            if (next >= order_.size()) return false;
        }
        std::string errors;
        return openFrom(order_.size() - 1, errors) && encodeWith(*backend_, frame, sink, &errors);
    }

    void requestIdr() override { idrRequested_ = true; }

    bool setBitrate(int kbps) override {
        if (kbps < kMinKbps || kbps > kMaxKbps) return false;
        bitrate_ = kbps;
        return true;
    }

    EncoderKind active() const override { return active_; }

    bool crossAdapter() const override { return crossAdapter_; }

    void setLowLatencyMode(bool on) override {
        // Noted here: off and on again may both happen between two frames.
        if (lowLatency_.exchange(on) != on && on) assistRetry_ = true;
    }

    bool lowLatencyActive() const override { return assisting_; }

    void failNext() { failNext_ = true; }
    void failNextAssist() { failNextAssist_ = true; }
    void failNextAssistSubmit() { failNextAssistSubmit_ = true; }

private:
    bool selected(const ProbedGpu& gpu) const { return !config_.gpu || sameLuid(*config_.gpu, gpu.info.luid); }

    std::string unavailableReason(EncoderKind kind) const {
        std::string reason;
        for (const ProbedGpu& gpu : gpus_) {
            if (!selected(gpu) || (vendorOf(kind) != GpuVendor::Other && gpu.info.vendor != vendorOf(kind))) continue;
            if (!gpu.info.h264Encoder)
                reason += (reason.empty() ? "" : "; ") + narrow(gpu.info.name) + ": " + gpu.reason;
        }
        return reason.empty() ? "no matching GPU" : reason;
    }

    bool openFrom(std::size_t first, std::string& errors) {
        backend_.reset();
        active_ = EncoderKind::Auto;
        crossAdapter_ = false;
        assisting_ = false;
        for (std::size_t i = first; i < order_.size(); ++i) {
            std::string error;
            auto backend = open(order_[i], &error);
            if (!backend) {
                log::warn("encoder '{}' could not be opened: {}", kindName(order_[i]), error);
                errors += (errors.empty() ? "" : "; ") + kindName(order_[i]) + ": " + error;
                continue;
            }
            backend_ = std::move(backend);
            index_ = i;
            active_ = order_[i];
            crossAdapter_ = backend_->crossDevice;
            idrRequested_ = true;
            times_.clear();
            sets_ = {};
            lastIdrUs_ = 0;
            log::info("encoder '{}': {}, {}x{}@{} {} kbps", kindName(order_[i]), backend_->transform->name(),
                      config_.width, config_.height, config_.fps, bitrate_.load());
            return true;
        }
        return false;
    }

    std::unique_ptr<Backend> open(EncoderKind kind, std::string* err) {
        auto backend = std::make_unique<Backend>();
        backend->kind = kind;
        backend->hardware = kind != EncoderKind::Software;
        const LUID sourceAdapter = adapterLuidOf(source_.Get());
        const TransformConfig transform{config_.width, config_.height, config_.fps, bitrate_};

        // Candidate GPUs: the configured one or all with an encoder; the source adapter first for "any".
        std::vector<const ProbedGpu*> candidates;
        if (backend->hardware) {
            for (const ProbedGpu& gpu : gpus_) {
                if (!gpu.info.h264Encoder || !selected(gpu)) continue;
                if (kind != EncoderKind::SystemHardware && gpu.info.vendor != vendorOf(kind)) continue;
                candidates.push_back(&gpu);
            }
            if (kind == EncoderKind::SystemHardware)
                std::stable_partition(candidates.begin(), candidates.end(), [&](const ProbedGpu* gpu) {
                    return sameLuid(gpu->info.luid, sourceAdapter);
                });
            if (candidates.empty()) {
                fail(err, "no GPU with a matching hardware encoder");
                return nullptr;
            }
        }

        // The software encoder converts on the source device.
        const LUID adapter = backend->hardware ? candidates.front()->info.luid : sourceAdapter;
        ComPtr<ID3D11VideoDevice> video;
        if (sameLuid(adapter, sourceAdapter) && SUCCEEDED(source_.As(&video))) {
            backend->device = source_;
        } else {
            const ComPtr<IDXGIAdapter1> dxgi = findAdapter(adapter);
            if (!dxgi) {
                fail(err, "adapter not found");
                return nullptr;
            }
            backend->device = createDevice(dxgi.Get(), err);
            if (!backend->device) return nullptr;
            backend->crossDevice = true;
        }
        ComPtr<ID3D11Multithread> multithread;
        if (SUCCEEDED(backend->device.As(&multithread))) multithread->SetMultithreadProtected(TRUE);
        if (!backend->converter.init(backend->device.Get(), config_.width, config_.height, config_.fps, err))
            return nullptr;

        if (backend->hardware) {
            UINT token = 0;
            HRESULT hr = MFCreateDXGIDeviceManager(&token, &backend->manager);
            if (SUCCEEDED(hr)) hr = backend->manager->ResetDevice(backend->device.Get(), token);
            if (FAILED(hr)) {
                failHr(err, "DXGI device manager", hr);
                return nullptr;
            }
            const ProbedGpu& gpu = *candidates.front();
            backend->intel = gpu.info.vendor == GpuVendor::Intel;
            backend->adapter = gpu.info.luid;
            std::string errors;
            for (const auto& activate : hardwareH264Encoders(gpu.info.luid, gpu.vendorId)) {
                auto mft = std::make_unique<H264Transform>();
                std::string error;
                if (mft->openHardware(activate.Get(), backend->manager.Get(), transform, &error)) {
                    backend->transform = std::move(mft);
                    break;
                }
                errors += (errors.empty() ? "" : "; ") + mft->name() + ": " + error;
            }
            if (!backend->transform) {
                fail(err, errors.empty() ? "no hardware encoder MFT" : errors);
                return nullptr;
            }
        } else {
            backend->transform = std::make_unique<H264Transform>();
            if (!backend->transform->openSoftware(transform, err)) return nullptr;
        }
        if (backend->crossDevice && !warnedCross_) {
            warnedCross_ = true;
            log::warn("capture and encoder are on different adapters; frames are copied through system memory");
        }
        appliedKbps_ = transform.kbps;
        return backend;
    }

    HRESULT wrapSoftwareSample(Backend& backend, ID3D11Texture2D* nv12, ComPtr<IMFMediaBuffer>& buffer) {
        ComPtr<ID3D11DeviceContext> context;
        backend.device->GetImmediateContext(&context);
        if (!backend.readback) {
            D3D11_TEXTURE2D_DESC desc{};
            nv12->GetDesc(&desc);
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            const HRESULT hr = backend.device->CreateTexture2D(&desc, nullptr, &backend.readback);
            if (FAILED(hr)) return hr;
        }
        context->CopyResource(backend.readback.Get(), nv12);
        const std::size_t width = static_cast<std::size_t>(config_.width);
        const std::size_t height = static_cast<std::size_t>(config_.height);
        const DWORD size = static_cast<DWORD>(width * height * 3 / 2);
        HRESULT hr = MFCreateMemoryBuffer(size, &buffer);
        BYTE* out = nullptr;
        if (SUCCEEDED(hr)) hr = buffer->Lock(&out, nullptr, nullptr);
        if (FAILED(hr)) return hr;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        hr = context->Map(backend.readback.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (SUCCEEDED(hr)) {
            // Luma rows, then the interleaved chroma rows that follow them in the mapped texture.
            const BYTE* in = static_cast<const BYTE*>(mapped.pData);
            for (std::size_t y = 0; y < height * 3 / 2; ++y)
                std::memcpy(out + y * width, in + y * mapped.RowPitch, width);
            context->Unmap(backend.readback.Get(), 0);
        }
        buffer->Unlock();
        if (SUCCEEDED(hr)) hr = buffer->SetCurrentLength(size);
        return hr;
    }

    // Submits the low latency task ahead of the frame's GPU work. It never stands in the way of encoding.
    void assist(Backend& backend) {
        const bool wanted = lowLatency_;
        if (assistRetry_.exchange(false)) backend.assistFailed = false;
        if (!wanted) backend.assist.reset();
        if (!wanted || !backend.intel || backend.assistFailed) {
            assisting_ = false;
            return;
        }
        std::string error;
        if (!backend.assist) {
            if (failNextAssist_) {
                failNextAssist_ = false;
                error = "injected failure";
            } else {
                backend.assist = GpuAssist::create(backend.adapter, &error);
            }
        }
        if (backend.assist && (!backend.assist->submit() || std::exchange(failNextAssistSubmit_, false))) {
            backend.assist.reset();
            error = "the device was removed";
        }
        if (!backend.assist) {
            log::warn("low latency task stopped: {}", error);
            backend.assistFailed = true;
        }
        assisting_ = backend.assist != nullptr;
    }

    bool encodeWith(Backend& backend, const CapturedFrame& frame, const std::function<void(EncodedFrame&&)>& sink,
                    std::string* err) {
        if (failNext_) {
            failNext_ = false;
            return fail(err, "injected failure");
        }
        assist(backend);
        ID3D11Texture2D* input = frame.texture.Get();
        if (backend.crossDevice) {
            input = backend.transfer.copy(source_.Get(), backend.device.Get(), input, err);
            if (!input) return false;
        }
        ID3D11Texture2D* nv12 = backend.converter.convert(input, err);
        if (!nv12) return false;

        ComPtr<IMFMediaBuffer> buffer;
        HRESULT hr = S_OK;
        if (backend.hardware) {
            hr = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), nv12, 0, FALSE, &buffer);
            ComPtr<IMF2DBuffer> planar;
            DWORD length = 0;
            if (SUCCEEDED(hr)) hr = buffer.As(&planar);
            if (SUCCEEDED(hr)) hr = planar->GetContiguousLength(&length);
            if (SUCCEEDED(hr)) hr = buffer->SetCurrentLength(length);
        } else {
            hr = wrapSoftwareSample(backend, nv12, buffer);
        }
        // 100 ns units, strictly increasing; repeated pictures get their own time.
        const std::uint64_t now = qpcNowUs();
        const LONGLONG time = std::max<LONGLONG>(static_cast<LONGLONG>(now) * 10, lastSampleTime_ + 1);
        ComPtr<IMFSample> sample;
        if (SUCCEEDED(hr)) hr = MFCreateSample(&sample);
        if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.Get());
        if (SUCCEEDED(hr)) hr = sample->SetSampleTime(time);
        if (SUCCEEDED(hr)) hr = sample->SetSampleDuration(10'000'000 / config_.fps);
        if (FAILED(hr)) return failHr(err, "building the input sample", hr);
        lastSampleTime_ = time;

        const int kbps = bitrate_;
        if (kbps != appliedKbps_) {
            if (!backend.transform->setBitrate(kbps)) log::warn("the encoder refused {} kbps", kbps);
            appliedKbps_ = kbps;
        }
        if (idrRequested_.exchange(false) || (lastIdrUs_ != 0 && now - lastIdrUs_ >= kIdrIntervalUs)) {
            backend.transform->forceKeyframe();
            lastIdrUs_ = now;
        }

        times_.push_back({time, frame.captureUs});
        std::vector<H264Transform::Output> outputs;
        if (!backend.transform->process(sample.Get(), outputs, err)) return false;
        for (H264Transform::Output& output : outputs) {
            EncodedFrame encoded;
            encoded.encodedUs = qpcNowUs();
            encoded.captureUs = frame.captureUs;
            // Output order equals input order (no B frames).
            if (!times_.empty()) {
                encoded.captureUs = times_.front().captureUs;
                times_.pop_front();
            }
            encoded.annexB = std::move(output.data);
            encoded.keyframe = sets_.complete(encoded.annexB);
            if (encoded.keyframe && !hasParameterSets(encoded.annexB)) {
                sets_.remember(backend.transform->sequenceHeader());
                sets_.complete(encoded.annexB);
            }
            if (encoded.keyframe) lastIdrUs_ = now;
            sink(std::move(encoded));
        }
        return true;
    }

    static bool hasParameterSets(const std::vector<std::uint8_t>& data) {
        bool sps = false, pps = false;
        for (const NalUnit& unit : splitAnnexB(data)) {
            sps |= unit.type == 7;
            pps |= unit.type == 8;
        }
        return sps && pps;
    }

    struct Time {
        LONGLONG sample;
        std::uint64_t captureUs;
    };

    MfRuntime runtime_;  // first member: outlives the transforms
    mutable std::mutex mutex_;
    ComPtr<ID3D11Device> source_;
    EncodeConfig config_;
    std::vector<ProbedGpu> gpus_;
    std::vector<EncoderKind> order_;
    std::size_t index_ = 0;
    std::unique_ptr<Backend> backend_;
    ParameterSets sets_;
    std::deque<Time> times_;
    LONGLONG lastSampleTime_ = 0;
    std::uint64_t lastIdrUs_ = 0;
    int appliedKbps_ = 0;
    bool warnedCross_ = false;
    bool failNext_ = false;
    bool failNextAssist_ = false;
    bool failNextAssistSubmit_ = false;
    std::atomic<bool> lowLatency_{false};
    std::atomic<bool> assistRetry_{false};
    std::atomic<bool> assisting_{false};
    std::atomic<int> bitrate_{codec::kDefaultKbps};
    std::atomic<bool> idrRequested_{false};
    std::atomic<EncoderKind> active_{EncoderKind::Auto};
    std::atomic<bool> crossAdapter_{false};
};

}  // namespace

std::unique_ptr<IEncoder> createMfEncoder() { return std::make_unique<MfEncoder>(); }

void testing::failNextEncode(IEncoder& encoder) { static_cast<MfEncoder&>(encoder).failNext(); }

void testing::failNextAssist(IEncoder& encoder) { static_cast<MfEncoder&>(encoder).failNextAssist(); }

void testing::failNextAssistSubmit(IEncoder& encoder) { static_cast<MfEncoder&>(encoder).failNextAssistSubmit(); }

}  // namespace ed::host
