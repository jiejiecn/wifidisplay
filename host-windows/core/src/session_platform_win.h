// SPDX-License-Identifier: GPL-3.0-only
// What session.cpp needs of Windows: waiting, the media thread's scheduling, staying awake and CPU time.
// The macOS counterpart is session_platform_mac.h.
#pragma once

#include <windows.h>

#include <avrt.h>
#include <mmsystem.h>

#include <memory>
#include <optional>

#include "ed/host/clock.h"
#include "ed/host/encoder.h"
#include "ed/host/frame_source.h"
#include "win_util.h"

namespace ed::host {

inline std::unique_ptr<IFrameSource> createPlatformSource() { return createDxgiFrameSource(); }
inline std::unique_ptr<IEncoder> createPlatformEncoder() { return createMfEncoder(); }

// Sleeps with sub-millisecond accuracy and can be woken.
class Sleeper {
 public:
    Sleeper()
        : timer_(CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*HIGH_RESOLUTION*/, TIMER_ALL_ACCESS)),
          wake_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~Sleeper() {
        if (timer_) CloseHandle(timer_);
        if (wake_) CloseHandle(wake_);
    }
    Sleeper(const Sleeper&) = delete;
    Sleeper& operator=(const Sleeper&) = delete;

    // Manual reset: once woken for good (stop), every later wait returns at once.
    void wakeForever() { SetEvent(wake_); }

    void until(std::uint64_t us) const {
        const std::uint64_t now = qpcNowUs();
        if (us <= now) return;
        LARGE_INTEGER due{};
        due.QuadPart = -static_cast<LONGLONG>((us - now) * 10);
        if (timer_ && SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) {
            const HANDLE handles[2] = {wake_, timer_};
            WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        } else {
            WaitForSingleObject(wake_, static_cast<DWORD>((us - now) / 1000));
        }
    }

 private:
    HANDLE timer_;
    HANDLE wake_;
};

// Raised priority, millisecond timers (AcquireNextFrame) and per-monitor DPI awareness for one thread.
class MediaThreadSetup {
 public:
    MediaThreadSetup() {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        DWORD index = 0;
        mmcss_ = AvSetMmThreadCharacteristicsW(L"Capture", &index);
        if (!mmcss_) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        timeBeginPeriod(1);
    }
    ~MediaThreadSetup() {
        timeEndPeriod(1);
        if (mmcss_) AvRevertMmThreadCharacteristics(mmcss_);
    }
    MediaThreadSetup(const MediaThreadSetup&) = delete;
    MediaThreadSetup& operator=(const MediaThreadSetup&) = delete;

 private:
    HANDLE mmcss_ = nullptr;
};

// The computer does not go to sleep while this thread lives (the display may still turn off here).
class KeepAwake {
 public:
    KeepAwake() { SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED); }
    ~KeepAwake() { SetThreadExecutionState(ES_CONTINUOUS); }
    KeepAwake(const KeepAwake&) = delete;
    KeepAwake& operator=(const KeepAwake&) = delete;
};

// Process CPU time in percent of all processors.
class CpuMeter {
 public:
    std::optional<double> sample() {
        FILETIME creation, exit, kernel, user;
        if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user)) return std::nullopt;
        const auto value = [](const FILETIME& t) {
            return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
        };
        const std::uint64_t cpu = (value(kernel) + value(user)) / 10;  // us
        const std::uint64_t now = qpcNowUs();
        std::optional<double> result;
        const DWORD processors = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        if (lastUs_ != 0 && now > lastUs_ && processors != 0)
            result = 100.0 * static_cast<double>(cpu - lastCpu_) / static_cast<double>(now - lastUs_) / processors;
        lastUs_ = now;
        lastCpu_ = cpu;
        return result;
    }

 private:
    std::uint64_t lastUs_ = 0, lastCpu_ = 0;
};

}  // namespace ed::host
