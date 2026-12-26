// SPDX-License-Identifier: GPL-3.0-only
#include "devices.h"

#include <initguid.h>

#include <cfgmgr32.h>
#include <devpkey.h>
#include <knownfolders.h>
#include <shlobj.h>
#include <winsvc.h>

#include <algorithm>

#include "ed/host/screen_protocol.h"

namespace ed::driver_setup {
namespace {

std::wstring deviceString(HDEVINFO set, SP_DEVINFO_DATA& data, const DEVPROPKEY& key) {
    wchar_t buffer[512]{};
    DEVPROPTYPE type = 0;
    if (!SetupDiGetDevicePropertyW(set, &data, &key, &type, reinterpret_cast<PBYTE>(buffer),
                                   sizeof(buffer) - sizeof(wchar_t), nullptr, 0) ||
        type != DEVPROP_TYPE_STRING) {
        return {};
    }
    return buffer;
}

bool isVdd(HDEVINFO set, SP_DEVINFO_DATA& data) {
    std::vector<wchar_t> ids(1024);
    DWORD type = 0;
    DWORD required = 0;
    auto read = [&] {
        return SetupDiGetDeviceRegistryPropertyW(set, &data, SPDRP_HARDWAREID, &type,
                                                 reinterpret_cast<PBYTE>(ids.data()),
                                                 static_cast<DWORD>(ids.size() * sizeof(wchar_t)), &required);
    };
    if (!read()) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return false;
        ids.resize(required / sizeof(wchar_t) + 1);
        if (!read()) return false;
    }
    return type == REG_MULTI_SZ && multiSzContains(ids.data(), required / sizeof(wchar_t), kHardwareId);
}

} // namespace

DWORD forEachDevice(DeviceKind kind, const std::function<void(HDEVINFO, SP_DEVINFO_DATA&)>& fn) {
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD error = ERROR_SUCCESS;
    for (DWORD i = 0;; ++i) {
        SP_DEVINFO_DATA data{sizeof(data)};
        if (!SetupDiEnumDeviceInfo(set, i, &data)) {
            const DWORD last = GetLastError();
            if (last != ERROR_NO_MORE_ITEMS) error = last;
            break;
        }
        wchar_t id[MAX_DEVICE_ID_LEN + 1]{};
        const bool match = kind == DeviceKind::Root
                               ? isVdd(set, data)
                               : SetupDiGetDeviceInstanceIdW(set, &data, id, MAX_DEVICE_ID_LEN, nullptr) &&
                                     isScreenDeviceId(id);
        if (match) fn(set, data);
    }
    SetupDiDestroyDeviceInfoList(set);
    return error;
}

DWORD listDevices(DeviceKind kind, std::vector<VddDevice>& out) {
    out.clear();
    return forEachDevice(kind, [&out](HDEVINFO set, SP_DEVINFO_DATA& data) {
        VddDevice device;
        wchar_t id[MAX_DEVICE_ID_LEN + 1]{};
        if (SetupDiGetDeviceInstanceIdW(set, &data, id, MAX_DEVICE_ID_LEN, nullptr)) device.instanceId = id;
        device.version = deviceString(set, data, DEVPKEY_Device_DriverVersion);
        device.infName = deviceString(set, data, DEVPKEY_Device_DriverInfPath);
        ULONG status = 0;
        ULONG problem = 0;
        if (CM_Get_DevNode_Status(&status, &problem, data.DevInst, 0) == CR_SUCCESS) {
            device.present = true;
            if (status & DN_HAS_PROBLEM) device.problem = problem;
        }
        out.push_back(std::move(device));
    });
}

std::vector<std::wstring> oemPackages(const std::vector<VddDevice>& devices) {
    std::vector<std::wstring> packages;
    for (const auto& d : devices) {
        if (isPublishedInfName(d.infName) && std::find(packages.begin(), packages.end(), d.infName) == packages.end()) {
            packages.push_back(d.infName);
        }
    }
    return packages;
}

std::optional<std::wstring> readRegistryString(const wchar_t* key, const wchar_t* value) {
    wchar_t buffer[1024]{};
    DWORD size = sizeof(buffer);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, value,
                     RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND | RRF_SUBKEY_WOW6464KEY, nullptr, buffer,
                     &size) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    return std::wstring(buffer);
}

std::optional<DWORD> readRegistryDword(const wchar_t* key, const wchar_t* value) {
    DWORD data = 0;
    DWORD size = sizeof(data);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, value, RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, nullptr, &data,
                     &size) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    return data;
}

bool hasInstallMarker() { return readRegistryDword(kMarkerKey, kMarkerValue) == 1u; }

std::wstring serviceDirectory() {
    PWSTR programFiles = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &programFiles))) {
        result = std::wstring(programFiles) + L"\\ExtendedDisplay";
    }
    CoTaskMemFree(programFiles);
    return result;
}

namespace {

std::wstring publishedInfPath(const std::wstring& name) {
    wchar_t windows[MAX_PATH]{};
    if (!isPublishedInfName(name) || !GetSystemWindowsDirectoryW(windows, MAX_PATH)) return {};
    return std::wstring(windows) + L"\\INF\\" + name;
}

} // namespace

std::string readPublishedInf(const std::wstring& name) {
    const std::wstring path = publishedInfPath(name);
    if (path.empty()) return {};
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    std::string text(64 * 1024, '\0');
    DWORD read = 0;
    if (!ReadFile(file, text.data(), static_cast<DWORD>(text.size()), &read, nullptr)) read = 0;
    CloseHandle(file);
    text.resize(read);
    return text;
}

bool isCurrentPackage(const std::wstring& publishedName) {
    const std::wstring path = publishedInfPath(publishedName);
    if (path.empty()) return false;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const auto hash = sha256Of(file);
    CloseHandle(file);
    return hash && *hash == kPackageFiles[0].sha256;
}

InstallFacts queryInstallFacts() {
    InstallFacts f;
    f.marker = hasInstallMarker();
    f.design = readRegistryDword(kMarkerKey, kDesignValue);
    f.modes = readRegistryDword(kMarkerKey, kModesValue);
    f.driverVersion = readRegistryString(kMarkerKey, kMarkerVersionValue).value_or(L"");
    f.packagePresent = isCurrentPackage(readRegistryString(kMarkerKey, kPublishedInfValue).value_or(L""));
    // The registry, not the service manager: users may not ask it for the configuration.
    const std::wstring key = std::wstring(L"SYSTEM\\CurrentControlSet\\Services\\") + screens::kServiceName;
    const auto start = readRegistryDword(key.c_str(), L"Start");
    const auto image = readRegistryString(key.c_str(), L"ImagePath");
    f.serviceExists = start && image;
    f.serviceDisabled = start == static_cast<DWORD>(SERVICE_DISABLED);
    // The program that is registered, which may still be the one of an older version.
    const std::wstring program = image ? serviceProgram(*image, serviceDirectory()) : std::wstring();
    f.serviceImagePresent = !program.empty() && GetFileAttributesW(program.c_str()) != INVALID_FILE_ATTRIBUTES;
    return f;
}

bool serviceRunning() {
    bool running = false;
    const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) return false;
    if (const SC_HANDLE service = OpenServiceW(manager, screens::kServiceName, SERVICE_QUERY_STATUS)) {
        SERVICE_STATUS status{};
        running = QueryServiceStatus(service, &status) && status.dwCurrentState != SERVICE_STOPPED;
        CloseServiceHandle(service);
    }
    CloseServiceHandle(manager);
    return running;
}

} // namespace ed::driver_setup

namespace ed::host {

DriverStatus queryDriverStatus() {
    const driver_setup::InstallFacts facts = driver_setup::queryInstallFacts();
    DriverStatus status;
    status.state = driver_setup::classify(facts);
    status.version = facts.driverVersion;
    status.installedByUs = facts.marker;
    status.updateAvailable = driver_setup::updateAvailable(facts);
    status.serviceRunning = facts.serviceExists && driver_setup::serviceRunning();
    return status;
}

const char* driverStateName(DriverState state) {
    switch (state) {
    case DriverState::NotInstalled: return "notInstalled";
    case DriverState::Installed: return "installed";
    case DriverState::UpdateNeeded: return "updateNeeded";
    default: return "broken";
    }
}

} // namespace ed::host
