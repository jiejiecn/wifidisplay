// SPDX-License-Identifier: GPL-3.0-only
// State of the virtual screen component: the driver package in the driver store plus the service that
// creates the screens (ADR-001). Read-only, cheap, works without elevation and starts nothing.
// Link ed::driver_setup_core.
#pragma once

#include <string>

namespace ed::host {

enum class DriverState {
    NotInstalled, // never installed by this software
    Installed,    // package and service are there and usable
    UpdateNeeded, // installed by another version of this software
    Broken        // installed, but the service is missing or disabled, or the package is missing: 修复
};

struct DriverStatus {
    DriverState state = DriverState::NotInstalled;
    std::wstring version;       // driver version the installation recorded; empty when none
    bool installedByUs = false; // HKLM\SOFTWARE\ExtendedDisplay\DriverInstalledByUs
    // Installed and usable, but from before 0.2.2: no 75 Hz modes until `install` runs again.
    bool updateAvailable = false;
    bool serviceRunning = false;
};

DriverStatus queryDriverStatus();

// "notInstalled", "installed", "updateNeeded", "broken"
const char* driverStateName(DriverState state);

} // namespace ed::host
