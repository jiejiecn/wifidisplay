// SPDX-License-Identifier: GPL-3.0-only
#include "h264_transform.h"

#include <mferror.h>
#include <objbase.h>
#include <wmcodecdsp.h>

#include <chrono>
#include <condition_variable>
#include <cwchar>
#include <format>
#include <mutex>

#include "win_util.h"

namespace ed::host {

using Microsoft::WRL::ComPtr;

MfRuntime::MfRuntime() {
    // Unlike CoInitializeEx this keeps the MTA alive without binding to the calling thread.
    if (FAILED(CoIncrementMTAUsage(&cookie_))) cookie_ = {};
    mfStarted_ = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
}

MfRuntime::~MfRuntime() {
    if (mfStarted_) MFShutdown();
    if (cookie_) CoDecrementMTAUsage(cookie_);
}

std::vector<ComPtr<IMFActivate>> hardwareH264Encoders(const LUID& adapter, UINT vendorId) {
    std::vector<ComPtr<IMFActivate>> found;
    ComPtr<IMFAttributes> filter;
    if (FAILED(MFCreateAttributes(&filter, 1)) ||
        FAILED(filter->SetBlob(MFT_ENUM_ADAPTER_LUID, reinterpret_cast<const UINT8*>(&adapter), sizeof(adapter))))
        return found;
    const MFT_REGISTER_TYPE_INFO input{MFMediaType_Video, MFVideoFormat_NV12};
    const MFT_REGISTER_TYPE_INFO output{MFMediaType_Video, MFVideoFormat_H264};
    IMFActivate** list = nullptr;
    UINT32 count = 0;
    if (FAILED(MFTEnum2(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, &input,
                        &output, filter.Get(), &list, &count)))
        return found;
    wchar_t wanted[16];
    swprintf_s(wanted, L"VEN_%04X", vendorId);
    for (UINT32 i = 0; i < count; ++i) {
        ComPtr<IMFActivate> activate;
        activate.Attach(list[i]);
        wchar_t vendor[32] = {};
        if (FAILED(activate->GetString(MFT_ENUM_HARDWARE_VENDOR_ID_Attribute, vendor, ARRAYSIZE(vendor), nullptr)))
            continue;
        if (_wcsicmp(vendor, wanted) == 0) found.push_back(std::move(activate));
    }
    CoTaskMemFree(list);
    return found;
}

// Collects the events of an asynchronous MFT and lets the encoding thread wait for them.
class H264Transform::EventQueue final : public IMFAsyncCallback {
public:
    STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IMFAsyncCallback)) {
            *object = static_cast<IMFAsyncCallback*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG left = InterlockedDecrement(&refs_);
        if (left == 0) delete this;
        return static_cast<ULONG>(left);
    }
    STDMETHODIMP GetParameters(DWORD*, DWORD*) override { return E_NOTIMPL; }

    STDMETHODIMP Invoke(IMFAsyncResult* result) override {
        ComPtr<IUnknown> state;
        ComPtr<IMFMediaEventGenerator> generator;
        if (FAILED(result->GetState(&state)) || FAILED(state.As(&generator))) return S_OK;
        ComPtr<IMFMediaEvent> event;
        HRESULT hr = generator->EndGetEvent(result, &event);
        MediaEventType type = MEUnknown;
        HRESULT status = S_OK;
        if (SUCCEEDED(hr)) {
            event->GetType(&type);
            event->GetStatus(&status);
            if (SUCCEEDED(status)) hr = generator->BeginGetEvent(this, generator.Get());
        }
        {
            std::lock_guard lock(mutex_);
            if (type == METransformNeedInput) ++needInput_;
            if (type == METransformHaveOutput) ++haveOutput_;
            if (FAILED(status)) error_ = status;
            if (FAILED(hr)) error_ = hr;
        }
        changed_.notify_all();
        return S_OK;
    }

    enum class Wait { Ready, Timeout, Error };

    // Forgets the requests of a flushed stream.
    void clear() {
        std::lock_guard lock(mutex_);
        needInput_ = haveOutput_ = 0;
    }

    // Waits for one event of the kind and consumes it.
    Wait take(MediaEventType kind, int timeoutMs, HRESULT* error) {
        std::unique_lock lock(mutex_);
        int& count = kind == METransformNeedInput ? needInput_ : haveOutput_;
        changed_.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                          [&] { return count > 0 || FAILED(error_); });
        if (count > 0) {
            --count;
            return Wait::Ready;
        }
        *error = error_;
        return FAILED(error_) ? Wait::Error : Wait::Timeout;
    }

private:
    ~EventQueue() = default;

    LONG refs_ = 1;
    std::mutex mutex_;
    std::condition_variable changed_;
    int needInput_ = 0;
    int haveOutput_ = 0;
    HRESULT error_ = S_OK;
};

H264Transform::H264Transform() = default;

H264Transform::~H264Transform() {
    if (transform_ && streaming_) {
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        transform_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        if (async_) transform_->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
    }
    codecApi_.Reset();
    generator_.Reset();
    if (transform_) MFShutdownObject(transform_.Get());  // releases the pending event request
    transform_.Reset();
    if (activate_) activate_->ShutdownObject();
}

bool H264Transform::openHardware(IMFActivate* activate, IMFDXGIDeviceManager* manager, const TransformConfig& config,
                                 std::string* err) {
    wchar_t friendly[256] = {};
    activate->GetString(MFT_FRIENDLY_NAME_Attribute, friendly, ARRAYSIZE(friendly), nullptr);
    name_ = narrow(friendly);

    // A previous user of the same IMFActivate may have shut its object down.
    activate->DetachObject();
    activate_ = activate;
    HRESULT hr = activate->ActivateObject(IID_PPV_ARGS(&transform_));
    if (FAILED(hr)) return failHr(err, "ActivateObject", hr);

    ComPtr<IMFAttributes> attributes;
    hr = transform_->GetAttributes(&attributes);
    if (FAILED(hr)) return failHr(err, "IMFTransform::GetAttributes", hr);
    if (!MFGetAttributeUINT32(attributes.Get(), MF_TRANSFORM_ASYNC, FALSE))
        return fail(err, "hardware MFT is not asynchronous");
    hr = attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
    if (FAILED(hr)) return failHr(err, "MF_TRANSFORM_ASYNC_UNLOCK", hr);
    async_ = true;
    // Quick Sync accepts a new mean bit rate while streaming but keeps encoding at the old one (measured on
    // UHD Graphics); it only takes effect on a restarted stream.
    wchar_t vendor[32] = {};
    restartsForBitrate_ =
        SUCCEEDED(activate->GetString(MFT_ENUM_HARDWARE_VENDOR_ID_Attribute, vendor, ARRAYSIZE(vendor), nullptr)) &&
        _wcsicmp(vendor, L"VEN_8086") == 0;
    attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
    if (!MFGetAttributeUINT32(attributes.Get(), MF_SA_D3D11_AWARE, FALSE))
        return fail(err, "hardware MFT does not accept D3D11 input");
    hr = transform_->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(manager));
    if (FAILED(hr)) return failHr(err, "MFT_MESSAGE_SET_D3D_MANAGER", hr);

    if (!setup(config, err)) return false;

    hr = transform_.As(&generator_);
    if (FAILED(hr)) return failHr(err, "IMFMediaEventGenerator", hr);
    events_.Attach(new EventQueue);
    hr = generator_->BeginGetEvent(events_.Get(), generator_.Get());
    if (FAILED(hr)) return failHr(err, "BeginGetEvent", hr);
    hr = transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    if (SUCCEEDED(hr)) hr = transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    if (FAILED(hr)) return failHr(err, "starting the stream", hr);
    streaming_ = true;
    return true;
}

bool H264Transform::openSoftware(const TransformConfig& config, std::string* err) {
    name_ = "Microsoft H.264 Encoder MFT";
    HRESULT hr = CoCreateInstance(CLSID_CMSH264EncoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&transform_));
    if (FAILED(hr)) return failHr(err, "CoCreateInstance(H.264 encoder)", hr);
    if (!setup(config, err)) return false;
    hr = transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    if (SUCCEEDED(hr)) hr = transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    if (FAILED(hr)) return failHr(err, "starting the stream", hr);
    streaming_ = true;
    return true;
}

bool H264Transform::setup(const TransformConfig& config, std::string* err) {
    config_ = config;
    // E_NOTIMPL means the stream ids are 0.
    if (FAILED(transform_->GetStreamIDs(1, &inputId_, 1, &outputId_))) inputId_ = outputId_ = 0;
    transform_.As(&codecApi_);
    applyCodecSettings();  // rate control mode has to be known before the output type
    if (!setOutputType(err) || !setInputType(err)) return false;
    applyCodecSettings();  // some encoders reset values when the types are set
    return true;
}

bool H264Transform::setCodecValue(const GUID& key, VARTYPE type, ULONG value) {
    if (!codecApi_) return false;
    VARIANT v;
    VariantInit(&v);
    v.vt = type;
    if (type == VT_BOOL)
        v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
    else
        v.ulVal = value;
    return SUCCEEDED(codecApi_->SetValue(&key, &v));
}

void H264Transform::applyCodecSettings() {
    setCodecValue(CODECAPI_AVEncCommonRateControlMode, VT_UI4, eAVEncCommonRateControlMode_CBR);
    setCodecValue(CODECAPI_AVEncCommonMeanBitRate, VT_UI4, static_cast<ULONG>(config_.kbps) * 1000u);
    setCodecValue(CODECAPI_AVLowLatencyMode, VT_BOOL, 1);
    setCodecValue(CODECAPI_AVEncMPVDefaultBPictureCount, VT_UI4, 0);
    setCodecValue(CODECAPI_AVEncMPVGOPSize, VT_UI4, static_cast<ULONG>(config_.fps) * 10u);
    // Software encoder only: favour speed (0..100).
    if (!async_) setCodecValue(CODECAPI_AVEncCommonQualityVsSpeed, VT_UI4, 33);
}

namespace {

HRESULT setColourAttributes(IMFMediaType* type) {
    // BT.709, limited range: what the video processor produces.
    HRESULT hr = type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    return hr;
}

HRESULT fillVideoType(IMFMediaType* type, const GUID& subtype, const TransformConfig& config) {
    HRESULT hr = type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr)) hr = type->SetGUID(MF_MT_SUBTYPE, subtype);
    if (SUCCEEDED(hr)) hr = MFSetAttributeSize(type, MF_MT_FRAME_SIZE, config.width, config.height);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(type, MF_MT_FRAME_RATE, config.fps, 1);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (SUCCEEDED(hr)) hr = setColourAttributes(type);
    return hr;
}

}  // namespace

bool H264Transform::setOutputType(std::string* err) {
    ComPtr<IMFMediaType> type;
    HRESULT hr = MFCreateMediaType(&type);
    if (SUCCEEDED(hr)) hr = fillVideoType(type.Get(), MFVideoFormat_H264, config_);
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(config_.kbps) * 1000u);
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
    if (SUCCEEDED(hr)) hr = transform_->SetOutputType(outputId_, type.Get(), 0);
    return SUCCEEDED(hr) || failHr(err, "SetOutputType(H.264)", hr);
}

bool H264Transform::setInputType(std::string* err) {
    // Prefer a type the encoder offers, completed with our attributes.
    for (DWORD i = 0;; ++i) {
        ComPtr<IMFMediaType> type;
        if (FAILED(transform_->GetInputAvailableType(inputId_, i, &type))) break;
        GUID subtype{};
        if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) || subtype != MFVideoFormat_NV12) continue;
        if (SUCCEEDED(fillVideoType(type.Get(), MFVideoFormat_NV12, config_)) &&
            SUCCEEDED(transform_->SetInputType(inputId_, type.Get(), 0)))
            return true;
        break;
    }
    ComPtr<IMFMediaType> type;
    HRESULT hr = MFCreateMediaType(&type);
    if (SUCCEEDED(hr)) hr = fillVideoType(type.Get(), MFVideoFormat_NV12, config_);
    if (SUCCEEDED(hr)) hr = transform_->SetInputType(inputId_, type.Get(), 0);
    return SUCCEEDED(hr) || failHr(err, "SetInputType(NV12)", hr);
}

std::vector<std::uint8_t> H264Transform::sequenceHeader() const {
    std::vector<std::uint8_t> header;
    ComPtr<IMFMediaType> type;
    UINT32 size = 0;
    if (transform_ && SUCCEEDED(transform_->GetOutputCurrentType(outputId_, &type)) &&
        SUCCEEDED(type->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &size)) && size > 0) {
        header.resize(size);
        if (FAILED(type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, header.data(), size, nullptr))) header.clear();
    }
    return header;
}

bool H264Transform::forceKeyframe() { return setCodecValue(CODECAPI_AVEncVideoForceKeyFrame, VT_UI4, 1); }

bool H264Transform::setBitrate(int kbps) {
    config_.kbps = kbps;
    if (!restartsForBitrate_)
        return setCodecValue(CODECAPI_AVEncCommonMeanBitRate, VT_UI4, static_cast<ULONG>(kbps) * 1000u);
    // Flush and renegotiate; the MFT stays activated, the stream starts over with an IDR.
    if (FAILED(transform_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0))) return false;
    events_->clear();
    std::string error;
    applyCodecSettings();
    if (!setOutputType(&error) || !setInputType(&error)) return false;
    applyCodecSettings();
    return SUCCEEDED(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
}

bool H264Transform::pullOutput(std::vector<Output>& outputs, bool& needMoreInput, std::string* err) {
    needMoreInput = false;
    MFT_OUTPUT_STREAM_INFO info{};
    HRESULT hr = transform_->GetOutputStreamInfo(outputId_, &info);
    if (FAILED(hr)) return failHr(err, "GetOutputStreamInfo", hr);

    MFT_OUTPUT_DATA_BUFFER out{};
    out.dwStreamID = outputId_;
    ComPtr<IMFSample> own;
    if (!(info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))) {
        ComPtr<IMFMediaBuffer> buffer;
        const DWORD size = info.cbSize ? info.cbSize : static_cast<DWORD>(config_.width * config_.height * 2);
        hr = MFCreateSample(&own);
        if (SUCCEEDED(hr)) hr = MFCreateMemoryBuffer(size, &buffer);
        if (SUCCEEDED(hr)) hr = own->AddBuffer(buffer.Get());
        if (FAILED(hr)) return failHr(err, "output sample", hr);
        out.pSample = own.Get();
    }
    DWORD status = 0;
    hr = transform_->ProcessOutput(0, 1, &out, &status);
    ComPtr<IMFCollection> events;
    events.Attach(out.pEvents);
    ComPtr<IMFSample> sample;
    if (own)
        sample = own;
    else
        sample.Attach(out.pSample);

    if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
        needMoreInput = true;
        return true;
    }
    if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
        ComPtr<IMFMediaType> type;
        hr = transform_->GetOutputAvailableType(outputId_, 0, &type);
        if (SUCCEEDED(hr)) hr = transform_->SetOutputType(outputId_, type.Get(), 0);
        return SUCCEEDED(hr) || failHr(err, "renegotiating the output type", hr);
    }
    if (FAILED(hr)) return failHr(err, "ProcessOutput", hr);
    if (!sample) return fail(err, "ProcessOutput returned no sample");

    ComPtr<IMFMediaBuffer> buffer;
    hr = sample->ConvertToContiguousBuffer(&buffer);
    BYTE* data = nullptr;
    DWORD length = 0;
    if (SUCCEEDED(hr)) hr = buffer->Lock(&data, nullptr, &length);
    if (FAILED(hr)) return failHr(err, "reading the output sample", hr);
    Output output;
    output.data.assign(data, data + length);
    buffer->Unlock();
    sample->GetSampleTime(&output.sampleTime);
    outputs.push_back(std::move(output));
    producedOutput_ = true;
    return true;
}

bool H264Transform::process(IMFSample* sample, std::vector<Output>& outputs, std::string* err) {
    if (!async_) {
        const HRESULT hr = transform_->ProcessInput(inputId_, sample, 0);
        if (FAILED(hr)) return failHr(err, "ProcessInput", hr);
        for (bool needMore = false; !needMore;)
            if (!pullOutput(outputs, needMore, err)) return false;
        return true;
    }

    constexpr int kInputTimeoutMs = 1000;
    HRESULT eventError = S_OK;
    bool needMore = false;
    // An output that arrived late has to be fetched, or the encoder stops asking for input.
    while (events_->take(METransformHaveOutput, 0, &eventError) == EventQueue::Wait::Ready)
        if (!pullOutput(outputs, needMore, err)) return false;
    switch (events_->take(METransformNeedInput, kInputTimeoutMs, &eventError)) {
        case EventQueue::Wait::Ready:
            break;
        case EventQueue::Wait::Timeout:
            return fail(err, "encoder stopped asking for input");
        case EventQueue::Wait::Error:
            return failHr(err, "encoder event", eventError);
    }
    const std::size_t before = outputs.size();
    const HRESULT hr = transform_->ProcessInput(inputId_, sample, 0);
    if (FAILED(hr)) return failHr(err, "ProcessInput", hr);

    // One in, one out. A hardware encoder that needs long for its first frame gets more time; one that keeps
    // failing to answer is replaced. The first answer is often a format change without data.
    const int timeout = producedOutput_ ? 250 : 1000;
    while (outputs.size() == before) {
        const auto result = events_->take(METransformHaveOutput, timeout, &eventError);
        if (result == EventQueue::Wait::Error) return failHr(err, "encoder event", eventError);
        if (result == EventQueue::Wait::Timeout) {
            if (++lateOutputs_ >= 3) return fail(err, "encoder returns no output");
            return true;
        }
        if (!pullOutput(outputs, needMore, err)) return false;
    }
    lateOutputs_ = 0;
    return true;
}

}  // namespace ed::host
