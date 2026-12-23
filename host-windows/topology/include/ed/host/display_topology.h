// SPDX-License-Identifier: GPL-3.0-only
// The active display paths as the CCD API (QueryDisplayConfig / SetDisplayConfig) describes them, and the
// operations on them that the driver installer and the virtual display backend share. Needs no elevation.
#pragma once

#include <windows.h>

#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ed::display {

struct Topology {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    std::vector<std::wstring> devicePaths; // monitorDevicePath of each path's target
};

// ---- pure ----

bool isVirtualMonitorPath(std::wstring_view monitorDevicePath); // contains MTT1337
size_t virtualPathCount(const Topology& topology);
// The paths whose index is flagged in `keep`; mode entries are compacted and mode indices rewritten.
// Modes that no kept path refers to are dropped.
Topology selectPaths(const Topology& topology, const std::vector<bool>& keep);
Topology withoutVirtualMonitors(const Topology& topology);
Topology onlyVirtualMonitors(const Topology& topology);
// The paths of both, `extra` after `base`.
Topology mergeTopologies(const Topology& base, const Topology& extra);
// Same set of paths with the same positions, sizes, rotation, scaling and refresh rates.
bool sameArrangement(const Topology& a, const Topology& b);
// Windows wants the primary monitor at (0,0): when none is there, moves everything so that the first
// path's monitor is.
void normalizePrimary(Topology& topology);
// The source mode (desktop position and size) of a path; null when it has none.
const DISPLAYCONFIG_SOURCE_MODE* sourceModeOf(const Topology& topology, size_t path);
DISPLAYCONFIG_SOURCE_MODE* sourceModeOf(Topology& topology, size_t path);

// The device instance of a monitor: "\\\\?\\DISPLAY#MTT1337#1&..&UID256#{guid}" -> "DISPLAY\\MTT1337\\1&..&UID256".
// Empty when the path is not of that form.
std::wstring instanceIdOfDevicePath(std::wstring_view monitorDevicePath);
// The slot of the screen device "SWD\\ExtendedDisplay\\Screen<slot + 1>", which the screen service creates.
std::optional<int> screenSlotOfInstanceId(std::wstring_view instanceId);

// What the device tree says about a monitor.
struct MonitorDevice {
    bool present = false;    // its device and the device it hangs on can still be found
    std::optional<int> slot; // of our screen device it hangs on
};

enum class MonitorKind {
    Normal,   // a physical monitor, or a virtual one that another program made
    Screen,   // one of our virtual screens
    Departing // being removed: not to be shown, and no arrangement is to hold on to it
};

// `devicePath` is the target's monitorDevicePath, empty optional when the name can no longer be queried.
MonitorKind classifyMonitor(const std::optional<std::wstring_view>& devicePath, const MonitorDevice& device);

// A target that has a monitor right now, and the slot when it is one of our screens.
struct AvailableTarget {
    LUID adapter{};
    UINT32 targetId = 0;
    std::optional<int> slot;
};

// The monitors a change of the screen of `slot` has to leave as they are. `wanted` is the arrangement from
// before, `current` the desktop now, `held` the slots whose screens the caller has. A path stands when its
// target is available and it is neither the screen being arranged nor a screen the caller does not hold (a
// dead one). All of `wanted` standing: that. Something of it gone (a screen died, a monitor was unplugged):
// Windows has rearranged by itself, so the standing paths of `current` - unless those lack one that still
// stands, then the rest of `wanted`. A single SetDisplayConfig with a path of a gone adapter fails with 87.
Topology layoutToKeep(const Topology& wanted, const Topology& current, const std::vector<AvailableTarget>& available,
                      const std::set<int>& held, int slot);

// ---- system ----

// Every target with a monitor that is not on its way out, of QDC_ALL_PATHS.
std::vector<AvailableTarget> availableTargets();

MonitorDevice findMonitorDevice(std::wstring_view monitorDevicePath);
// The kind of the monitor of a path's target, and its slot when it is one of our screens.
MonitorKind monitorKind(const DISPLAYCONFIG_PATH_INFO& path, std::optional<int>* slot = nullptr);
// The slot of the screen device that the monitor hangs on; empty for every other monitor.
std::optional<int> screenSlotOfMonitor(std::wstring_view monitorDevicePath);
// Connected VDD monitors of our screen devices, in the desktop or not: one entry per target.
struct ScreenTarget {
    LUID adapter{};
    UINT32 targetId = 0;
    int slot = 0;
};
std::vector<ScreenTarget> screenTargets(const std::vector<DISPLAYCONFIG_PATH_INFO>& allPaths); // of QDC_ALL_PATHS
std::vector<ScreenTarget> screenTargets();

std::wstring errorText(const wchar_t* what, DWORD error);
// QueryDisplayConfig with `flags`; returns a Win32 error.
LONG queryConfig(UINT32 flags, std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
                 std::vector<DISPLAYCONFIG_MODE_INFO>& modes);
bool queryTargetName(const LUID& adapter, UINT32 targetId, DISPLAYCONFIG_TARGET_DEVICE_NAME& name);
bool queryActiveTopology(Topology& out, std::wstring& error);
// Applies the supplied arrangement. `saveToDatabase`: Windows restores it by itself from then on.
LONG applyTopology(Topology topology, bool saveToDatabase);

} // namespace ed::display
