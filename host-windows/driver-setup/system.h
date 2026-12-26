// SPDX-License-Identifier: GPL-3.0-only
// Everything of wifidisplay-driver-setup that needs the system; only the functions marked "changes" modify it.
#pragma once

#include <string>
#include <vector>

#include "core.h"
#include "devices.h"

namespace ed::driver_setup {

using display::errorText;
using display::queryActiveTopology;

// DXGI descriptions of the hardware adapters.
std::vector<std::wstring> adapterNames();
bool isElevated();
std::wstring executableDirectory();
std::wstring configDirectory(); // %ProgramData%\ExtendedDisplay\vdd

// Authenticode signature of the catalog; no UI, no revocation check, no network.
bool verifySignature(const std::wstring& file, std::wstring& error);

std::wstring readFileUtf8AsWide(const std::wstring& path); // empty when unreadable

// changes: creates/locks down the folder and writes vdd_settings.xml.
bool writeSettings(const std::string& xml, std::wstring& error);
// changes: deletes vdd_settings.xml and then the two folders if they are empty.
void removeSettings();

// changes
bool writeVddPath(std::wstring& error);
bool writeMarkerString(const wchar_t* name, const std::wstring& value, std::wstring& error);
bool writeMarkerDword(const wchar_t* name, DWORD value, std::wstring& error);
void removeRegistry(); // the marker values, and VDDPATH only when it names our folder

// changes: puts the package into the driver store; `published` is its name there ("oemNN.inf").
bool stagePackage(const std::wstring& infPath, std::wstring& published, std::wstring& error);
// changes: removes every device of that kind (see devices.h; nothing else).
bool removeDevices(DeviceKind kind, bool& rebootRequired, std::wstring& error);
// changes: deletes a published package from the driver store; refuses anything that is not this driver's.
bool removeDriverPackage(const std::wstring& infName, std::wstring& error);

// ---- the screen service ----

// The installed exe has this build's content.
bool installedServiceIsCurrent();
// Image path, start type and account are what configureService() sets.
bool serviceIsConfigured();
// The exe next to the installer is the one this installer was built with; keeps `lock` open on it.
bool verifyServiceSource(const std::wstring& path, HANDLE& lock, std::wstring& error);
// changes: stops it and waits; true when it is not running (or does not exist).
bool stopService(std::wstring& error);
// changes: copies the exe to %ProgramFiles%\ExtendedDisplay and verifies the copy.
bool copyService(const std::wstring& source, std::wstring& error);
// changes: creates or corrects the service and its permissions.
bool configureService(std::wstring& error);
// changes: deletes the program of 0.2.10 and before, once the service no longer runs it; best effort.
void removeOldServiceFile();
// changes: stops and deletes the service and its program, under the old name too.
bool removeService(std::wstring& error);
// Creates a screen through the service, waits for its monitor and removes it again. True also when another
// client owns the screens (`message` says so).
bool verifyScreen(std::wstring& message);

// ---- display arrangement ----

// Connected VDD monitors, in the desktop or not.
size_t connectedVirtualMonitors();
// changes: keeps the physical monitors as in `before` until that has held for 3 s; virtual screens stay as
// they are. Returns false when it cannot.
bool restoreTopology(const Topology& before, std::wstring& error);

} // namespace ed::driver_setup
