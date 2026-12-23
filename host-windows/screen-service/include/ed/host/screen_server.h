// SPDX-License-Identifier: GPL-3.0-only
// The pipe server of the service: who owns the screens, when they go and when the service ends. The devices
// come from a factory, so that all of this can be tested without elevation.
#pragma once

#include <windows.h>

#include <functional>
#include <memory>
#include <string>

#include "ed/host/screen_protocol.h"

namespace ed::screens {

struct ScreenDevice {
    virtual ~ScreenDevice() = default; // removes the screen
};

struct ScreenDeviceFactory {
    virtual ~ScreenDeviceFactory() = default;
    // Null: it failed, `error` is an HRESULT. Returns early when `stop` is signalled.
    virtual std::unique_ptr<ScreenDevice> create(std::uint32_t slot, HANDLE stop, std::uint32_t& error) = 0;
};

struct ServerOptions {
    std::wstring pipeName = kPipeName;
    std::wstring sddl = kPipeSddl;
    DWORD idleStopMs = 30'000;    // nobody owns the screens for this long: the server ends
    DWORD ownerIdleMs = 30'000;   // an owner that has no screen and says nothing is dropped
    DWORD firstRequestMs = 2'000; // a new connection has to ask something
    DWORD lingerMs = 1'000;       // a refused client gets this long to read the refusal
    std::function<void()> listening; // the pipe exists
};

// Serves until `stop` is signalled or the server has been idle. Every screen is removed before it returns.
// Returns a Win32 error, ERROR_SUCCESS for both regular ends. The first instance of the pipe must be new:
// with another server of that name (or a squatter) it fails.
DWORD runServer(const ServerOptions& options, ScreenDeviceFactory& factory, HANDLE stop);

} // namespace ed::screens
