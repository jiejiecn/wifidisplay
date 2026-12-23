// SPDX-License-Identifier: GPL-3.0-only
#include "ed/host/display_topology.h"

#include <cfgmgr32.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>

namespace ed::display {
namespace {

bool sameRational(const DISPLAYCONFIG_RATIONAL& a, const DISPLAYCONFIG_RATIONAL& b) {
    return static_cast<UINT64>(a.Numerator) * b.Denominator == static_cast<UINT64>(b.Numerator) * a.Denominator;
}

bool sameLuid(const LUID& a, const LUID& b) { return a.LowPart == b.LowPart && a.HighPart == b.HighPart; }

const DISPLAYCONFIG_MODE_INFO* modeAt(const Topology& t, UINT32 index) {
    return index < t.modes.size() ? &t.modes[index] : nullptr;
}

bool samePath(const Topology& ta, const DISPLAYCONFIG_PATH_INFO& a, const Topology& tb,
              const DISPLAYCONFIG_PATH_INFO& b) {
    if (a.sourceInfo.id != b.sourceInfo.id || a.targetInfo.rotation != b.targetInfo.rotation ||
        a.targetInfo.scaling != b.targetInfo.scaling ||
        !sameRational(a.targetInfo.refreshRate, b.targetInfo.refreshRate)) {
        return false;
    }
    const auto* sa = modeAt(ta, a.sourceInfo.modeInfoIdx);
    const auto* sb = modeAt(tb, b.sourceInfo.modeInfoIdx);
    if (!sa != !sb) return false;
    if (sa) {
        const auto& x = sa->sourceMode;
        const auto& y = sb->sourceMode;
        if (x.width != y.width || x.height != y.height || x.pixelFormat != y.pixelFormat ||
            x.position.x != y.position.x || x.position.y != y.position.y) {
            return false;
        }
    }
    const auto* va = modeAt(ta, a.targetInfo.modeInfoIdx);
    const auto* vb = modeAt(tb, b.targetInfo.modeInfoIdx);
    if (!va != !vb) return false;
    if (va) {
        const auto& x = va->targetMode.targetVideoSignalInfo;
        const auto& y = vb->targetMode.targetVideoSignalInfo;
        if (x.activeSize.cx != y.activeSize.cx || x.activeSize.cy != y.activeSize.cy ||
            !sameRational(x.vSyncFreq, y.vSyncFreq)) {
            return false;
        }
    }
    return true;
}

std::vector<bool> virtualFlags(const Topology& topology, bool isVirtual) {
    std::vector<bool> keep(topology.paths.size());
    for (size_t i = 0; i < keep.size(); ++i) {
        const bool v = i < topology.devicePaths.size() && isVirtualMonitorPath(topology.devicePaths[i]);
        keep[i] = v == isVirtual;
    }
    return keep;
}

} // namespace

bool isVirtualMonitorPath(std::wstring_view monitorDevicePath) {
    std::wstring upper(monitorDevicePath);
    for (wchar_t& c : upper) c = static_cast<wchar_t>(std::towupper(c));
    return upper.find(L"MTT1337") != std::wstring::npos;
}

size_t virtualPathCount(const Topology& topology) {
    return static_cast<size_t>(std::count_if(topology.devicePaths.begin(), topology.devicePaths.end(),
                                             [](const std::wstring& p) { return isVirtualMonitorPath(p); }));
}

Topology selectPaths(const Topology& topology, const std::vector<bool>& keep) {
    Topology out;
    std::vector<UINT32> remap(topology.modes.size(), DISPLAYCONFIG_PATH_MODE_IDX_INVALID);
    auto mode = [&](UINT32 index) -> UINT32 {
        if (index >= topology.modes.size()) return DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
        if (remap[index] == DISPLAYCONFIG_PATH_MODE_IDX_INVALID) {
            remap[index] = static_cast<UINT32>(out.modes.size());
            out.modes.push_back(topology.modes[index]);
        }
        return remap[index];
    };
    for (size_t i = 0; i < topology.paths.size() && i < keep.size(); ++i) {
        if (!keep[i]) continue;
        DISPLAYCONFIG_PATH_INFO path = topology.paths[i];
        path.sourceInfo.modeInfoIdx = mode(path.sourceInfo.modeInfoIdx);
        path.targetInfo.modeInfoIdx = mode(path.targetInfo.modeInfoIdx);
        out.paths.push_back(path);
        out.devicePaths.push_back(i < topology.devicePaths.size() ? topology.devicePaths[i] : std::wstring());
    }
    return out;
}

Topology withoutVirtualMonitors(const Topology& topology) {
    return selectPaths(topology, virtualFlags(topology, false));
}

Topology onlyVirtualMonitors(const Topology& topology) { return selectPaths(topology, virtualFlags(topology, true)); }

Topology mergeTopologies(const Topology& base, const Topology& extra) {
    Topology out = base;
    const auto offset = static_cast<UINT32>(out.modes.size());
    const auto shift = [offset, &extra](UINT32 index) {
        return index < extra.modes.size() ? index + offset : DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
    };
    for (DISPLAYCONFIG_PATH_INFO path : extra.paths) {
        path.sourceInfo.modeInfoIdx = shift(path.sourceInfo.modeInfoIdx);
        path.targetInfo.modeInfoIdx = shift(path.targetInfo.modeInfoIdx);
        out.paths.push_back(path);
    }
    out.modes.insert(out.modes.end(), extra.modes.begin(), extra.modes.end());
    out.devicePaths.insert(out.devicePaths.end(), extra.devicePaths.begin(), extra.devicePaths.end());
    return out;
}

bool sameArrangement(const Topology& a, const Topology& b) {
    if (a.paths.size() != b.paths.size()) return false;
    for (const auto& pa : a.paths) {
        const auto match = std::find_if(b.paths.begin(), b.paths.end(), [&pa](const DISPLAYCONFIG_PATH_INFO& pb) {
            return sameLuid(pa.targetInfo.adapterId, pb.targetInfo.adapterId) && pa.targetInfo.id == pb.targetInfo.id;
        });
        if (match == b.paths.end() || !samePath(a, pa, b, *match)) return false;
    }
    return true;
}

const DISPLAYCONFIG_SOURCE_MODE* sourceModeOf(const Topology& topology, size_t path) {
    if (path >= topology.paths.size()) return nullptr;
    const UINT32 index = topology.paths[path].sourceInfo.modeInfoIdx;
    return index < topology.modes.size() ? &topology.modes[index].sourceMode : nullptr;
}

DISPLAYCONFIG_SOURCE_MODE* sourceModeOf(Topology& topology, size_t path) {
    return const_cast<DISPLAYCONFIG_SOURCE_MODE*>(sourceModeOf(static_cast<const Topology&>(topology), path));
}

void normalizePrimary(Topology& topology) {
    const DISPLAYCONFIG_SOURCE_MODE* first = nullptr;
    for (size_t i = 0; i < topology.paths.size(); ++i) {
        const auto* mode = sourceModeOf(topology, i);
        if (!mode) continue;
        if (mode->position.x == 0 && mode->position.y == 0) return;
        if (!first) first = mode;
    }
    if (!first) return;
    const POINTL origin = first->position;
    for (auto& mode : topology.modes) {
        if (mode.infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) continue;
        mode.sourceMode.position.x -= origin.x;
        mode.sourceMode.position.y -= origin.y;
    }
}

Topology layoutToKeep(const Topology& wanted, const Topology& current, const std::vector<AvailableTarget>& available,
                      const std::set<int>& held, int slot) {
    const auto standing = [&](const Topology& t) {
        std::vector<bool> keep(t.paths.size());
        for (size_t i = 0; i < keep.size(); ++i) {
            const auto& target = t.paths[i].targetInfo;
            const auto found = std::find_if(available.begin(), available.end(), [&target](const AvailableTarget& a) {
                return sameLuid(a.adapter, target.adapterId) && a.targetId == target.id;
            });
            keep[i] = found != available.end() &&
                      (!found->slot || (*found->slot != slot && held.count(*found->slot) != 0));
        }
        return selectPaths(t, keep);
    };
    Topology kept = standing(wanted);
    if (kept.paths.size() == wanted.paths.size()) return kept;
    Topology now = standing(current);
    const bool complete = std::all_of(kept.paths.begin(), kept.paths.end(), [&now](const DISPLAYCONFIG_PATH_INFO& k) {
        return std::any_of(now.paths.begin(), now.paths.end(), [&k](const DISPLAYCONFIG_PATH_INFO& p) {
            return sameLuid(p.targetInfo.adapterId, k.targetInfo.adapterId) && p.targetInfo.id == k.targetInfo.id;
        });
    });
    Topology result = complete ? std::move(now) : std::move(kept);
    normalizePrimary(result); // the one that went may have been the primary monitor
    return result;
}

std::wstring instanceIdOfDevicePath(std::wstring_view path) {
    constexpr std::wstring_view kPrefix = L"\\\\?\\";
    const size_t guid = path.rfind(L"#{");
    if (!path.starts_with(kPrefix) || guid == std::wstring_view::npos || guid <= kPrefix.size()) return {};
    std::wstring id(path.substr(kPrefix.size(), guid - kPrefix.size()));
    std::replace(id.begin(), id.end(), L'#', L'\\');
    return id;
}

std::optional<int> screenSlotOfInstanceId(std::wstring_view id) {
    constexpr std::wstring_view kStem = L"SWD\\ExtendedDisplay\\Screen";
    if (id.size() != kStem.size() + 1 ||
        CompareStringOrdinal(id.data(), static_cast<int>(kStem.size()), kStem.data(), static_cast<int>(kStem.size()),
                             TRUE) != CSTR_EQUAL) {
        return std::nullopt;
    }
    const wchar_t digit = id.back();
    if (digit != L'1' && digit != L'2') return std::nullopt;
    return digit - L'1';
}

MonitorKind classifyMonitor(const std::optional<std::wstring_view>& devicePath, const MonitorDevice& device) {
    if (!devicePath) return MonitorKind::Departing;
    if (!isVirtualMonitorPath(*devicePath)) return MonitorKind::Normal;
    if (device.slot) return MonitorKind::Screen;
    // Another program's virtual monitor stays; one whose device is gone is on its way out.
    return device.present ? MonitorKind::Normal : MonitorKind::Departing;
}

MonitorDevice findMonitorDevice(std::wstring_view monitorDevicePath) {
    MonitorDevice device;
    std::wstring id = instanceIdOfDevicePath(monitorDevicePath);
    DEVINST node = 0;
    if (id.empty() || CM_Locate_DevNodeW(&node, id.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return device;
    for (int level = 0; level < 3 && !device.slot; ++level) {
        DEVINST parent = 0;
        wchar_t name[MAX_DEVICE_ID_LEN + 1]{};
        if (CM_Get_Parent(&parent, node, 0) != CR_SUCCESS ||
            CM_Get_Device_IDW(parent, name, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS) {
            break;
        }
        device.present = true;
        device.slot = screenSlotOfInstanceId(name);
        node = parent;
    }
    return device;
}

MonitorKind monitorKind(const DISPLAYCONFIG_PATH_INFO& path, std::optional<int>* slot) {
    DISPLAYCONFIG_TARGET_DEVICE_NAME name;
    std::optional<std::wstring_view> devicePath;
    MonitorDevice device;
    if (queryTargetName(path.targetInfo.adapterId, path.targetInfo.id, name)) {
        devicePath = name.monitorDevicePath;
        if (isVirtualMonitorPath(*devicePath)) device = findMonitorDevice(*devicePath);
    }
    if (slot) *slot = device.slot;
    return classifyMonitor(devicePath, device);
}

std::optional<int> screenSlotOfMonitor(std::wstring_view monitorDevicePath) {
    if (!isVirtualMonitorPath(monitorDevicePath)) return std::nullopt;
    return findMonitorDevice(monitorDevicePath).slot;
}

std::vector<ScreenTarget> screenTargets(const std::vector<DISPLAYCONFIG_PATH_INFO>& allPaths) {
    std::vector<ScreenTarget> targets;
    std::vector<std::pair<LUID, UINT32>> seen;
    for (const auto& path : allPaths) {
        const auto& t = path.targetInfo;
        const bool known = std::any_of(seen.begin(), seen.end(), [&t](const auto& s) {
            return sameLuid(s.first, t.adapterId) && s.second == t.id;
        });
        if (known || !t.targetAvailable) continue;
        seen.emplace_back(t.adapterId, t.id);
        DISPLAYCONFIG_TARGET_DEVICE_NAME name;
        if (!queryTargetName(t.adapterId, t.id, name)) continue;
        if (const auto slot = screenSlotOfMonitor(name.monitorDevicePath)) {
            targets.push_back({t.adapterId, t.id, *slot});
        }
    }
    return targets;
}

std::vector<ScreenTarget> screenTargets() {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    if (queryConfig(QDC_ALL_PATHS, paths, modes) != ERROR_SUCCESS) return {};
    return screenTargets(paths);
}

std::vector<AvailableTarget> availableTargets() {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    std::vector<AvailableTarget> targets;
    if (queryConfig(QDC_ALL_PATHS, paths, modes) != ERROR_SUCCESS) return targets;
    std::vector<std::pair<LUID, UINT32>> seen;
    for (const auto& path : paths) {
        const auto& t = path.targetInfo;
        const bool known = std::any_of(seen.begin(), seen.end(), [&t](const auto& s) {
            return sameLuid(s.first, t.adapterId) && s.second == t.id;
        });
        if (known || !t.targetAvailable) continue;
        seen.emplace_back(t.adapterId, t.id);
        std::optional<int> slot;
        if (monitorKind(path, &slot) != MonitorKind::Departing) targets.push_back({t.adapterId, t.id, slot});
    }
    return targets;
}

std::wstring errorText(const wchar_t* what, DWORD error) {
    wchar_t code[32];
    swprintf_s(code, L"0x%08lX", error);
    wchar_t text[256]{};
    DWORD length = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0, text,
                                  255, nullptr);
    while (length > 0 && text[length - 1] <= L' ') text[--length] = L'\0';
    return std::wstring(what) + L": error " + code + (length ? L" " : L"") + text;
}

LONG queryConfig(UINT32 flags, std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
                 std::vector<DISPLAYCONFIG_MODE_INFO>& modes) {
    LONG result = ERROR_INSUFFICIENT_BUFFER;
    for (int attempt = 0; attempt < 5 && result == ERROR_INSUFFICIENT_BUFFER; ++attempt) {
        UINT32 pathCount = 0;
        UINT32 modeCount = 0;
        result = GetDisplayConfigBufferSizes(flags, &pathCount, &modeCount);
        if (result != ERROR_SUCCESS) return result;
        paths.resize(pathCount);
        modes.resize(modeCount);
        result = QueryDisplayConfig(flags, &pathCount, paths.data(), &modeCount, modes.data(), nullptr);
        paths.resize(pathCount);
        modes.resize(modeCount);
    }
    return result;
}

bool queryTargetName(const LUID& adapter, UINT32 targetId, DISPLAYCONFIG_TARGET_DEVICE_NAME& name) {
    name = {};
    name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
    name.header.size = sizeof(name);
    name.header.adapterId = adapter;
    name.header.id = targetId;
    return DisplayConfigGetDeviceInfo(&name.header) == ERROR_SUCCESS;
}

bool queryActiveTopology(Topology& out, std::wstring& error) {
    const LONG result = queryConfig(QDC_ONLY_ACTIVE_PATHS, out.paths, out.modes);
    if (result != ERROR_SUCCESS) {
        error = errorText(L"QueryDisplayConfig", static_cast<DWORD>(result));
        return false;
    }
    out.devicePaths.clear();
    for (const auto& path : out.paths) {
        DISPLAYCONFIG_TARGET_DEVICE_NAME name;
        const bool ok = queryTargetName(path.targetInfo.adapterId, path.targetInfo.id, name);
        out.devicePaths.push_back(ok ? name.monitorDevicePath : L"");
    }
    return true;
}

LONG applyTopology(Topology topology, bool saveToDatabase) {
    UINT32 flags = SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES;
    if (saveToDatabase) flags |= SDC_SAVE_TO_DATABASE;
    return SetDisplayConfig(static_cast<UINT32>(topology.paths.size()), topology.paths.data(),
                            static_cast<UINT32>(topology.modes.size()), topology.modes.data(), flags);
}

} // namespace ed::display
