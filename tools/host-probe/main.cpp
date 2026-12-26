// SPDX-License-Identifier: GPL-3.0-only
// wifidisplay-host-probe: developer tool for ed_host_core (capture and encode on this machine).
#include <windows.h>

#include <timeapi.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "ed/host/clock.h"
#include "ed/host/encoder.h"
#include "ed/host/frame_source.h"
#include "ed/host/gpu.h"
#include "ed/host/virtual_display.h"
#include "probe.h"

namespace {

using namespace ed;

struct Options {
    bool list = false;
    bool selfTest = false;
    std::string record;
    int seconds = 5;
    int fps = ed::codec::kDefaultFps;
    int kbps = ed::codec::kDefaultKbps;
    int width = 1920;
    int height = 1080;
    std::string encoder = "auto";
    int gpu = -1;
    int output = -1;
    int idrEveryMs = 0;
    int bitrateStep = 0;
    int virtualWidth = 0, virtualHeight = 0; // --virtual: capture a virtual screen of this size
    bool virtualBoth = false;
    bool sizeGiven = false;
    bool lowLatency = false;
};

int usage() {
    std::cerr << "wifidisplay-host-probe --list\n"
                 "wifidisplay-host-probe --selftest\n"
                 "wifidisplay-host-probe --record <out.h264> [--seconds N] [--fps F] [--kbps K] [--size WxH]\n"
                 "              [--encoder auto|nvenc|qsv|amf|mft|software] [--gpu <index>] [--output <index>]\n"
                 "              [--idr-every-ms N] [--bitrate-step <kbps, applied halfway>]\n"
                 "              [--low-latency]  extra GPU task before each frame (Intel hardware encoding only)\n"
                 "wifidisplay-host-probe --virtual <WxH> [--record <out.h264>] [record options]\n"
                 "wifidisplay-host-probe --virtual-both [--virtual <WxH>] [record options]\n"
                 "              adds the virtual screen(s), captures them and removes them again\n";
    return 2;
}

std::optional<Options> parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        if (a == "--list") {
            o.list = true;
            continue;
        }
        if (a == "--selftest") {
            o.selfTest = true;
            continue;
        }
        if (a == "--virtual-both") {
            o.virtualBoth = true;
            continue;
        }
        if (a == "--low-latency") {
            o.lowLatency = true;
            continue;
        }
        if (i + 1 >= argc) return std::nullopt;
        const char* v = argv[++i];
        if (a == "--record") o.record = v;
        else if (a == "--seconds") o.seconds = std::atoi(v);
        else if (a == "--fps") o.fps = std::atoi(v);
        else if (a == "--kbps") o.kbps = std::atoi(v);
        else if (a == "--encoder") o.encoder = v;
        else if (a == "--gpu") o.gpu = std::atoi(v);
        else if (a == "--output") o.output = std::atoi(v);
        else if (a == "--idr-every-ms") o.idrEveryMs = std::atoi(v);
        else if (a == "--bitrate-step") o.bitrateStep = std::atoi(v);
        else if (a == "--size") {
            if (sscanf_s(v, "%dx%d", &o.width, &o.height) != 2) return std::nullopt;
            o.sizeGiven = true;
        } else if (a == "--virtual") {
            if (sscanf_s(v, "%dx%d", &o.virtualWidth, &o.virtualHeight) != 2) return std::nullopt;
        } else
            return std::nullopt;
    }
    if (o.virtualBoth && o.virtualWidth == 0) {
        o.virtualWidth = 1920;
        o.virtualHeight = 1080;
    }
    if (!o.list && !o.selfTest && o.record.empty() && o.virtualWidth == 0) return std::nullopt;
    if (o.seconds < 1 || o.fps < 1 || o.fps > 240) return std::nullopt;
    return o;
}

std::string utf8(const std::wstring& text) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string out(n > 1 ? static_cast<size_t>(n - 1) : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, out.data(), n, nullptr, nullptr);
    return out;
}

void list() {
    const std::uint64_t start = host::qpcNowUs();
    const auto gpus = host::enumerateGpus();
    std::printf("GPUs (probed in %llu ms):\n",
                static_cast<unsigned long long>((host::qpcNowUs() - start) / 1000));
    std::vector<codec::GpuVendor> all;
    for (size_t i = 0; i < gpus.size(); ++i) {
        const auto& g = gpus[i];
        std::printf("  [%zu] %s  luid %08lx:%08lx  H.264 hardware encoder: %s\n", i, utf8(g.name).c_str(),
                    g.luid.HighPart, g.luid.LowPart, g.h264Encoder ? "yes" : "no");
        if (g.h264Encoder) all.push_back(g.vendor);
    }
    std::printf("Outputs:\n");
    const auto outputs = host::enumerateOutputs();
    for (size_t i = 0; i < outputs.size(); ++i) {
        const auto& o = outputs[i];
        std::printf("  [%zu] %s  %ldx%ld at (%ld,%ld)  adapter %08lx:%08lx%s\n", i, utf8(o.deviceName).c_str(),
                    o.rect.right - o.rect.left, o.rect.bottom - o.rect.top, o.rect.left, o.rect.top,
                    o.adapter.HighPart, o.adapter.LowPart, o.primary ? "  primary" : "");
    }
    std::printf("Usable encoders (all GPUs):");
    for (codec::EncoderKind k : codec::availableEncoders(all)) std::printf(" %s", codec::toId(k).data());
    std::printf("\n");
}

std::uint64_t processCpuUs() {
    FILETIME creation, exit, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user)) return 0;
    const auto value = [](const FILETIME& t) {
        return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    };
    return (value(kernel) + value(user)) / 10;
}

// Sleeps with sub-millisecond accuracy.
class Sleeper {
public:
    Sleeper() : timer_(CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*HIGH_RESOLUTION*/, TIMER_ALL_ACCESS)) {}
    ~Sleeper() {
        if (timer_) CloseHandle(timer_);
    }
    Sleeper(const Sleeper&) = delete;
    Sleeper& operator=(const Sleeper&) = delete;
    void until(std::uint64_t us) const {
        const std::uint64_t now = host::qpcNowUs();
        if (us <= now) return;
        LARGE_INTEGER due{};
        due.QuadPart = -static_cast<LONGLONG>((us - now) * 10);
        if (timer_ && SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE))
            WaitForSingleObject(timer_, INFINITE);
        else
            Sleep(static_cast<DWORD>((us - now) / 1000));
    }

private:
    HANDLE timer_;
};

double percentile(std::vector<std::uint64_t> values, double p) {
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    const size_t i = static_cast<size_t>(p * static_cast<double>(values.size() - 1) + 0.5);
    return static_cast<double>(values[i]) / 1000.0;
}

// `device`: capture that output instead of --output.
int record(const Options& o, const std::wstring& device = {}) {
    const auto outputs = host::enumerateOutputs();
    int index = o.output;
    for (size_t i = 0; index < 0 && i < outputs.size(); ++i)
        if (device.empty() && outputs[i].primary) index = static_cast<int>(i);
    for (size_t i = 0; !device.empty() && i < outputs.size(); ++i)
        if (outputs[i].deviceName == device) index = static_cast<int>(i);
    if (index < 0 || index >= static_cast<int>(outputs.size())) {
        std::cerr << "no such output\n";
        return 1;
    }
    std::string error;
    auto source = host::createDxgiFrameSource();
    if (!source->start(outputs[static_cast<size_t>(index)], &error)) {
        std::cerr << "capture: " << error << "\n";
        return 1;
    }
    host::EncodeConfig config;
    config.encoder = codec::encoderKindFromId(o.encoder);
    config.width = o.width;
    config.height = o.height;
    config.fps = o.fps;
    config.kbps = o.kbps;
    if (o.gpu >= 0) {
        const auto gpus = host::enumerateGpus();
        if (o.gpu >= static_cast<int>(gpus.size())) {
            std::cerr << "no such GPU\n";
            return 1;
        }
        config.gpu = gpus[static_cast<size_t>(o.gpu)].luid;
    }
    auto encoder = host::createMfEncoder();
    if (!encoder->configure(source->device(), config, &error)) {
        std::cerr << "encoder: " << error << "\n";
        return 1;
    }
    encoder->setLowLatencyMode(o.lowLatency);
    std::ofstream file;
    if (!o.record.empty()) file.open(o.record, std::ios::binary);
    if (!o.record.empty() && !file) {
        std::cerr << "cannot write " << o.record << "\n";
        return 1;
    }

    std::vector<std::uint64_t> changedLatency, allLatency, ages, encodeTimes;
    std::uint64_t encodeStart = 0;
    std::uint64_t submitted = 0, received = 0, held = 0, changedFrames = 0, keyframes = 0, assisted = 0;
    std::uint64_t bytes[2] = {0, 0};
    std::uint64_t halfUs[2] = {0, 0};
    bool changed = false;
    int half = 0;
    const auto sink = [&](host::EncodedFrame&& frame) {
        ++received;
        if (frame.keyframe) ++keyframes;
        if (file.is_open())
            file.write(reinterpret_cast<const char*>(frame.annexB.data()),
                       static_cast<std::streamsize>(frame.annexB.size()));
        bytes[half] += frame.annexB.size();
        const std::uint64_t latency = frame.encodedUs - frame.captureUs;
        allLatency.push_back(latency);
        encodeTimes.push_back(frame.encodedUs - encodeStart);
        if (changed) changedLatency.push_back(latency);
    };

    const std::uint64_t interval = 1'000'000u / static_cast<unsigned>(o.fps);
    source->acquire(500);  // the first picture
    timeBeginPeriod(1);    // AcquireNextFrame time-outs are bound to the system timer
    const Sleeper sleeper;
    const std::uint64_t cpuStart = processCpuUs();
    const std::uint64_t start = host::qpcNowUs();
    const std::uint64_t end = start + static_cast<std::uint64_t>(o.seconds) * 1'000'000;
    const std::uint64_t idrEvery = static_cast<std::uint64_t>(o.idrEveryMs) * 1000;
    std::uint64_t nextIdr = start + idrEvery;
    std::uint64_t next = start;
    std::uint64_t halfStart = start;
    while (next < end) {
        // Media-thread pacing: wake a little before the tick, take what has accumulated, then wait for a
        // fresher picture and lock the tick to it.
        constexpr std::uint64_t kEarlyUs = 8000, kLateUs = 10000;
        sleeper.until(next - std::min(next, kEarlyUs));
        auto frame = source->acquire(0);
        const std::uint64_t now = host::qpcNowUs();
        const int waitMs = now < next + kLateUs ? static_cast<int>((next + kLateUs - now) / 1000) : 0;
        auto fresh = source->acquire(waitMs);
        const bool locked = fresh && fresh->changed;
        if (locked || !frame || !frame->changed) frame = fresh;
        next = (locked && frame->captureUs + interval > next) ? frame->captureUs + interval : next + interval;
        next = std::max(next, host::qpcNowUs());
        if (!frame) continue;

        const std::uint64_t t = host::qpcNowUs();
        if (o.bitrateStep > 0 && half == 0 && t >= start + (end - start) / 2) {
            encoder->setBitrate(o.bitrateStep);
            halfUs[0] = t - halfStart;
            halfStart = t;
            half = 1;
        }
        if (idrEvery && t >= nextIdr) {
            encoder->requestIdr();
            nextIdr += idrEvery;
        }
        changed = frame->changed;
        if (changed) ++changedFrames;
        ++submitted;
        encodeStart = host::qpcNowUs();
        if (changed) ages.push_back(encodeStart - std::min(encodeStart, frame->captureUs));
        if (!encoder->encode(*frame, sink)) {
            std::cerr << "encode failed\n";
            return 1;
        }
        if (encoder->lowLatencyActive()) ++assisted;
        held = std::max(held, submitted - received);
    }
    const std::uint64_t stop = host::qpcNowUs();
    timeEndPeriod(1);
    halfUs[half] = stop - halfStart;
    const std::uint64_t cpu = processCpuUs() - cpuStart;
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    const double seconds = static_cast<double>(stop - start) / 1e6;
    const auto kbps = [](std::uint64_t b, std::uint64_t us) {
        return us ? static_cast<double>(b) * 8000.0 / static_cast<double>(us) : 0.0;
    };

    static std::mutex report; // --virtual-both records two outputs at once
    const std::lock_guard lock(report);
    if (!device.empty()) std::printf("--- %s\n", utf8(device).c_str());
    std::printf("active encoder        : %s\n", codec::toId(encoder->active()).data());
    std::printf("frames                : %llu in %.2f s (%llu changed, %llu IDR)\n",
                static_cast<unsigned long long>(received), seconds, static_cast<unsigned long long>(changedFrames),
                static_cast<unsigned long long>(keyframes));
    std::printf("low latency task      : %s, submitted before %llu of %llu frames\n", o.lowLatency ? "on" : "off",
                static_cast<unsigned long long>(assisted), static_cast<unsigned long long>(submitted));
    std::printf("achieved fps          : %.2f\n", static_cast<double>(received) / seconds);
    std::printf("average bitrate       : %.0f kbps\n", kbps(bytes[0] + bytes[1], stop - start));
    if (o.bitrateStep > 0)
        std::printf("bitrate per half      : %.0f kbps (set %d), %.0f kbps (set %d)\n", kbps(bytes[0], halfUs[0]),
                    o.kbps, kbps(bytes[1], halfUs[1]), o.bitrateStep);
    std::printf("capture->encoded ms   : median %.2f, p95 %.2f (changed frames)\n", percentile(changedLatency, 0.5),
                percentile(changedLatency, 0.95));
    std::printf("acquire->encoded ms   : median %.2f, p95 %.2f (all frames; repeats count from acquire)\n",
                percentile(allLatency, 0.5), percentile(allLatency, 0.95));
    std::printf("  of which             : frame age at encode() median %.2f, p95 %.2f; convert+encode median %.2f, p95 %.2f\n",
                percentile(ages, 0.5), percentile(ages, 0.95), percentile(encodeTimes, 0.5),
                percentile(encodeTimes, 0.95));
    std::printf("max frames held       : %llu\n", static_cast<unsigned long long>(held));
    std::printf("process CPU           : %.1f %% of %lu logical processors\n",
                100.0 * static_cast<double>(cpu) / (seconds * 1e6 * system.dwNumberOfProcessors),
                system.dwNumberOfProcessors);
    return 0;
}

host::IVirtualDisplayBackend* gBackend = nullptr;

BOOL WINAPI removeOnCtrlC(DWORD) {
    if (gBackend) gBackend->removeAll();
    return FALSE; // then end as usual
}

int recordVirtual(Options o) {
    const auto backend = host::createVddBackend();
    if (!o.sizeGiven) {
        o.width = o.virtualWidth;
        o.height = o.virtualHeight;
    }
    // Killing this process removes them too: the service notices.
    // Only what this run adds is removed, whatever happens.
    struct Screens {
        host::IVirtualDisplayBackend& backend;
        std::vector<int> added;
        ~Screens() {
            for (const int slot : added) {
                const std::uint64_t start = host::qpcNowUs();
                backend.remove(slot);
                std::printf("slot %d removed in %llu ms\n", slot,
                            static_cast<unsigned long long>((host::qpcNowUs() - start) / 1000));
            }
        }
    } screens{*backend, {}};
    gBackend = backend.get();
    SetConsoleCtrlHandler(removeOnCtrlC, TRUE);

    std::vector<std::wstring> devices;
    for (int slot = 0; slot < (o.virtualBoth ? 2 : 1); ++slot) {
        if (backend->find(slot)) {
            std::cerr << "slot " << slot << " is already added\n";
            return 1;
        }
        std::string error;
        const std::uint64_t start = host::qpcNowUs();
        const auto screen = backend->add(slot, o.virtualWidth, o.virtualHeight, host::refreshFor(o.fps), &error);
        if (!screen) {
            std::cerr << "slot " << slot << ": " << error << "\n";
            return 1;
        }
        screens.added.push_back(slot);
        devices.push_back(screen->deviceName);
        std::printf("slot %d added in %llu ms: %s  %dx%d@%d at (%ld,%ld)\n", slot,
                    static_cast<unsigned long long>((host::qpcNowUs() - start) / 1000),
                    utf8(screen->deviceName).c_str(), screen->width, screen->height, screen->refreshHz,
                    screen->rect.left, screen->rect.top);
    }
    std::vector<int> results(devices.size(), 1);
    std::vector<std::thread> threads;
    for (size_t i = 0; i < devices.size(); ++i) {
        Options one = o;
        if (i > 0 && !one.record.empty()) one.record += "." + std::to_string(i);
        threads.emplace_back([&results, &devices, one, i] { results[i] = record(one, devices[i]); });
    }
    for (auto& thread : threads) thread.join();
    return std::all_of(results.begin(), results.end(), [](int r) { return r == 0; }) ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto options = parse(argc, argv);
    if (!options) return usage();
    if (options->list) list();
    if (options->selfTest) return ed::probe::runSelfTest() == 0 ? 0 : 1;
    if (options->virtualWidth > 0) return recordVirtual(*options);
    if (!options->record.empty()) return record(*options);
    return 0;
}
