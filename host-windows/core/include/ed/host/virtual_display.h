// SPDX-License-Identifier: GPL-3.0-only
// Virtual screens of the installed VDD driver (docs/02-architecture.md section 3.3, ADR-001). A screen is a
// software device that the service ExtendedDisplayScreens creates for as long as this backend is connected
// to it: without a connected display Windows knows no virtual screen. No elevation. Positions and sizes are
// physical pixels.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ed/host/platform_types.h"

namespace ed::host {

struct VirtualScreen {
    int slot = 0;
    std::wstring deviceName; // "\\.\DISPLAYn" for DXGI; changes when the driver restarts, do not store it
    RECT rect{};
    int width = 0, height = 0, refreshHz = 0;
};

struct MonitorInfo {
    std::wstring name;       // friendly name, may be empty (built-in panels)
    std::wstring deviceName; // "\\.\DISPLAYn"
    RECT rect{};
    bool primary = false;
    int virtualSlot = -1;    // -1: a physical monitor
};

// Thread safe. The service serves one process at a time: in any other, add() fails. A backend only ever
// changes or removes the screens it created itself; destroying it removes them.
// A virtual screen's refresh rate follows the frame rate: 75 Hz for 75 frames, otherwise 60 Hz.
constexpr int refreshFor(int fps) { return fps == 75 ? 75 : 60; }

// The rate to ask Windows for. Above 60 Hz only when the installed component has such modes and Windows
// does not leave this one out of the screen's list (`listed` empty: not known).
inline int usableRefresh(int wanted, bool componentHasMode, std::optional<bool> listed) {
    return wanted <= 60 || (componentHasMode && listed.value_or(true)) ? wanted : 60;
}

struct IVirtualDisplayBackend {
    virtual ~IVirtualDisplayBackend() = default;
    virtual int slots() = 0; // 0: not installed or not usable; asking starts nothing
    // Creates the slot's screen if it is not there, takes it into the desktop (or changes its mode) and
    // returns it once DXGI lists the output.
    virtual std::optional<VirtualScreen> add(int slot, int width, int height, int refreshHz, std::string* err) = 0;
    virtual bool setMode(int slot, int width, int height, int refreshHz, std::string* err) = 0;
    virtual void remove(int slot) = 0; // the screen is gone afterwards, not only out of the desktop
    virtual void removeAll() = 0;
    virtual std::optional<VirtualScreen> find(int slot) = 0; // empty when not in the desktop
    virtual std::vector<MonitorInfo> monitors() = 0;         // every active monitor, for the arrangement page
};

// Where the user last had each screen. The backend keeps this in memory; the caller persists it.
struct VirtualDisplayOptions {
    std::map<int, POINT> positions; // by slot, from the last run
    // A screen was seen at a new place. Called with the backend locked: do not call back into it.
    std::function<void(int slot, POINT position)> positionChanged;
};

#ifdef _WIN32
std::unique_ptr<IVirtualDisplayBackend> createVddBackend(VirtualDisplayOptions options = {});
#else
std::unique_ptr<IVirtualDisplayBackend> createCgVirtualBackend(VirtualDisplayOptions options = {});
// The program is ending and the main thread is about to block: a change in progress stops waiting and fails,
// and no new one starts. Called on the main thread it runs the run loop until the change has returned, which
// needs it. For every backend, not to be undone.
void endVirtualDisplayWaits();
#endif

} // namespace ed::host
