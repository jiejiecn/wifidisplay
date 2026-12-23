// SPDX-License-Identifier: GPL-3.0-only
// What of the component is on this machine (read-only). Part of ed_driver_setup_core.
#pragma once

#include <windows.h>
#include <setupapi.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "core.h"

namespace ed::driver_setup {

struct VddDevice {
    std::wstring instanceId;
    std::wstring version;
    std::wstring infName; // published name of its driver package, e.g. "oem12.inf"
    ULONG problem = 0;    // CM_PROB_*
    bool present = false;
};

enum class DeviceKind {
    Root,   // hardware id exactly Root\MttVDD: the permanent device of the old design
    Screen  // instance id SWD\ExtendedDisplay\*: made by the screen service
};

// Calls `fn` for every device of that kind and no other, present or not. Returns a Win32 error.
DWORD forEachDevice(DeviceKind kind, const std::function<void(HDEVINFO, SP_DEVINFO_DATA&)>& fn);
DWORD listDevices(DeviceKind kind, std::vector<VddDevice>& out);

// The published driver packages ("oemNN.inf") of the devices; never one that ships with Windows.
std::vector<std::wstring> oemPackages(const std::vector<VddDevice>& devices);

// HKLM\<key>, 64-bit view.
std::optional<std::wstring> readRegistryString(const wchar_t* key, const wchar_t* value);
std::optional<DWORD> readRegistryDword(const wchar_t* key, const wchar_t* value);
bool hasInstallMarker();

std::wstring serviceDirectory(); // %ProgramFiles%\ExtendedDisplay
// The first 64 KiB of %SystemRoot%\INF\<name>; empty for anything but an "oemNN.inf".
std::string readPublishedInf(const std::wstring& name);
// The published INF is the INF of this build's package, byte for byte.
bool isCurrentPackage(const std::wstring& publishedName);
InstallFacts queryInstallFacts();
bool serviceRunning();

} // namespace ed::driver_setup
