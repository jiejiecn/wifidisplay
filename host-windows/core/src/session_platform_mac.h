// SPDX-License-Identifier: GPL-3.0-only
// What session.cpp needs of macOS; the counterpart of session_platform_win.h.
#pragma once

#include <IOKit/pwr_mgt/IOPMLib.h>
#include <pthread.h>
#include <sys/event.h>
#include <sys/resource.h>
#include <unistd.h>

#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#include "ed/host/clock.h"
#include "ed/host/encoder.h"
#include "ed/host/frame_source.h"

namespace ed::host {

inline std::unique_ptr<IFrameSource> createPlatformSource() { return createScreenCaptureSource(); }
inline std::unique_ptr<IEncoder> createPlatformEncoder() { return createVideoToolboxEncoder(); }

// The helpers of win_util.h that session.cpp uses.
inline bool fail(std::string* err, std::string text) {
    if (err) *err = std::move(text);
    return false;
}
inline bool sameLuid(const LUID& a, const LUID& b) noexcept {
    return a.LowPart == b.LowPart && a.HighPart == b.HighPart;
}

inline void Sleep(unsigned milliseconds) { std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds)); }

// Sleeps until a time of qpcNowUs() and can be woken. A kqueue timer with NOTE_CRITICAL: the system defers
// ordinary timers by up to a quarter of their length, more than the frame pacing tolerates.
class Sleeper {
 public:
    Sleeper() : queue_(kqueue()) {
        struct kevent wake;
        EV_SET(&wake, kWake, EVFILT_USER, EV_ADD, 0, 0, nullptr);  // no EV_CLEAR: stays triggered
        if (queue_ >= 0 && kevent(queue_, &wake, 1, nullptr, 0, nullptr) != 0) {
            close(queue_);
            queue_ = -1;
        }
    }
    ~Sleeper() {
        if (queue_ >= 0) close(queue_);
    }
    Sleeper(const Sleeper&) = delete;
    Sleeper& operator=(const Sleeper&) = delete;

    // Once woken for good (stop), every later wait returns at once.
    void wakeForever() {
        struct kevent wake;
        EV_SET(&wake, kWake, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
        if (queue_ >= 0) kevent(queue_, &wake, 1, nullptr, 0, nullptr);
    }

    void until(std::uint64_t us) const {
        const std::uint64_t now = qpcNowUs();
        if (us <= now) return;
        struct kevent timer, fired;
        EV_SET(&timer, kTimer, EVFILT_TIMER, EV_ADD | EV_ONESHOT, NOTE_USECONDS | NOTE_CRITICAL,
               static_cast<std::intptr_t>(us - now), nullptr);
        if (queue_ < 0 || kevent(queue_, &timer, 1, &fired, 1, nullptr) < 0)
            std::this_thread::sleep_for(std::chrono::microseconds(us - now));
    }

 private:
    static constexpr std::uintptr_t kWake = 1, kTimer = 2;
    int queue_;
};

// Raised priority for the media thread.
class MediaThreadSetup {
 public:
    MediaThreadSetup() { pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0); }
    MediaThreadSetup(const MediaThreadSetup&) = delete;
    MediaThreadSetup& operator=(const MediaThreadSetup&) = delete;
};

// The computer does not go to sleep while this object lives (the display may still turn off here).
class KeepAwake {
 public:
    KeepAwake() {
        if (IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleSystemSleep, kIOPMAssertionLevelOn,
                                        CFSTR("wifidisplay is streaming to a display"), &assertion_) != kIOReturnSuccess)
            assertion_ = kIOPMNullAssertionID;
    }
    ~KeepAwake() {
        if (assertion_ != kIOPMNullAssertionID) IOPMAssertionRelease(assertion_);
    }
    KeepAwake(const KeepAwake&) = delete;
    KeepAwake& operator=(const KeepAwake&) = delete;

 private:
    IOPMAssertionID assertion_ = kIOPMNullAssertionID;
};

// Process CPU time in percent of all processors.
class CpuMeter {
 public:
    std::optional<double> sample() {
        rusage usage{};
        if (getrusage(RUSAGE_SELF, &usage) != 0) return std::nullopt;
        const auto value = [](const timeval& t) {
            return static_cast<std::uint64_t>(t.tv_sec) * 1'000'000 + static_cast<std::uint64_t>(t.tv_usec);
        };
        const std::uint64_t cpu = value(usage.ru_utime) + value(usage.ru_stime);
        const std::uint64_t now = qpcNowUs();
        std::optional<double> result;
        const unsigned processors = std::thread::hardware_concurrency();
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
