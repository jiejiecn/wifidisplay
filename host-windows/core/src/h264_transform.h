// SPDX-License-Identifier: GPL-3.0-only
// One H.264 encoder MFT: a hardware (asynchronous) one or the Microsoft software (synchronous) one.
#pragma once

#include <windows.h>

#include <strmif.h>  // ICodecAPI
#include <codecapi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ed/codec/codec_options.h"

namespace ed::host {

// COM (multithreaded apartment) and Media Foundation for the lifetime of the object; not tied to a thread.
class MfRuntime {
public:
    MfRuntime();
    ~MfRuntime();
    MfRuntime(const MfRuntime&) = delete;
    MfRuntime& operator=(const MfRuntime&) = delete;
    bool ok() const noexcept { return mfStarted_; }

private:
    CO_MTA_USAGE_COOKIE cookie_{};
    bool mfStarted_ = false;
};

// Hardware H.264 encoder MFTs registered for the adapter and made by the vendor, best first.
std::vector<Microsoft::WRL::ComPtr<IMFActivate>> hardwareH264Encoders(const LUID& adapter, UINT vendorId);

struct TransformConfig {
    int width = 0;
    int height = 0;
    int fps = codec::kDefaultFps;
    int kbps = codec::kDefaultKbps;
};

class H264Transform {
public:
    struct Output {
        std::vector<std::uint8_t> data;
        LONGLONG sampleTime = 0;  // of the input it encodes
    };

    H264Transform();
    ~H264Transform();
    H264Transform(const H264Transform&) = delete;
    H264Transform& operator=(const H264Transform&) = delete;

    // Hardware encoder: activates `activate` on the device of `manager`.
    bool openHardware(IMFActivate* activate, IMFDXGIDeviceManager* manager, const TransformConfig& config,
                      std::string* err);
    bool openSoftware(const TransformConfig& config, std::string* err);

    // Feeds one NV12 sample and waits for what the encoder returns for it.
    bool process(IMFSample* sample, std::vector<Output>& outputs, std::string* err);
    bool forceKeyframe();
    bool setBitrate(int kbps);  // may restart the stream (next output is an IDR)

    const std::string& name() const noexcept { return name_; }
    // SPS/PPS from the output type (Annex-B), may be empty.
    std::vector<std::uint8_t> sequenceHeader() const;

private:
    class EventQueue;

    bool setup(const TransformConfig& config, std::string* err);
    bool setOutputType(std::string* err);
    bool setInputType(std::string* err);
    void applyCodecSettings();
    bool setCodecValue(const GUID& key, VARTYPE type, ULONG value);
    bool pullOutput(std::vector<Output>& outputs, bool& needMoreInput, std::string* err);

    Microsoft::WRL::ComPtr<IMFActivate> activate_;
    Microsoft::WRL::ComPtr<IMFTransform> transform_;
    Microsoft::WRL::ComPtr<ICodecAPI> codecApi_;
    Microsoft::WRL::ComPtr<IMFMediaEventGenerator> generator_;
    Microsoft::WRL::ComPtr<EventQueue> events_;
    TransformConfig config_;
    std::string name_;
    DWORD inputId_ = 0;
    DWORD outputId_ = 0;
    bool async_ = false;
    bool restartsForBitrate_ = false;
    bool streaming_ = false;
    bool producedOutput_ = false;
    int lateOutputs_ = 0;
};

}  // namespace ed::host
