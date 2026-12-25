// SPDX-License-Identifier: GPL-3.0-only
#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "annexb.h"
#include "color_converter.h"
#include "desktop_compositor.h"
#include "ed/host/encoder.h"
#include "ed/host/gpu.h"
#include "gpu_assist.h"
#include "probe.h"
#include "test_hooks.h"
#include "win_util.h"

namespace ed::probe {
namespace {

using Microsoft::WRL::ComPtr;

int failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++failures;
}

ComPtr<ID3D11Texture2D> makeTexture(ID3D11Device* device, int w, int h, const std::vector<std::uint32_t>& pixels,
                                    UINT bindFlags = D3D11_BIND_SHADER_RESOURCE) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(w);
    desc.Height = static_cast<UINT>(h);
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = bindFlags;
    const D3D11_SUBRESOURCE_DATA data{pixels.data(), static_cast<UINT>(w) * 4, 0};
    ComPtr<ID3D11Texture2D> texture;
    device->CreateTexture2D(&desc, &data, &texture);
    return texture;
}

// Bytes of the texture, rows packed to `rowBytes`.
std::vector<std::uint8_t> readBack(ID3D11Device* device, ID3D11Texture2D* texture, size_t rowBytes, size_t rows) {
    std::vector<std::uint8_t> out(rowBytes * rows);
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> staging;
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return {};
    context->CopyResource(staging.Get(), texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return {};
    for (size_t y = 0; y < rows; ++y)
        std::memcpy(out.data() + y * rowBytes, static_cast<const std::uint8_t*>(mapped.pData) + y * mapped.RowPitch,
                    rowBytes);
    context->Unmap(staging.Get(), 0);
    return out;
}

std::vector<std::uint32_t> pixelsOf(ID3D11Device* device, ID3D11Texture2D* texture) {
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    const auto bytes = readBack(device, texture, size_t{desc.Width} * 4, desc.Height);
    std::vector<std::uint32_t> pixels(bytes.size() / 4);
    if (!pixels.empty()) std::memcpy(pixels.data(), bytes.data(), bytes.size());
    return pixels;
}

void testPointer(ID3D11Device* device) {
    constexpr std::uint32_t kScreen = 0xFF204060;
    host::DesktopCompositor compositor;
    std::string error;
    check(compositor.init(device, &error), "compositor initialises");
    const auto desktop = makeTexture(device, 16, 8, std::vector<std::uint32_t>(16 * 8, kScreen));
    compositor.updateDesktop(desktop.Get(), DXGI_MODE_ROTATION_IDENTITY, &error);
    const auto at = [&](int x, int y) {
        return pixelsOf(device, compositor.output())[static_cast<size_t>(y * 16 + x)] | 0xFF000000u;
    };

    // Monochrome 8x1: black, white, transparent, inverted (pixels 0..3).
    const std::uint8_t mono[] = {0x3F, 0x50};  // AND 00111111, XOR 01010000
    auto image = host::decodePointerShape(DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME, 8, 2, 1, mono);
    check(image.height == 1 && image.hasXor, "monochrome shape decodes to half height");
    compositor.setPointerShape(image, &error);
    compositor.compose(true, 2, 3, &error);
    check(at(2, 3) == 0xFF000000u, "monochrome: black pixel");
    check(at(3, 3) == 0xFFFFFFFFu, "monochrome: white pixel");
    check(at(4, 3) == kScreen, "monochrome: transparent pixel");
    check(at(5, 3) == (kScreen ^ 0x00FFFFFFu), "monochrome: inverted pixel");

    // Masked colour: replace, XOR, XOR with black (no change).
    const std::uint32_t masked[] = {0x00112233, 0xFF0F0F0F, 0xFF000000};
    image = host::decodePointerShape(DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MASKED_COLOR, 3, 1, 12,
                                     {reinterpret_cast<const std::uint8_t*>(masked), sizeof(masked)});
    compositor.setPointerShape(image, &error);
    compositor.compose(true, 0, 0, &error);
    check(at(0, 0) == 0xFF112233u, "masked colour: replaced pixel");
    check(at(1, 0) == (kScreen ^ 0x000F0F0Fu), "masked colour: XOR pixel");
    check(at(2, 0) == kScreen, "masked colour: XOR with black");

    // Colour with alpha: opaque, transparent, half; and clipping at the left and bottom-right edges.
    const std::uint32_t colour[] = {0xFFFF0000, 0x00FFFFFF, 0x80FFFFFF};
    image = host::decodePointerShape(DXGI_OUTDUPL_POINTER_SHAPE_TYPE_COLOR, 3, 1, 12,
                                     {reinterpret_cast<const std::uint8_t*>(colour), sizeof(colour)});
    compositor.setPointerShape(image, &error);
    compositor.compose(true, 4, 4, &error);
    check(at(4, 4) == 0xFFFF0000u, "colour: opaque pixel");
    check(at(5, 4) == kScreen, "colour: transparent pixel");
    const std::uint32_t half = at(6, 4);
    check(std::abs(static_cast<int>((half >> 16) & 0xFF) - 0x90) <= 1, "colour: alpha blend");
    compositor.compose(true, -2, 7, &error);
    check(std::abs(static_cast<int>((at(0, 7) >> 16) & 0xFF) - 0x90) <= 1 && at(1, 7) == kScreen,
          "pointer hanging over the left edge is clipped");
    compositor.compose(true, 15, 7, &error);
    check(at(15, 7) == 0xFFFF0000u, "pointer hanging over the right edge is clipped");
    compositor.compose(false, 15, 7, &error);
    check(at(15, 7) == kScreen, "hidden pointer leaves no trace");
}

void testRotation(ID3D11Device* device) {
    // Panel image 3 x 2 with distinct pixels:  0 1 2 / 3 4 5
    std::vector<std::uint32_t> panel;
    for (std::uint32_t i = 0; i < 6; ++i) panel.push_back(0xFF000000u | i);
    const auto image = makeTexture(device, 3, 2, panel);
    const struct {
        DXGI_MODE_ROTATION rotation;
        UINT width;
        std::uint32_t expected[6];
        const char* name;
    } cases[] = {
        {DXGI_MODE_ROTATION_ROTATE90, 2, {3, 0, 4, 1, 5, 2}, "rotation 90"},
        {DXGI_MODE_ROTATION_ROTATE180, 3, {5, 4, 3, 2, 1, 0}, "rotation 180"},
        {DXGI_MODE_ROTATION_ROTATE270, 2, {2, 5, 1, 4, 0, 3}, "rotation 270"},
    };
    for (const auto& c : cases) {
        host::DesktopCompositor compositor;
        std::string error;
        bool ok = compositor.init(device, &error) && compositor.updateDesktop(image.Get(), c.rotation, &error) &&
                  compositor.compose(false, 0, 0, &error);
        if (ok) {
            D3D11_TEXTURE2D_DESC desc{};
            compositor.output()->GetDesc(&desc);
            const auto pixels = pixelsOf(device, compositor.output());
            ok = desc.Width == c.width && pixels.size() == 6;
            for (size_t i = 0; ok && i < 6; ++i) ok = (pixels[i] & 0xFF) == c.expected[i];
        }
        check(ok, c.name);
    }
}

// Both ways into the converter: reading the caller's texture, and copying one that cannot be read directly.
void testConversionInput(ID3D11Device* device) {
    constexpr std::uint32_t kRed = 0xFFFF0000, kGreen = 0xFF00FF00, kBlue = 0xFF0000FF;
    constexpr int kRedY = 63, kGreenY = 173, kBlueY = 32, kWhiteY = 235;
    const struct {
        UINT bindFlags;
        bool direct;
        const char* name;
    } cases[] = {
        {D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, true, "direct input view"},
        {D3D11_BIND_SHADER_RESOURCE, false, "copied input"},
    };
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    for (const auto& c : cases) {
        host::ColorConverter converter;
        std::string error;
        bool ok = converter.init(device, 320, 180, 30, &error);
        // Luma in the middle of the picture, -100 on failure.
        const auto luma = [&](ID3D11Texture2D* source) {
            ID3D11Texture2D* nv12 = ok && source ? converter.convert(source, &error) : nullptr;
            if (!nv12 || converter.readsDirectly() != c.direct) return -100;
            const auto data = readBack(device, nv12, 320, 270);
            return data.size() == 320 * 270 ? data[90 * 320 + 160] : -100;
        };
        const auto picture = [&](int w, int h, std::uint32_t colour) {
            return makeTexture(device, w, h, std::vector<std::uint32_t>(static_cast<size_t>(w * h), colour),
                               c.bindFlags);
        };
        const auto is = [](int got, int want) { return std::abs(got - want) <= 2; };
        const auto first = picture(320, 180, kRed);
        ok = ok && is(luma(first.Get()), kRedY);
        const std::vector<std::uint32_t> green(320 * 180, kGreen);
        context->UpdateSubresource(first.Get(), 0, nullptr, green.data(), 320 * 4, 0);
        const bool changed = ok && is(luma(first.Get()), kGreenY);
        const auto second = picture(320, 180, kBlue);
        const bool other = ok && is(luma(second.Get()), kBlueY);
        const auto larger = picture(640, 360, 0xFFFFFFFF);
        const bool resized = ok && is(luma(larger.Get()), kWhiteY) && is(luma(second.Get()), kBlueY);
        const std::string name = c.name;
        check(ok, (name + ": converts").c_str());
        check(changed, (name + ": new content in the same texture").c_str());
        check(other, (name + ": another texture of the same size").c_str());
        check(resized, (name + ": size change").c_str());
    }
}

void testConversion(ID3D11Device* device) {
    // BT.709 limited range reference values.
    const struct {
        std::uint32_t bgra;
        int y, u, v;
        const char* name;
    } cases[] = {
        {0xFFFF0000, 63, 102, 240, "BT.709 red"},    {0xFF00FF00, 173, 42, 26, "BT.709 green"},
        {0xFF0000FF, 32, 240, 118, "BT.709 blue"},   {0xFFFFFFFF, 235, 128, 128, "limited range white"},
        {0xFF000000, 16, 128, 128, "limited range black"},
    };
    const struct {
        UINT bindFlags;
        bool direct;
        const char* name;
    } variants[] = {
        {D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, true, "direct input view"},
        {D3D11_BIND_SHADER_RESOURCE, false, "copied input"},
    };
    for (const auto& v : variants) {
        for (const auto& c : cases) {
            host::ColorConverter converter;
            std::string error;
            // 4:3 into 16:9 leaves pillars of 40 pixels left and right of a 240 x 180 picture.
            bool ok = converter.init(device, 320, 180, 30, &error);
            const auto source = makeTexture(device, 64, 48, std::vector<std::uint32_t>(64 * 48, c.bgra), v.bindFlags);
            ID3D11Texture2D* nv12 = ok ? converter.convert(source.Get(), &error) : nullptr;
            ok = nv12 != nullptr && converter.readsDirectly() == v.direct;
            if (ok) {
                const auto data = readBack(device, nv12, 320, 270);
                const size_t centre = 90 * 320 + 160, chroma = 180 * 320 + 45 * 320 + 160;
                const size_t bar = 90 * 320 + 10;
                const auto near2 = [](int a, int b) { return std::abs(a - b) <= 2; };
                ok = data.size() == 320 * 270 && near2(data[centre], c.y) && near2(data[chroma], c.u) &&
                     near2(data[chroma + 1], c.v) && near2(data[bar], 16);
                if (!ok && data.size() == 320 * 270)
                    std::printf("     got Y=%d U=%d V=%d bar=%d\n", data[centre], data[chroma], data[chroma + 1],
                                data[bar]);
            }
            check(ok, (std::string(c.name) + ", " + v.name).c_str());
        }
    }
    testConversionInput(device);
    const RECT wide = host::letterboxRect(1920, 1200, 1920, 1080);
    check(wide.left == 96 && wide.right == 1824 && wide.top == 0 && wide.bottom == 1080, "letterbox 16:10 in 16:9");
    const RECT tall = host::letterboxRect(2560, 1080, 1920, 1080);
    check(tall.top == 134 && tall.bottom == 944 && tall.left == 0, "letterbox 21:9 in 16:9");
}

void testAnnexB() {
    // Baseline SPS without VUI (640x480).
    const std::vector<std::uint8_t> sps = {0, 0, 0, 1, 0x67, 0x42, 0xC0, 0x1E, 0xDA, 0x02, 0x80, 0xF6, 0x40};
    const auto patched = host::withBt709Vui(sps);
    check(patched.size() > sps.size() && host::withBt709Vui(patched) == patched, "colour description added once");

    host::ParameterSets sets;
    std::vector<std::uint8_t> first = {0, 0, 0, 1, 0x67, 1, 0, 0, 0, 1, 0x68, 2, 0, 0, 1, 0x65, 3};
    const size_t size = first.size();
    check(sets.complete(first) && first.size() == size, "IDR with SPS/PPS is left alone");
    std::vector<std::uint8_t> delta = {0, 0, 0, 1, 0x41, 9};
    check(!sets.complete(delta) && delta.size() == 6, "non-IDR is left alone");
    std::vector<std::uint8_t> bare = {0, 0, 0, 1, 0x09, 0xF0, 0, 0, 1, 0x65, 3};
    check(sets.complete(bare), "bare IDR detected");
    const auto units = host::splitAnnexB(bare);
    check(units.size() == 4 && units[0].type == 9 && units[1].type == 7 && units[2].type == 8 && units[3].type == 5,
          "SPS/PPS inserted after the access unit delimiter");
}

// SPS + PPS + IDR present.
bool selfContainedIdr(const std::vector<std::uint8_t>& data) {
    bool sps = false, pps = false, idr = false;
    for (const auto& unit : host::splitAnnexB(data)) {
        sps |= unit.type == 7;
        pps |= unit.type == 8;
        idr |= unit.type == 5 && sps && pps;
    }
    return idr;
}

void testEncoderFallback(ID3D11Device* source) {
    auto encoder = host::createMfEncoder();
    host::EncodeConfig config;
    config.width = 640;
    config.height = 360;
    config.kbps = 1000;
    std::string error;
    if (!encoder->configure(source, config, &error)) {
        check(false, "encoder opens");
        return;
    }
    std::vector<std::uint32_t> pixels(640 * 360, 0xFF336699);
    host::CapturedFrame frame{makeTexture(source, 640, 360, pixels), 1, true};
    std::vector<host::EncodedFrame> out;
    const auto sink = [&](host::EncodedFrame&& f) { out.push_back(std::move(f)); };
    const auto encode = [&](int count) {
        bool ok = true;
        for (int i = 0; i < count; ++i) {
            frame.captureUs += 1000;
            ok = encoder->encode(frame, sink) && ok;
        }
        return ok;
    };
    const auto first = encoder->active();
    std::printf("     active: %s\n", codec::toId(first).data());
    check(encode(5) && out.size() == 5, "one frame in, one frame out");
    check(out.size() == 5 && out[0].keyframe && selfContainedIdr(out[0].annexB) && !out[1].keyframe,
          "first frame is an IDR with SPS/PPS");
    check(out.size() == 5 && out[4].captureUs == frame.captureUs, "captureUs follows its frame");
    encoder->requestIdr();
    out.clear();
    check(encode(1) && out.size() == 1 && out[0].keyframe && selfContainedIdr(out[0].annexB), "IDR on request");
    check(encoder->setBitrate(2000) && !encoder->setBitrate(0) && encode(2), "bit rate change accepted");

    // Walk down the whole attempt order by failing each encoder in turn.
    while (encoder->active() != codec::EncoderKind::Software) {
        const auto before = encoder->active();
        host::testing::failNextEncode(*encoder);
        out.clear();
        const bool ok = encode(1);
        check(ok && encoder->active() != before && out.size() == 1 && out[0].keyframe &&
                  selfContainedIdr(out[0].annexB),
              "failing encoder replaced within the same encode() call, starting with an IDR");
        std::printf("     active: %s\n", codec::toId(encoder->active()).data());
        if (encoder->active() == before) break;
    }
    out.clear();
    check(encode(5) && out.size() == 5, "software encoder: one frame in, one frame out");
    host::testing::failNextEncode(*encoder);
    check(!encode(1) && encode(1), "failure of the last encoder is reported and it is opened again");
}

// Low latency mode (section 3.5): the extra task runs for Intel hardware encoding and nothing else.
void testLowLatency() {
    const auto gpus = host::enumerateGpus();
    const host::GpuInfo* intel = nullptr;
    bool hasIntel = false;
    for (const auto& g : gpus) {
        if (g.vendor != codec::GpuVendor::Intel) continue;
        hasIntel = true;
        if (g.h264Encoder) intel = &g;
    }
    check(host::lowLatencyOffered() == hasIntel, "low latency is offered exactly with an Intel GPU");
    std::string error;
    check(!host::GpuAssist::create(LUID{}, &error) && !error.empty(), "low latency task: no such adapter");
    if (!intel) {
        std::printf("SKIP low latency task: no Intel hardware encoder on this machine\n");
        return;
    }
    const auto adapter = host::findAdapter(intel->luid);
    const auto device = adapter ? host::createDevice(adapter.Get(), &error) : nullptr;
    auto encoder = host::createMfEncoder();
    encoder->setLowLatencyMode(true);
    check(!encoder->lowLatencyActive(), "low latency inactive without an open encoder");
    host::EncodeConfig config;
    config.encoder = codec::EncoderKind::Qsv;
    config.gpu = intel->luid;
    config.width = 640;
    config.height = 360;
    config.kbps = 1000;
    if (!device || !encoder->configure(device.Get(), config, &error) ||
        encoder->active() != codec::EncoderKind::Qsv) {
        check(false, "Intel hardware encoder opens");
        return;
    }
    host::CapturedFrame frame{makeTexture(device.Get(), 640, 360, std::vector<std::uint32_t>(640 * 360, 0xFF336699)),
                              1, true};
    int keyframes = 0, frames = 0;
    // One frame; true when it came out.
    const auto encode = [&] {
        const int before = frames;
        frame.captureUs += 1000;
        return encoder->encode(frame,
                               [&](host::EncodedFrame&& f) {
                                   ++frames;
                                   keyframes += f.keyframe ? 1 : 0;
                               }) &&
               frames == before + 1;
    };
    check(encode() && encoder->lowLatencyActive(), "low latency runs from the first frame of Intel hardware encoding");
    keyframes = 0;
    encoder->setLowLatencyMode(false);
    check(encode() && !encoder->lowLatencyActive(), "low latency stops when turned off");
    encoder->setLowLatencyMode(true);
    check(!encoder->lowLatencyActive(), "low latency applies with the next frame, not before");
    check(encode() && encoder->lowLatencyActive() && encode() && encoder->lowLatencyActive(),
          "low latency runs again when turned on");
    check(keyframes == 0, "switching low latency makes no keyframe");

    encoder->setLowLatencyMode(false);
    encode();
    host::testing::failNextAssist(*encoder);
    encoder->setLowLatencyMode(true);
    check(encode() && !encoder->lowLatencyActive(), "low latency task not created: the frame is encoded all the same");
    encoder->setLowLatencyMode(true);
    check(encode() && !encoder->lowLatencyActive(), "a failed task is not tried again by itself");
    encoder->setLowLatencyMode(false);
    encoder->setLowLatencyMode(true);
    check(encode() && encoder->lowLatencyActive(), "off and on again between two frames tries the task again");
    check(keyframes == 0, "a failing task makes no keyframe");

    host::testing::failNextAssistSubmit(*encoder);
    check(encode() && !encoder->lowLatencyActive(), "low latency task not submitted: the frame is encoded all the same");
    check(encode() && !encoder->lowLatencyActive(), "a task that could not be submitted is not tried again by itself");
    encoder->setLowLatencyMode(false);
    encoder->setLowLatencyMode(true);
    check(encode() && encoder->lowLatencyActive(), "off and on again brings back a task that could not be submitted");
    check(keyframes == 0, "a lost submission makes no keyframe");

    // Down to the software encoder, one failure at a time.
    while (encoder->active() != codec::EncoderKind::Software) {
        const auto before = encoder->active();
        host::testing::failNextEncode(*encoder);
        const bool ok = encode();
        const bool software = encoder->active() == codec::EncoderKind::Software;
        check(ok && encoder->active() != before && encoder->lowLatencyActive() == !software,
              software ? "low latency stops with the fall back to software"
                       : "low latency goes on with another Intel hardware encoder");
        if (encoder->active() == before) break;
    }
    check(encode() && !encoder->lowLatencyActive(), "no low latency task for software encoding");

    config.encoder = codec::EncoderKind::Software;
    check(encoder->configure(device.Get(), config, &error) && encode() && !encoder->lowLatencyActive(),
          "software encoder opened directly: no low latency task");
}

void testCaptureRecovery() {
    const auto outputs = host::enumerateOutputs();
    if (outputs.empty()) {
        check(false, "there is an output");
        return;
    }
    auto source = host::createDxgiFrameSource();
    std::string error;
    if (!source->start(outputs.front(), &error)) {
        std::printf("     %s\n", error.c_str());
        check(false, "capture starts");
        return;
    }
    const auto first = source->acquire(1000);
    check(first.has_value() && first->changed, "first frame captured");
    host::testing::loseDuplication(*source);
    const auto during = source->acquire(20);
    check(during && !during->changed && first && during->texture == first->texture,
          "last frame available while duplication is lost");
    bool restored = false;
    for (int i = 0; i < 20 && !restored; ++i) {
        const auto frame = source->acquire(100);
        restored = frame && frame->changed;
    }
    check(restored, "duplication re-created, a new picture arrives");
}

// Frames from another adapter than the encoder's go through system memory.
void testCrossAdapter() {
    const auto gpus = host::enumerateGpus();
    const host::GpuInfo* encoderGpu = nullptr;
    const host::GpuInfo* other = nullptr;
    for (const auto& g : gpus) (g.h264Encoder ? encoderGpu : other) = &g;
    if (!encoderGpu || !other) {
        std::printf("SKIP cross-adapter copy: needs one GPU with and one without a hardware encoder\n");
        return;
    }
    std::string error;
    const auto adapter = host::findAdapter(other->luid);
    const auto device = adapter ? host::createDevice(adapter.Get(), &error) : nullptr;
    auto encoder = host::createMfEncoder();
    host::EncodeConfig config;
    config.width = 640;
    config.height = 360;
    config.gpu = encoderGpu->luid;
    bool ok = device && encoder->configure(device.Get(), config, &error) &&
              encoder->active() != codec::EncoderKind::Software;
    int frames = 0;
    if (ok) {
        const host::CapturedFrame frame{
            makeTexture(device.Get(), 800, 600, std::vector<std::uint32_t>(800 * 600, 0xFF884422)), 1, true};
        for (int i = 0; i < 3; ++i) ok = encoder->encode(frame, [&](host::EncodedFrame&&) { ++frames; }) && ok;
    }
    check(ok && frames == 3, "cross-adapter encode");
}

}  // namespace

int runSelfTest() {
    failures = 0;
    const auto outputs = host::enumerateOutputs();
    std::string error;
    const auto adapter = outputs.empty() ? nullptr : host::findAdapter(outputs.front().adapter);
    const auto device = adapter ? host::createDevice(adapter.Get(), &error) : nullptr;
    if (!device) {
        check(false, "D3D11 device for the first output");
        return failures;
    }
    testAnnexB();
    testPointer(device.Get());
    testRotation(device.Get());
    testConversion(device.Get());
    testEncoderFallback(device.Get());
    testCrossAdapter();
    testLowLatency();
    testCaptureRecovery();
    std::printf("%d failure(s)\n", failures);
    return failures;
}

}  // namespace ed::probe
