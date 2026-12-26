// SPDX-License-Identifier: GPL-3.0-only
// wifidisplay-screen-service: the Windows service ExtendedDisplayScreens (docs/adr/0001-virtual-display-driver.md).
// Runs as SYSTEM, because creating a software device needs that. It takes no command line, no file and no
// registry value as input; all a client can say is in ed/host/screen_protocol.h.
#include <windows.h>
#include <swdevice.h>

#include <array>
#include <string>

#include "ed/host/screen_server.h"

namespace {

using ed::screens::kServiceName;
using ed::screens::kSlotCount;

SERVICE_STATUS_HANDLE gStatusHandle = nullptr;
HANDLE gStop = nullptr;

void report(DWORD state, DWORD error = NO_ERROR) {
    SERVICE_STATUS status{};
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = state;
    status.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    status.dwWin32ExitCode = error;
    status.dwWaitHint = state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING ? 15'000 : 0;
    SetServiceStatus(gStatusHandle, &status);
}

void logError(const std::wstring& text) {
    if (const HANDLE log = RegisterEventSourceW(nullptr, kServiceName)) {
        const wchar_t* lines[1] = {text.c_str()};
        ReportEventW(log, EVENTLOG_ERROR_TYPE, 0, 1, nullptr, 1, 0, lines, nullptr);
        DeregisterEventSource(log);
    }
}

// What the creation callback writes into. Static: no callback can find it gone.
struct Creation {
    HANDLE done = nullptr;
    volatile HRESULT result = E_PENDING;
};
std::array<Creation, kSlotCount> gCreations;

void WINAPI created(HSWDEVICE, HRESULT result, void* context, PCWSTR) {
    auto* creation = static_cast<Creation*>(context);
    creation->result = result;
    SetEvent(creation->done);
}

// The device exists as long as this handle (SWDeviceLifetimeHandle), so it cannot outlive the process.
class SoftwareDevice final : public ed::screens::ScreenDevice {
public:
    explicit SoftwareDevice(HSWDEVICE device) : device_(device) {}
    ~SoftwareDevice() override { SwDeviceClose(device_); }

private:
    HSWDEVICE device_;
};

class SoftwareDeviceFactory final : public ed::screens::ScreenDeviceFactory {
public:
    std::unique_ptr<ed::screens::ScreenDevice> create(std::uint32_t slot, HANDLE stop, std::uint32_t& error) override {
        static const wchar_t* const kInstances[kSlotCount] = {L"Screen1", L"Screen2"};
        Creation& creation = gCreations[slot];
        ResetEvent(creation.done);
        creation.result = E_PENDING;
        SW_DEVICE_CREATE_INFO info{};
        info.cbSize = sizeof(info);
        info.pszInstanceId = kInstances[slot];
        info.pszzHardwareIds = L"MttVDD\0";
        info.pszDeviceDescription = L"Extended Display screen";
        info.CapabilityFlags =
            SWDeviceCapabilitiesRemovable | SWDeviceCapabilitiesSilentInstall | SWDeviceCapabilitiesDriverRequired;
        HSWDEVICE device = nullptr;
        HRESULT result = SwDeviceCreate(L"ExtendedDisplay", L"HTREE\\ROOT\\0", &info, 0, nullptr, created, &creation,
                                        &device);
        if (SUCCEEDED(result)) {
            const HANDLE either[2] = {creation.done, stop};
            result = WaitForMultipleObjects(2, either, FALSE, 10'000) == WAIT_OBJECT_0
                         ? static_cast<HRESULT>(creation.result)
                         : HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            if (FAILED(result)) SwDeviceClose(device);
        }
        if (FAILED(result)) {
            error = static_cast<std::uint32_t>(result);
            logError(std::wstring(L"SwDeviceCreate ") + kInstances[slot] + L" failed: " + std::to_wstring(error));
            return nullptr;
        }
        return std::make_unique<SoftwareDevice>(device);
    }
};

DWORD WINAPI control(DWORD code, DWORD, void*, void*) {
    if (code == SERVICE_CONTROL_STOP || code == SERVICE_CONTROL_SHUTDOWN) {
        report(SERVICE_STOP_PENDING);
        SetEvent(gStop);
        return NO_ERROR;
    }
    return code == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}

// The arguments are whatever the user who started the service passed: never looked at.
void WINAPI serviceMain(DWORD, LPWSTR*) {
    gStatusHandle = RegisterServiceCtrlHandlerExW(kServiceName, control, nullptr);
    if (!gStatusHandle) return;
    report(SERVICE_START_PENDING);
    gStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool ready = gStop != nullptr;
    for (Creation& creation : gCreations) {
        creation.done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ready = ready && creation.done != nullptr;
    }
    if (!ready) {
        report(SERVICE_STOPPED, ERROR_NOT_ENOUGH_MEMORY);
        return;
    }
    SoftwareDeviceFactory factory;
    ed::screens::ServerOptions options;
    options.listening = [] { report(SERVICE_RUNNING); };
    const DWORD error = ed::screens::runServer(options, factory, gStop);
    if (error != ERROR_SUCCESS) logError(L"the pipe server failed: " + std::to_wstring(error));
    report(SERVICE_STOPPED, error);
}

} // namespace

int wmain() {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    wchar_t name[] = L"ExtendedDisplayScreens";
    const SERVICE_TABLE_ENTRYW table[] = {{name, serviceMain}, {nullptr, nullptr}};
    return StartServiceCtrlDispatcherW(table) ? 0 : 1; // fails when not started by the service manager
}
