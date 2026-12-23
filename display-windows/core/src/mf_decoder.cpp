// SPDX-License-Identifier: GPL-3.0-only
// Microsoft H.264 Decoder MFT wrapper.
//
// The Windows 8 declarations (IMFDXGIBuffer, IMFDXGIDeviceManager, MF_LOW_LATENCY) are needed here, so
// this file alone raises the header version. Every newer entry point is resolved at run time, so the
// library still loads on Windows 7 (check with dumpbin /imports).
#undef WINVER
#undef _WIN32_WINNT
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00

#include <windows.h>

#include <codecapi.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <strmif.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>

#include <algorithm>
#include <deque>
#include <utility>

#include "d3d_util.h"
#include "ed/display/decoder.h"
#include "ed/log/log.h"

using Microsoft::WRL::ComPtr;

namespace ed::display {
namespace {

using detail::hrText;

// mfplat.dll is absent on Windows N without the Media Feature Pack: load it on demand.
struct MfApi {
  decltype(&::MFStartup) startup = nullptr;
  decltype(&::MFShutdown) shutdown = nullptr;
  decltype(&::MFCreateMediaType) createMediaType = nullptr;
  decltype(&::MFCreateSample) createSample = nullptr;
  decltype(&::MFCreateMemoryBuffer) createMemoryBuffer = nullptr;
  decltype(&::MFCreateAlignedMemoryBuffer) createAlignedMemoryBuffer = nullptr;
  decltype(&::MFCreateDXGIDeviceManager) createDxgiDeviceManager = nullptr;  // Windows 8+
  bool ok = false;

  static const MfApi& get() {
    static const MfApi api = load();
    return api;
  }

 private:
  template <class F> static void resolve(HMODULE m, const char* name, F& out) {
    out = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(m, name)));
  }
  static MfApi load() {
    MfApi a;
    // Kept loaded for the life of the process.
    HMODULE m = LoadLibraryExW(L"mfplat.dll", nullptr, 0);
    if (!m) return a;
    resolve(m, "MFStartup", a.startup);
    resolve(m, "MFShutdown", a.shutdown);
    resolve(m, "MFCreateMediaType", a.createMediaType);
    resolve(m, "MFCreateSample", a.createSample);
    resolve(m, "MFCreateMemoryBuffer", a.createMemoryBuffer);
    resolve(m, "MFCreateAlignedMemoryBuffer", a.createAlignedMemoryBuffer);
    resolve(m, "MFCreateDXGIDeviceManager", a.createDxgiDeviceManager);
    a.ok = a.startup && a.shutdown && a.createMediaType && a.createSample && a.createMemoryBuffer &&
           a.createAlignedMemoryBuffer;
    return a;
  }
};

// COM stays initialised for the lifetime of each thread that uses a decoder.
void ensureCom() {
  struct Guard {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Guard() {
      if (SUCCEEDED(hr)) CoUninitialize();
    }
  };
  static thread_local Guard guard;
}

bool hasStartCode(std::span<const std::uint8_t> d) {
  return d.size() > 4 && d[0] == 0 && d[1] == 0 && (d[2] == 1 || (d[2] == 0 && d[3] == 1));
}

// Keeps a software output buffer locked while frames referencing it are alive.
struct LockedBuffer {
  ComPtr<IMFSample> sample;
  ComPtr<IMFMediaBuffer> buffer;
  ~LockedBuffer() {
    if (buffer) buffer->Unlock();
  }
};

class MfDecoder final : public IDecoder {
 public:
  ~MfDecoder() override {
    release();
    if (mfStarted_) MfApi::get().shutdown();
  }

  bool configure(const DecodeConfig& config, std::string* err) override {
    ensureCom();
    release();
    config_ = config;
    order_ = codec::decoderAttemptOrder(config.decoder, !enumerateAdapters().empty());
    return openFrom(0, err);
  }

  codec::DecoderKind active() const override { return active_; }

  bool decode(std::span<const std::uint8_t> au, bool keyframe, std::int64_t tag,
              const DecodedSink& sink) override {
    if (!mft_) {
      // An earlier fallback found nothing usable: try again at each keyframe.
      if (!keyframe || order_.empty() || !openFrom(0, nullptr)) return false;
    }
    if (!hasStartCode(au)) return fail(E_INVALIDARG, "not an Annex-B access unit");
    if (awaitingKey_ && !keyframe) return false;

    const LONGLONG time = ++sequence_ * 333333;
    ComPtr<IMFSample> input;
    HRESULT hr = makeInput(au, time, keyframe, input);
    if (FAILED(hr)) return fail(hr, "input sample");
    tags_.push_back({time, tag});
    if (tags_.size() > 64) tags_.pop_front();

    int outputs = 0;
    hr = mft_->ProcessInput(0, input.Get(), 0);
    if (hr == MF_E_NOTACCEPTING) {
      hr = drain(sink, outputs);
      if (SUCCEEDED(hr)) hr = mft_->ProcessInput(0, input.Get(), 0);
    }
    if (FAILED(hr)) return fail(hr, "ProcessInput");
    hr = drain(sink, outputs);
    if (FAILED(hr)) return fail(hr, "ProcessOutput");
    if (device_ && FAILED(device_->GetDeviceRemovedReason()))
      return fail(device_->GetDeviceRemovedReason(), "device removed");

    if (outputs == 0) {
      // In low latency mode every picture comes straight out; silence means the data was rejected.
      // Without it (Windows 7) the decoder legitimately holds several pictures.
      if (++starved_ > (lowLatency_ ? 2 : 30)) return fail(E_FAIL, "no output");
    } else {
      starved_ = 0;
      // A healthy run clears the record; isolated damaged pictures never add up to a fallback.
      if (++goodRun_ >= 8) {
        failures_ = 0;
        deviceRetried_ = false;
      }
    }
    awaitingKey_ = false;
    return true;
  }

 private:
  struct Tag {
    LONGLONG time;
    std::int64_t tag;
  };

  void release() {
    if (mft_) mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    mft_.Reset();
    manager_.Reset();
    context_.Reset();
    device_.Reset();
    spare_.Reset();
    tags_.clear();
    active_ = codec::DecoderKind::Auto;
    awaitingKey_ = true;
    starved_ = 0;
  }

  bool openFrom(std::size_t first, std::string* err) {
    std::string reasons;
    for (std::size_t i = first; i < order_.size(); ++i) {
      const auto kind = order_[i];
      std::string why;
      if (open(kind, why)) {
        index_ = i;
        active_ = kind;
        log::info("decoder: using {} decoding{}", codec::toId(kind),
                  lowLatency_ ? "" : " (low latency mode unavailable)");
        return true;
      }
      log::warn("decoder: {} decoding unavailable: {}", codec::toId(kind), why);
      reasons += std::string(reasons.empty() ? "" : "; ") + std::string(codec::toId(kind)) + ": " + why;
      release();
    }
    if (err) *err = reasons.empty() ? "no decoder to try" : reasons;
    return false;
  }

  bool open(codec::DecoderKind kind, std::string& why) {
    const MfApi& mf = MfApi::get();
    if (!mf.ok) {
      why = "Media Foundation is not installed (Media Feature Pack required)";
      return false;
    }
    HRESULT hr = S_OK;
    if (!mfStarted_) {
      hr = mf.startup(MF_VERSION, MFSTARTUP_LITE);
      if (FAILED(hr)) return why = hrText("MFStartup", hr), false;
      mfStarted_ = true;
    }
    hr = CoCreateInstance(__uuidof(CMSH264DecoderMFT), nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(&mft_));
    if (FAILED(hr)) return why = hrText("create Microsoft H.264 Decoder MFT", hr), false;

    ComPtr<IMFAttributes> attributes;
    lowLatency_ = false;
    if (SUCCEEDED(mft_->GetAttributes(&attributes))) {
      // Unknown before Windows 8, where the attribute is stored but ignored.
      lowLatency_ = SUCCEEDED(attributes->SetUINT32(MF_LOW_LATENCY, TRUE)) && mf.createDxgiDeviceManager;
    }
    ComPtr<ICodecAPI> codecApi;
    if (SUCCEEDED(mft_.As(&codecApi))) {
      VARIANT v{};
      v.vt = VT_UI4;
      v.ulVal = 1;
      const HRESULT set = codecApi->SetValue(&CODECAPI_AVLowLatencyMode, &v);
      if (FAILED(set)) log::debug("decoder: {}", hrText("set AVLowLatencyMode", set));
    }

    if (kind == codec::DecoderKind::Hardware && !openDevice(attributes.Get(), why)) return false;

    ComPtr<IMFMediaType> type;
    hr = mf.createMediaType(&type);
    if (SUCCEEDED(hr)) hr = type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr)) hr = type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    if (SUCCEEDED(hr) && config_.width > 0 && config_.height > 0)
      hr = MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(config_.width),
                              static_cast<UINT32>(config_.height));
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_MixedInterlaceOrProgressive);
    if (SUCCEEDED(hr)) hr = mft_->SetInputType(0, type.Get(), 0);
    if (FAILED(hr)) return why = hrText("set input type", hr), false;

    hr = setOutputType();
    if (FAILED(hr)) return why = hrText("set NV12 output type", hr), false;
    hr = mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    if (SUCCEEDED(hr)) hr = mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    if (FAILED(hr)) return why = hrText("start streaming", hr), false;
    return true;
  }

  bool openDevice(IMFAttributes* attributes, std::string& why) {
    const MfApi& mf = MfApi::get();
    if (!mf.createDxgiDeviceManager)
      return why = "D3D11 decoding needs Windows 8 or later", false;
    UINT32 aware = 0;
    if (!attributes || FAILED(attributes->GetUINT32(MF_SA_D3D11_AWARE, &aware)) || !aware)
      return why = "the decoder MFT is not D3D11 aware", false;

    ComPtr<IDXGIAdapter1> adapter;
    if (config_.gpu) {
      adapter = detail::findAdapter(*config_.gpu);
      if (!adapter) log::warn("decoder: selected GPU not found, using the default adapter");
    }
    HRESULT hr = detail::createDevice(
        adapter.Get(), D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, device_,
        context_);
    if (FAILED(hr)) return why = hrText("D3D11CreateDevice", hr), false;

    ComPtr<ID3D11VideoDevice> video;
    hr = device_.As(&video);
    if (FAILED(hr)) return why = hrText("ID3D11VideoDevice", hr), false;
    BOOL nv12 = FALSE;
    hr = video->CheckVideoDecoderFormat(&D3D11_DECODER_PROFILE_H264_VLD_NOFGT, DXGI_FORMAT_NV12, &nv12);
    if (FAILED(hr) || !nv12) {
      why = std::format("the GPU has no H.264 DXVA decoder (0x{:08X}, {} decoder profiles)",
                        static_cast<std::uint32_t>(hr), video->GetVideoDecoderProfileCount());
      return false;
    }

    UINT token = 0;
    hr = mf.createDxgiDeviceManager(&token, &manager_);
    if (SUCCEEDED(hr)) hr = manager_->ResetDevice(device_.Get(), token);
    if (SUCCEEDED(hr))
      hr = mft_->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(manager_.Get()));
    if (FAILED(hr)) return why = hrText("set D3D manager", hr), false;
    return true;
  }

  // Selects NV12 among the offered output types and records the picture geometry.
  HRESULT setOutputType() {
    for (DWORD i = 0;; ++i) {
      ComPtr<IMFMediaType> type;
      HRESULT hr = mft_->GetOutputAvailableType(0, i, &type);
      if (FAILED(hr)) return hr;
      GUID subtype{};
      if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) || subtype != MFVideoFormat_NV12) continue;
      hr = mft_->SetOutputType(0, type.Get(), 0);
      if (FAILED(hr)) return hr;

      UINT32 w = 0, h = 0;
      hr = MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h);
      if (FAILED(hr)) return hr;
      codedWidth_ = static_cast<int>(w);
      codedHeight_ = static_cast<int>(h);
      visible_ = {0, 0, codedWidth_, codedHeight_};
      MFVideoArea area{};
      if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area),
                                  sizeof(area), nullptr)) &&
          area.Area.cx > 0 && area.Area.cy > 0) {
        visible_.left = std::clamp<LONG>(area.OffsetX.value, 0, codedWidth_);
        visible_.top = std::clamp<LONG>(area.OffsetY.value, 0, codedHeight_);
        visible_.right = std::min<LONG>(visible_.left + area.Area.cx, codedWidth_);
        visible_.bottom = std::min<LONG>(visible_.top + area.Area.cy, codedHeight_);
      }
      UINT32 stride = 0;
      stride_ = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) ? static_cast<int>(stride)
                                                                          : codedWidth_;
      spare_.Reset();
      return S_OK;
    }
  }

  HRESULT makeInput(std::span<const std::uint8_t> au, LONGLONG time, bool keyframe,
                    ComPtr<IMFSample>& sample) {
    const MfApi& mf = MfApi::get();
    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = mf.createMemoryBuffer(static_cast<DWORD>(au.size()), &buffer);
    if (FAILED(hr)) return hr;
    BYTE* data = nullptr;
    hr = buffer->Lock(&data, nullptr, nullptr);
    if (FAILED(hr)) return hr;
    memcpy(data, au.data(), au.size());
    buffer->Unlock();
    hr = buffer->SetCurrentLength(static_cast<DWORD>(au.size()));
    if (SUCCEEDED(hr)) hr = mf.createSample(&sample);
    if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.Get());
    if (SUCCEEDED(hr)) hr = sample->SetSampleTime(time);
    if (SUCCEEDED(hr) && keyframe) hr = sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
    return hr;
  }

  HRESULT makeOutput(const MFT_OUTPUT_STREAM_INFO& info, ComPtr<IMFSample>& sample) {
    const MfApi& mf = MfApi::get();
    // Reuse the previous buffer unless a caller still holds a frame that points into it.
    if (spare_) {
      spare_->AddRef();
      const ULONG refs = spare_->Release();
      if (refs == 1) {
        ComPtr<IMFMediaBuffer> old;
        HRESULT reset = spare_->GetBufferByIndex(0, &old);
        if (SUCCEEDED(reset)) reset = old->SetCurrentLength(0);
        if (FAILED(reset)) return reset;
        sample = spare_;
        return S_OK;
      }
    }
    ComPtr<IMFMediaBuffer> buffer;
    const DWORD align = info.cbAlignment > 1 ? info.cbAlignment - 1 : 0;
    HRESULT hr = mf.createAlignedMemoryBuffer(info.cbSize, align, &buffer);
    if (SUCCEEDED(hr)) hr = mf.createSample(&sample);
    if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.Get());
    if (SUCCEEDED(hr)) spare_ = sample;
    return hr;
  }

  HRESULT drain(const DecodedSink& sink, int& outputs) {
    // Bounded so that a confused decoder can never spin the caller.
    for (int i = 0; i < 64; ++i) {
      MFT_OUTPUT_STREAM_INFO info{};
      HRESULT hr = mft_->GetOutputStreamInfo(0, &info);
      if (FAILED(hr)) return hr;
      const bool provides = (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES |
                                             MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
      ComPtr<IMFSample> sample;
      if (!provides) {
        hr = makeOutput(info, sample);
        if (FAILED(hr)) return hr;
      }
      MFT_OUTPUT_DATA_BUFFER out{};
      out.pSample = sample.Get();
      DWORD status = 0;
      hr = mft_->ProcessOutput(0, 1, &out, &status);
      if (out.pEvents) out.pEvents->Release();
      ComPtr<IMFSample> produced;
      if (provides)
        produced.Attach(out.pSample);
      else
        produced = sample;
      if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return S_OK;
      if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
        hr = setOutputType();
        if (FAILED(hr)) return hr;
        log::info("decoder: picture {}x{} (coded {}x{})", visible_.right - visible_.left,
                  visible_.bottom - visible_.top, codedWidth_, codedHeight_);
        continue;
      }
      if (FAILED(hr)) return hr;
      if (!produced) return E_UNEXPECTED;
      hr = emit(produced.Get(), sink);
      if (FAILED(hr)) return hr;
      ++outputs;
    }
    return E_FAIL;
  }

  HRESULT emit(IMFSample* sample, const DecodedSink& sink) {
    DecodedFrame frame;
    frame.width = visible_.right - visible_.left;
    frame.height = visible_.bottom - visible_.top;
    LONGLONG time = 0;
    bool known = false;
    if (SUCCEEDED(sample->GetSampleTime(&time))) {
      const auto it = std::find_if(tags_.begin(), tags_.end(), [&](const Tag& t) { return t.time == time; });
      if (it != tags_.end()) {
        frame.tag = it->tag;
        tags_.erase(it);
        known = true;
      }
    }
    // A picture no access unit of ours accounts for (made up from damaged data) is not shown.
    if (!known) return S_OK;
    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = sample->GetBufferByIndex(0, &buffer);
    if (FAILED(hr)) return hr;

    ComPtr<IMFDXGIBuffer> dxgi;
    if (SUCCEEDED(buffer.As(&dxgi))) {
      hr = dxgi->GetResource(IID_PPV_ARGS(&frame.texture));
      if (SUCCEEDED(hr)) hr = dxgi->GetSubresourceIndex(&frame.arraySlice);
      if (FAILED(hr)) return hr;
      frame.cropX = visible_.left;
      frame.cropY = visible_.top;
      // Holding the sample keeps its surface out of the decoder's pool.
      sample->AddRef();
      frame.hold = std::shared_ptr<IMFSample>(sample, [](IMFSample* s) { s->Release(); });
    } else {
      if (active_ == codec::DecoderKind::Hardware) {
        log::warn("decoder: the MFT fell back to software decoding for this stream");
        active_ = codec::DecoderKind::Software;
      }
      auto locked = std::make_shared<LockedBuffer>();
      BYTE* data = nullptr;
      DWORD length = 0;
      hr = buffer->Lock(&data, nullptr, &length);
      if (FAILED(hr)) return hr;
      locked->sample = sample;
      locked->buffer = buffer;
      const auto needed = static_cast<std::size_t>(stride_) * codedHeight_ * 3 / 2;
      if (stride_ < codedWidth_ || length < needed) return E_UNEXPECTED;
      frame.stride = stride_;
      frame.y = data + static_cast<std::size_t>(stride_) * visible_.top + visible_.left;
      frame.uv = data + static_cast<std::size_t>(stride_) * codedHeight_ +
                 static_cast<std::size_t>(stride_) * (visible_.top / 2) + (visible_.left & ~1);
      frame.hold = std::move(locked);
    }
    if (sink) sink(frame);
    return S_OK;
  }

  // Drops the current picture chain; replaces the decoder when it is the decoder that is broken.
  bool fail(HRESULT hr, const char* what) {
    log::warn("decoder: {}", hrText(what, hr));
    tags_.clear();
    starved_ = 0;
    awaitingKey_ = true;
    if (!mft_) return false;

    const bool lost = detail::isDeviceLost(hr) || (device_ && FAILED(device_->GetDeviceRemovedReason()));
    // One broken picture is the network's fault; failing again and again is the decoder's.
    goodRun_ = 0;
    ++failures_;
    if (!lost && failures_ < 3) {
      const HRESULT flushed = mft_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
      if (SUCCEEDED(flushed)) return false;
    }
    // A lost device gets one fresh attempt of the same kind before moving down the list.
    std::size_t next = index_;
    if (!lost || deviceRetried_) next = index_ + 1 < order_.size() ? index_ + 1 : index_;
    deviceRetried_ = lost;
    failures_ = 0;
    log::warn("decoder: restarting after failure");
    release();
    if (!openFrom(next, nullptr)) log::error("decoder: no decoder available");
    return false;
  }

  DecodeConfig config_;
  std::vector<codec::DecoderKind> order_;
  std::size_t index_ = 0;
  codec::DecoderKind active_ = codec::DecoderKind::Auto;
  bool mfStarted_ = false;

  ComPtr<IMFTransform> mft_;
  ComPtr<IMFDXGIDeviceManager> manager_;
  ComPtr<ID3D11Device> device_;
  ComPtr<ID3D11DeviceContext> context_;
  ComPtr<IMFSample> spare_;
  std::deque<Tag> tags_;
  LONGLONG sequence_ = 0;
  RECT visible_{};
  int codedWidth_ = 0;
  int codedHeight_ = 0;
  int stride_ = 0;
  bool lowLatency_ = false;
  bool awaitingKey_ = true;
  bool deviceRetried_ = false;
  int starved_ = 0;
  int failures_ = 0;
  int goodRun_ = 0;
};

}  // namespace

std::unique_ptr<IDecoder> createDecoder() { return std::make_unique<MfDecoder>(); }

}  // namespace ed::display
