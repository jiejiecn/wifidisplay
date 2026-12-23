// SPDX-License-Identifier: GPL-3.0-only
// VDD backend: software devices from the screen service, arranged with SetDisplayConfig (ADR-001).
//
// Windows takes a new monitor into the desktop by itself, sometimes moving others; after every change the
// other monitors are therefore put back as they were. Nothing is written to Windows' configuration
// database: the user's positions are kept here.
#include "ed/host/virtual_display.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <set>

#include "ed/host/clock.h"
#include "ed/host/display_topology.h"
#include "ed/host/driver_status.h"
#include "ed/host/gpu.h"
#include "ed/host/screen_client.h"
#include "ed/log/log.h"
#include "placement.h"
#include "win_util.h"

namespace ed::host {
namespace {

using display::ScreenTarget;
using display::Topology;
using screens::Command;

bool sameLuid(const LUID& a, const LUID& b) { return a.LowPart == b.LowPart && a.HighPart == b.HighPart; }

std::optional<ScreenTarget> targetOf(int slot) {
    for (const ScreenTarget& t : display::screenTargets()) {
        if (t.slot == slot) return t;
    }
    return std::nullopt;
}

bool isTarget(const DISPLAYCONFIG_PATH_INFO& path, const ScreenTarget& t) {
    return sameLuid(path.targetInfo.adapterId, t.adapter) && path.targetInfo.id == t.targetId;
}

std::wstring sourceName(const DISPLAYCONFIG_PATH_INFO& path) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME name{};
    name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    name.header.size = sizeof(name);
    name.header.adapterId = path.sourceInfo.adapterId;
    name.header.id = path.sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS) return {};
    return name.viewGdiDeviceName;
}

std::optional<size_t> activePath(const Topology& t, const ScreenTarget& target) {
    for (size_t i = 0; i < t.paths.size(); ++i) {
        if (isTarget(t.paths[i], target)) return i;
    }
    return std::nullopt;
}

// Everything but the screen of `target`.
Topology without(const Topology& t, const ScreenTarget& target) {
    std::vector<bool> keep(t.paths.size());
    for (size_t i = 0; i < keep.size(); ++i) keep[i] = !isTarget(t.paths[i], target);
    return display::selectPaths(t, keep);
}

RECT rectOf(const DISPLAYCONFIG_SOURCE_MODE& m) {
    return {m.position.x, m.position.y, m.position.x + static_cast<LONG>(m.width),
            m.position.y + static_cast<LONG>(m.height)};
}

std::vector<RECT> rectsOf(const Topology& t) {
    std::vector<RECT> rects;
    for (size_t i = 0; i < t.paths.size(); ++i) {
        if (const auto* mode = display::sourceModeOf(t, i)) rects.push_back(rectOf(*mode));
    }
    return rects;
}

int refreshOf(const DISPLAYCONFIG_PATH_INFO& path) {
    const auto& r = path.targetInfo.refreshRate;
    return r.Denominator ? static_cast<int>(std::lround(static_cast<double>(r.Numerator) / r.Denominator)) : 0;
}

// Whether Windows lists the mode for the monitor behind `device`; empty when it lists none at all.
std::optional<bool> modeListed(const std::wstring& device, int width, int height, int hz) {
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    DWORD i = 0;
    for (; EnumDisplaySettingsExW(device.c_str(), i, &mode, 0); ++i) {
        if (mode.dmPelsWidth == static_cast<DWORD>(width) && mode.dmPelsHeight == static_cast<DWORD>(height) &&
            mode.dmDisplayFrequency == static_cast<DWORD>(hz))
            return true;
    }
    if (i == 0) return std::nullopt;
    return false;
}

class VddBackend final : public IVirtualDisplayBackend {
public:
    explicit VddBackend(VirtualDisplayOptions options) : options_(std::move(options)) {}

    int slots() override {
        return queryDriverStatus().state == DriverState::Installed ? static_cast<int>(screens::kSlotCount) : 0;
    }

    std::optional<VirtualScreen> add(int slot, int width, int height, int refreshHz, std::string* err) override {
        std::lock_guard lock(mutex_);
        if (slot < 0 || slot >= static_cast<int>(screens::kSlotCount) || width <= 0 || height <= 0 || refreshHz <= 0) {
            fail(err, "invalid screen or mode");
            return std::nullopt;
        }
        // The desktop as it is to stay, the new screen aside.
        Topology before;
        if (!query(before, err)) return std::nullopt;
        std::optional<ScreenTarget> target = held_.count(slot) ? targetOf(slot) : std::nullopt;
        const bool created = !target;
        if (created) {
            target = create(slot, err);
            if (!target) return std::nullopt;
        }
        if (!arrange(slot, *target, without(before, *target), width, height, refreshHz, created, err)) {
            removeLocked(slot);
            return std::nullopt;
        }
        // DXGI learns about a new output a moment after SetDisplayConfig returns.
        const std::uint64_t deadline = qpcNowUs() + 3'000'000;
        for (;;) {
            if (const auto screen = findLocked(slot)) {
                const auto outputs = enumerateOutputs();
                if (std::any_of(outputs.begin(), outputs.end(),
                                [&](const OutputInfo& o) { return o.deviceName == screen->deviceName; })) {
                    return screen;
                }
            }
            if (qpcNowUs() >= deadline) break;
            Sleep(20);
        }
        removeLocked(slot);
        fail(err, "the virtual screen did not appear as a DXGI output within 3 s");
        return std::nullopt;
    }

    bool setMode(int slot, int width, int height, int refreshHz, std::string* err) override {
        std::lock_guard lock(mutex_);
        const auto target = held_.count(slot) ? targetOf(slot) : std::nullopt;
        Topology current;
        if (!query(current, err)) return false;
        if (!target || !activePath(current, *target)) return fail(err, "the virtual screen is not in the desktop");
        if (width <= 0 || height <= 0 || refreshHz <= 0) return fail(err, "invalid mode");
        return arrange(slot, *target, without(current, *target), width, height, refreshHz, false, err);
    }

    void remove(int slot) override {
        std::lock_guard lock(mutex_);
        removeLocked(slot);
    }

    void removeAll() override {
        std::lock_guard lock(mutex_);
        const std::set<int> all = held_;
        for (const int slot : all) removeLocked(slot);
        client_.close();
    }

    std::optional<VirtualScreen> find(int slot) override {
        std::lock_guard lock(mutex_);
        return findLocked(slot);
    }

    std::vector<MonitorInfo> monitors() override {
        std::lock_guard lock(mutex_);
        std::vector<MonitorInfo> result;
        Topology current;
        if (!query(current)) return result;
        for (size_t i = 0; i < current.paths.size(); ++i) {
            const auto* mode = display::sourceModeOf(current, i);
            if (!mode) continue;
            // One look at the device per path: it may be leaving while this loop runs.
            std::optional<int> slot;
            if (display::monitorKind(current.paths[i], &slot) == display::MonitorKind::Departing) continue;
            MonitorInfo info;
            info.deviceName = sourceName(current.paths[i]);
            // Cloned monitors share a source: one entry.
            if (std::any_of(result.begin(), result.end(),
                            [&info](const MonitorInfo& m) { return m.deviceName == info.deviceName; })) {
                continue;
            }
            const auto& t = current.paths[i].targetInfo;
            DISPLAYCONFIG_TARGET_DEVICE_NAME name;
            if (display::queryTargetName(t.adapterId, t.id, name)) info.name = name.monitorFriendlyDeviceName;
            info.rect = rectOf(*mode);
            info.primary = mode->position.x == 0 && mode->position.y == 0;
            if (slot) {
                info.virtualSlot = *slot;
                if (held_.count(*slot)) observe(*slot, current, i);
            }
            result.push_back(std::move(info));
        }
        return result;
    }

private:
    // The active paths, without monitors that are being removed: they are neither shown nor held on to.
    static bool query(Topology& t, std::string* err = nullptr) {
        std::wstring error;
        if (!display::queryActiveTopology(t, error)) {
            fail(err, narrow(error));
            return false;
        }
        std::vector<bool> keep(t.paths.size());
        for (size_t i = 0; i < keep.size(); ++i) {
            keep[i] = display::monitorKind(t.paths[i]) != display::MonitorKind::Departing;
        }
        t = display::selectPaths(t, keep);
        return true;
    }

    // Has the service create the slot's device and waits for its monitor.
    std::optional<ScreenTarget> create(int slot, std::string* err) {
        // Twice: the first connection may be to a service that has died or just ended.
        for (int attempt = 0; attempt < 2; ++attempt) {
            screens::ClientError error = screens::ClientError::None;
            if (!client_.connected()) held_.clear(); // whatever it had went with the connection
            if (!client_.connect(error)) {
                fail(err, screens::toString(error));
                return std::nullopt;
            }
            // A device without its monitor is of no use: make it anew.
            if (held_.count(slot) && !client_.request(Command::Remove, static_cast<std::uint32_t>(slot))) continue;
            const auto reply = client_.request(Command::Create, static_cast<std::uint32_t>(slot));
            if (!reply) continue;
            if (reply->status != screens::Status::Ok) {
                held_.erase(slot);
                closeWhenUnused();
                fail(err, "the screen device could not be created (" + std::to_string(reply->detail) + ")");
                return std::nullopt;
            }
            held_.insert(slot);
            const std::uint64_t deadline = qpcNowUs() + 8'000'000;
            while (qpcNowUs() < deadline) {
                if (const auto target = targetOf(slot)) return target;
                Sleep(20);
            }
            removeLocked(slot);
            fail(err, "no monitor appeared for the screen device");
            return std::nullopt;
        }
        held_.clear();
        fail(err, screens::toString(screens::ClientError::Disconnected));
        return std::nullopt;
    }

    void closeWhenUnused() {
        if (held_.empty()) client_.close();
    }

    void observe(int slot, const Topology& t, size_t path) {
        const auto* mode = display::sourceModeOf(t, path);
        if (!mode) return;
        const POINT position{mode->position.x, mode->position.y};
        const auto known = options_.positions.find(slot);
        if (known != options_.positions.end() && known->second.x == position.x && known->second.y == position.y) return;
        options_.positions[slot] = position;
        if (options_.positionChanged) options_.positionChanged(slot, position);
    }

    std::optional<VirtualScreen> findLocked(int slot) {
        Topology current;
        const auto target = held_.count(slot) ? targetOf(slot) : std::nullopt;
        if (!target || !query(current)) return std::nullopt;
        const auto path = activePath(current, *target);
        if (!path) return std::nullopt;
        const auto* mode = display::sourceModeOf(current, *path);
        if (!mode) return std::nullopt;
        observe(slot, current, *path);
        VirtualScreen screen;
        screen.slot = slot;
        screen.deviceName = sourceName(current.paths[*path]);
        screen.rect = rectOf(*mode);
        screen.width = static_cast<int>(mode->width);
        screen.height = static_cast<int>(mode->height);
        screen.refreshHz = refreshOf(current.paths[*path]);
        return screen;
    }

    // One SetDisplayConfig: `others` as they are plus the screen at its place and mode.
    static LONG apply(const Topology& current, const Topology& others, const ScreenTarget& target, int width,
                      int height, int hz, std::optional<POINT> wanted) {
        std::vector<DISPLAYCONFIG_PATH_INFO> allPaths;
        std::vector<DISPLAYCONFIG_MODE_INFO> allModes;
        LONG result = display::queryConfig(QDC_ALL_PATHS, allPaths, allModes);
        if (result != ERROR_SUCCESS) return result;
        const auto free = [&others](const DISPLAYCONFIG_PATH_INFO& p) {
            return std::none_of(others.paths.begin(), others.paths.end(), [&p](const DISPLAYCONFIG_PATH_INFO& o) {
                return sameLuid(o.sourceInfo.adapterId, p.sourceInfo.adapterId) && o.sourceInfo.id == p.sourceInfo.id;
            });
        };
        // The source it has, unless it shares that with another monitor (a duplicate); else a free one.
        const auto active = activePath(current, target);
        DISPLAYCONFIG_PATH_INFO path{};
        if (active && free(current.paths[*active])) {
            path = current.paths[*active];
        } else {
            const auto usable = std::find_if(allPaths.begin(), allPaths.end(), [&](const DISPLAYCONFIG_PATH_INFO& p) {
                return isTarget(p, target) && free(p);
            });
            if (usable == allPaths.end()) return ERROR_NOT_FOUND;
            path = *usable;
        }
        path.flags = DISPLAYCONFIG_PATH_ACTIVE;
        path.targetInfo.rotation = DISPLAYCONFIG_ROTATION_IDENTITY;
        path.targetInfo.scaling = DISPLAYCONFIG_SCALING_PREFERRED;
        // Windows picks the target mode for this rate.
        path.targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
        path.targetInfo.refreshRate = {static_cast<UINT32>(hz), 1};
        path.targetInfo.scanLineOrdering = DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE;

        DISPLAYCONFIG_MODE_INFO source{};
        source.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE;
        source.id = path.sourceInfo.id;
        source.adapterId = path.sourceInfo.adapterId;
        source.sourceMode.width = static_cast<UINT32>(width);
        source.sourceMode.height = static_cast<UINT32>(height);
        source.sourceMode.pixelFormat = DISPLAYCONFIG_PIXELFORMAT_32BPP;
        const RECT place = placeScreen(rectsOf(others), width, height, wanted);
        source.sourceMode.position = {place.left, place.top};
        path.sourceInfo.modeInfoIdx = 0;

        Topology screen;
        screen.paths = {path};
        screen.modes = {source};
        screen.devicePaths = {L""};
        return display::applyTopology(display::mergeTopologies(others, screen), false);
    }

    // Brings the screen to the mode and the other monitors back to `others`, and keeps at it until both
    // have held for a moment: Windows does its own arranging shortly after a monitor arrives.
    bool arrange(int slot, const ScreenTarget& target, const Topology& wantedOthers, int width, int height, int hz,
                 bool arrived, std::string* err) {
        Topology others = wantedOthers;
        Topology current;
        if (arrived) {
            const std::uint64_t deadline = qpcNowUs() + 700'000;
            while (query(current) && !activePath(current, target) && qpcNowUs() < deadline) Sleep(20);
        }
        // A rate above 60 Hz that cannot be had is not waited for: 60 Hz, and the screen stays.
        const auto fallBack = [&](const char* why) {
            log::info("virtual display: {}x{} at {} Hz {}, using 60 Hz", width, height, hz, why);
            hz = 60;
        };
        if (hz > 60 && usableRefresh(hz, !queryDriverStatus().updateAvailable, std::nullopt) != hz) {
            fallBack("needs a newer screen component");
        }
        bool listChecked = false;
        std::uint64_t highSince = 0; // first attempt above 60 Hz
        std::optional<POINT> wanted;
        if (const auto known = options_.positions.find(slot); known != options_.positions.end()) {
            wanted = known->second;
        }
        if (!query(current, err)) return false;
        // A screen that stays keeps the place the user gave it.
        if (const auto path = activePath(current, target); path && !arrived) {
            if (const auto* mode = display::sourceModeOf(current, *path)) {
                wanted = POINT{mode->position.x, mode->position.y};
            }
        }
        std::uint64_t deadline = qpcNowUs() + 3'000'000;
        int changes = 0; // of the monitors to keep
        std::uint64_t stableSince = 0;
        LONG applied = ERROR_SUCCESS;
        bool placed = false;
        for (;;) {
            if (!query(current, err)) return false;
            // A dead screen or an unplugged monitor is not held on to; each such change gets its own time.
            Topology standing = display::layoutToKeep(others, current, display::availableTargets(), held_, slot);
            if (standing.paths.size() != others.paths.size() && ++changes <= 4) deadline = qpcNowUs() + 3'000'000;
            others = std::move(standing);
            const auto path = activePath(current, target);
            const auto* mode = path ? display::sourceModeOf(current, *path) : nullptr;
            if (hz > 60 && path && !listChecked) {
                if (const auto listed = modeListed(sourceName(current.paths[*path]), width, height, hz)) {
                    listChecked = true;
                    if (usableRefresh(hz, true, listed) != hz) fallBack("is not among the screen's modes");
                }
            }
            // Refused all the same (the list is not the last word): 60 Hz, with time of its own.
            if (hz > 60 && highSince && qpcNowUs() - highSince >= 800'000 &&
                !(mode && mode->width == static_cast<UINT32>(width) &&
                  mode->height == static_cast<UINT32>(height) && refreshOf(current.paths[*path]) == hz)) {
                fallBack("was not accepted");
                deadline = qpcNowUs() + 3'000'000;
            }
            const bool right = mode && mode->width == static_cast<UINT32>(width) &&
                               mode->height == static_cast<UINT32>(height) && refreshOf(current.paths[*path]) == hz &&
                               display::sameArrangement(without(current, target), others) &&
                               // Once: where the user wants it, not where Windows put it.
                               (placed || !arrived);
            const std::uint64_t now = qpcNowUs();
            if (right) {
                if (!stableSince) stableSince = now;
                if (now - stableSince >= (arrived ? 300'000u : 0u)) return true;
            } else {
                stableSince = 0;
                if (now >= deadline) break;
                if (hz > 60 && !highSince) highSince = now;
                applied = apply(current, others, target, width, height, hz, wanted);
                if (applied == ERROR_SUCCESS) placed = true;
            }
            Sleep(50);
        }
        if (applied != ERROR_SUCCESS) {
            for (const auto& p : others.paths) {
                const auto& t = p.targetInfo;
                log::warn("virtual display: kept path: adapter {} target {} available {}", t.adapterId.LowPart, t.id,
                          t.targetAvailable);
            }
            return fail(err, narrow(display::errorText(L"SetDisplayConfig", static_cast<DWORD>(applied))));
        }
        return fail(err, "Windows did not accept " + std::to_string(width) + "x" + std::to_string(height));
    }

    void removeLocked(int slot) {
        if (!held_.count(slot)) return;
        const auto target = targetOf(slot);
        Topology current;
        Topology others;
        if (target && query(current)) {
            if (const auto path = activePath(current, *target)) observe(slot, current, *path);
            others = without(current, *target);
        }
        held_.erase(slot);
        client_.request(Command::Remove, static_cast<std::uint32_t>(slot));
        closeWhenUnused();
        if (!target) return;
        const std::uint64_t deadline = qpcNowUs() + 3'000'000;
        while (targetOf(slot) && qpcNowUs() < deadline) Sleep(20);
        // The other monitors are to be where they were.
        Topology after;
        if (others.paths.empty() || !query(after)) return;
        others = display::layoutToKeep(others, after, display::availableTargets(), held_, slot);
        if (others.paths.empty() || display::sameArrangement(after, others)) return;
        display::normalizePrimary(others); // the removed screen may have been the primary one
        const LONG applied = display::applyTopology(others, false);
        if (applied != ERROR_SUCCESS) {
            log::warn("virtual display: {}",
                      narrow(display::errorText(L"SetDisplayConfig", static_cast<DWORD>(applied))));
        }
    }

    std::mutex mutex_;
    VirtualDisplayOptions options_;
    screens::ScreenClient client_;
    std::set<int> held_; // the slots whose device this backend had created
};

} // namespace

std::unique_ptr<IVirtualDisplayBackend> createVddBackend(VirtualDisplayOptions options) {
    return std::make_unique<VddBackend>(std::move(options));
}

} // namespace ed::host
