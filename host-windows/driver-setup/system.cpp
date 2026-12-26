// SPDX-License-Identifier: GPL-3.0-only
#include "system.h"

#include <aclapi.h>
#include <cfgmgr32.h>
#include <dxgi.h>
#include <newdev.h>
#include <sddl.h>
#include <setupapi.h>
#include <shlobj.h>
#include <softpub.h>
#include <winsvc.h>
#include <wintrust.h>
#include <wrl/client.h>

#include <algorithm>
#include <set>
#include <tuple>

#include "devices.h"
#include "ed/host/screen_client.h"
#include "service_hash.h"

namespace ed::driver_setup {
namespace {

// {4D36E968-E325-11CE-BFC1-08002BE10318}, the Display setup class.
constexpr GUID kDisplayClass = {0x4d36e968, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};

std::wstring productDirectory() {
    PWSTR programData = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &programData))) {
        result = std::wstring(programData) + L"\\ExtendedDisplay";
    }
    CoTaskMemFree(programData);
    return result;
}

// Creates `path`, or takes over an existing folder: owner Administrators, protected DACL with full access
// for administrators and SYSTEM and read access for everyone else.
bool secureDirectory(const std::wstring& path, std::wstring& error) {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAD:P(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)(A;OICI;0x1200a9;;;WD)", SDDL_REVISION_1, &descriptor,
            nullptr)) {
        error = errorText(L"security descriptor", GetLastError());
        return false;
    }
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
    DWORD result = ERROR_SUCCESS;
    if (!CreateDirectoryW(path.c_str(), &attributes)) {
        result = GetLastError();
        if (result == ERROR_ALREADY_EXISTS) {
            const DWORD kind = GetFileAttributesW(path.c_str());
            if (kind == INVALID_FILE_ATTRIBUTES || !(kind & FILE_ATTRIBUTE_DIRECTORY) ||
                (kind & FILE_ATTRIBUTE_REPARSE_POINT)) {
                result = ERROR_DIRECTORY;
            } else {
                PSID owner = nullptr;
                PACL dacl = nullptr;
                BOOL present = FALSE;
                BOOL defaulted = FALSE;
                GetSecurityDescriptorOwner(descriptor, &owner, &defaulted);
                GetSecurityDescriptorDacl(descriptor, &present, &dacl, &defaulted);
                std::wstring name = path;
                result = SetNamedSecurityInfoW(name.data(), SE_FILE_OBJECT,
                                               OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION |
                                                   PROTECTED_DACL_SECURITY_INFORMATION,
                                               owner, nullptr, dacl, nullptr);
            }
        }
    }
    LocalFree(descriptor);
    if (result != ERROR_SUCCESS) error = errorText(path.c_str(), result);
    return result == ERROR_SUCCESS;
}

LSTATUS setString(HKEY key, const wchar_t* name, const std::wstring& value) {
    return RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                          static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

LSTATUS createKey(const wchar_t* path, HKEY& key) {
    return RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key,
                           nullptr);
}

void deleteValue(const wchar_t* path, const wchar_t* value) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) return;
    RegDeleteValueW(key, value);
    RegCloseKey(key);
}

void deleteKeyIfEmpty(const wchar_t* path) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) return;
    DWORD subkeys = 1;
    DWORD values = 1;
    RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, &values, nullptr, nullptr, nullptr,
                     nullptr);
    RegCloseKey(key);
    if (subkeys == 0 && values == 0) RegDeleteKeyExW(HKEY_LOCAL_MACHINE, path, KEY_WOW64_64KEY, 0);
}

bool needsReboot(HDEVINFO set, SP_DEVINFO_DATA& data) {
    SP_DEVINSTALL_PARAMS_W params{sizeof(params)};
    return SetupDiGetDeviceInstallParamsW(set, &data, &params) && (params.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART));
}

} // namespace

std::vector<std::wstring> adapterNames() {
    std::vector<std::wstring> names;
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return names;
    for (UINT i = 0;; ++i) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(i, &adapter) != S_OK) break;
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            // Once per name: a virtual display driver lists its render adapter a second time.
            if (std::find(names.begin(), names.end(), desc.Description) == names.end()) {
                names.emplace_back(desc.Description);
            }
        }
    }
    return names;
}

bool isElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    CloseHandle(token);
    return ok && elevation.TokenIsElevated;
}

std::wstring executableDirectory() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return path.substr(0, path.find_last_of(L'\\'));
}

std::wstring configDirectory() {
    const std::wstring product = productDirectory();
    return product.empty() ? product : product + L"\\vdd";
}

bool verifySignature(const std::wstring& file, std::wstring& error) {
    WINTRUST_FILE_INFO info{};
    info.cbStruct = sizeof(info);
    info.pcwszFilePath = file.c_str();
    WINTRUST_DATA data{};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &info;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_REVOCATION_CHECK_NONE | WTD_CACHE_ONLY_URL_RETRIEVAL;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const HWND noWindow = static_cast<HWND>(INVALID_HANDLE_VALUE);
    const LONG result = WinVerifyTrust(noWindow, &action, &data);
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(noWindow, &action, &data);
    if (result != ERROR_SUCCESS) error = errorText(L"signature of MttVDD.cat", static_cast<DWORD>(result));
    return result == ERROR_SUCCESS;
}

std::wstring readFileUtf8AsWide(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    std::string text(64 * 1024, '\0');
    DWORD read = 0;
    if (!ReadFile(file, text.data(), static_cast<DWORD>(text.size()), &read, nullptr)) read = 0;
    CloseHandle(file);
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(read), nullptr, 0);
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(read), wide.data(), size);
    return wide;
}

bool writeSettings(const std::string& xml, std::wstring& error) {
    const std::wstring directory = configDirectory();
    if (directory.empty()) {
        error = L"ProgramData folder not found";
        return false;
    }
    if (!secureDirectory(productDirectory(), error) || !secureDirectory(directory, error)) return false;
    const std::wstring path = directory + L"\\" + kSettingsFile;
    // Recreated so that it gets the folder's permissions and our ownership.
    if (!DeleteFileW(path.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) {
        error = errorText(path.c_str(), GetLastError());
        return false;
    }
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = errorText(path.c_str(), GetLastError());
        return false;
    }
    DWORD written = 0;
    const bool ok = WriteFile(file, xml.data(), static_cast<DWORD>(xml.size()), &written, nullptr) &&
                    written == xml.size();
    if (!ok) error = errorText(path.c_str(), GetLastError());
    CloseHandle(file);
    return ok;
}

void removeSettings() {
    const std::wstring directory = configDirectory();
    if (directory.empty()) return;
    DeleteFileW((directory + L"\\" + kSettingsFile).c_str());
    RemoveDirectoryW(directory.c_str()); // fails, as intended, when other files are there
    RemoveDirectoryW(productDirectory().c_str());
}

namespace {

bool writeValue(const wchar_t* path, const wchar_t* name, DWORD type, const void* data, size_t bytes,
                std::wstring& error) {
    HKEY key = nullptr;
    LSTATUS result = createKey(path, key);
    if (result == ERROR_SUCCESS) {
        result = RegSetValueExW(key, name, 0, type, static_cast<const BYTE*>(data), static_cast<DWORD>(bytes));
        RegCloseKey(key);
    }
    if (result != ERROR_SUCCESS) error = errorText(L"registry", static_cast<DWORD>(result));
    return result == ERROR_SUCCESS;
}

bool writeString(const wchar_t* path, const wchar_t* name, const std::wstring& value, std::wstring& error) {
    return writeValue(path, name, REG_SZ, value.c_str(), (value.size() + 1) * sizeof(wchar_t), error);
}

} // namespace

bool writeVddPath(std::wstring& error) { return writeString(kVddKey, kVddPathValue, configDirectory(), error); }

bool writeMarkerString(const wchar_t* name, const std::wstring& value, std::wstring& error) {
    return writeString(kMarkerKey, name, value, error);
}

bool writeMarkerDword(const wchar_t* name, DWORD value, std::wstring& error) {
    return writeValue(kMarkerKey, name, REG_DWORD, &value, sizeof(value), error);
}

void removeRegistry() {
    const auto path = readRegistryString(kVddKey, kVddPathValue);
    if (path && _wcsicmp(path->c_str(), configDirectory().c_str()) == 0) {
        deleteValue(kVddKey, kVddPathValue);
        deleteKeyIfEmpty(kVddKey);
        deleteKeyIfEmpty(L"SOFTWARE\\MikeTheTech");
    }
    deleteValue(kMarkerKey, kMarkerValue);
    deleteValue(kMarkerKey, kMarkerVersionValue);
    deleteValue(kMarkerKey, kPublishedInfValue);
    deleteValue(kMarkerKey, kDesignValue);
    deleteValue(kMarkerKey, kModesValue);
    deleteKeyIfEmpty(kMarkerKey);
}

bool stagePackage(const std::wstring& infPath, std::wstring& published, std::wstring& error) {
    wchar_t destination[MAX_PATH]{};
    PWSTR name = nullptr;
    // Copying a package that is there already gives back its name.
    if (!SetupCopyOEMInfW(infPath.c_str(), nullptr, SPOST_PATH, 0, destination, MAX_PATH, nullptr, &name) || !name) {
        error = errorText(L"adding the driver package", GetLastError());
        return false;
    }
    published = name;
    return true;
}

bool removeDevices(DeviceKind kind, bool& rebootRequired, std::wstring& error) {
    const DWORD result = forEachDevice(kind, [&](HDEVINFO set, SP_DEVINFO_DATA& data) {
        BOOL reboot = FALSE;
        if (!DiUninstallDevice(nullptr, set, &data, 0, &reboot)) {
            error = errorText(L"removing a device", GetLastError());
        }
        rebootRequired = rebootRequired || reboot;
    });
    if (result != ERROR_SUCCESS) error = errorText(L"enumerating devices", result);
    return error.empty();
}

bool removeDriverPackage(const std::wstring& infName, std::wstring& error) {
    if (!isVddInf(readPublishedInf(infName))) return true; // gone, or the number is another driver's by now
    if (SetupUninstallOEMInfW(infName.c_str(), SUOI_FORCEDELETE, nullptr)) return true;
    error = errorText(infName.c_str(), GetLastError());
    return false;
}

// ---- the screen service ----

namespace {

struct ServiceHandle {
    SC_HANDLE handle = nullptr;
    ~ServiceHandle() {
        if (handle) CloseServiceHandle(handle);
    }
};

std::wstring installedServicePath() { return serviceDirectory() + L"\\" + kServiceExe; }

std::wstring serviceCommandLine() { return L"\"" + installedServicePath() + L"\""; }

bool fileMatches(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const auto hash = sha256Of(file);
    CloseHandle(file);
    return hash && *hash == kServiceSha256;
}

// Tries until true or the time is up; the last error stays for the caller.
template <typename Attempt>
bool retryFor(DWORD ms, Attempt attempt) {
    const ULONGLONG deadline = GetTickCount64() + ms;
    for (;;) {
        if (attempt()) return true;
        const DWORD error = GetLastError();
        if (GetTickCount64() >= deadline) {
            SetLastError(error);
            return false;
        }
        Sleep(100);
    }
}

// Deletes a program of the stopped service, whose process may hold it for a moment longer. True when it is gone.
bool deleteProgram(const std::wstring& path) {
    return retryFor(5000, [&] {
        return DeleteFileW(path.c_str()) != 0 || GetLastError() == ERROR_FILE_NOT_FOUND ||
               GetLastError() == ERROR_PATH_NOT_FOUND;
    });
}

} // namespace

bool installedServiceIsCurrent() { return fileMatches(installedServicePath()); }

bool serviceIsConfigured() {
    const std::wstring key = std::wstring(L"SYSTEM\\CurrentControlSet\\Services\\") + screens::kServiceName;
    const auto image = readRegistryString(key.c_str(), L"ImagePath");
    const auto account = readRegistryString(key.c_str(), L"ObjectName");
    return image && _wcsicmp(image->c_str(), serviceCommandLine().c_str()) == 0 && account &&
           _wcsicmp(account->c_str(), L"LocalSystem") == 0 &&
           readRegistryDword(key.c_str(), L"Start") == static_cast<DWORD>(SERVICE_DEMAND_START) &&
           readRegistryDword(key.c_str(), L"Type") == static_cast<DWORD>(SERVICE_WIN32_OWN_PROCESS);
}

bool verifyServiceSource(const std::wstring& path, HANDLE& lock, std::wstring& error) {
    lock = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (lock == INVALID_HANDLE_VALUE) {
        error = errorText(path.c_str(), GetLastError());
        return false;
    }
    const auto hash = sha256Of(lock);
    if (hash && *hash == kServiceSha256) return true;
    error = L"SHA-256 mismatch: " + path;
    return false;
}

bool stopService(std::wstring& error) {
    const ServiceHandle manager{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)};
    const ServiceHandle service{
        manager.handle ? OpenServiceW(manager.handle, screens::kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS)
                       : nullptr};
    if (!service.handle) {
        const DWORD last = GetLastError();
        if (last == ERROR_SERVICE_DOES_NOT_EXIST) return true;
        error = errorText(L"opening the service", last);
        return false;
    }
    const ULONGLONG deadline = GetTickCount64() + 30'000;
    SERVICE_STATUS status{};
    while (QueryServiceStatus(service.handle, &status)) {
        if (status.dwCurrentState == SERVICE_STOPPED) return true;
        // Refused while it is starting: asked again.
        if (status.dwCurrentState != SERVICE_STOP_PENDING) {
            SERVICE_STATUS ignored{};
            ControlService(service.handle, SERVICE_CONTROL_STOP, &ignored);
        }
        if (GetTickCount64() >= deadline) break;
        Sleep(100);
    }
    error = L"the screen service does not stop";
    return false;
}

bool copyService(const std::wstring& source, std::wstring& error) {
    const std::wstring directory = serviceDirectory();
    if (directory.empty()) {
        error = L"Program Files folder not found";
        return false;
    }
    // Inherits the permissions of Program Files: users cannot write.
    if (!CreateDirectoryW(directory.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        error = errorText(directory.c_str(), GetLastError());
        return false;
    }
    const DWORD kind = GetFileAttributesW(directory.c_str());
    if (kind == INVALID_FILE_ATTRIBUTES || !(kind & FILE_ATTRIBUTE_DIRECTORY) ||
        (kind & FILE_ATTRIBUTE_REPARSE_POINT)) {
        error = directory + L" is not a plain folder";
        return false;
    }
    const std::wstring target = installedServicePath();
    const std::wstring next = target + L".new";
    DeleteFileW(next.c_str());
    if (!CopyFileW(source.c_str(), next.c_str(), TRUE) || !SetFileAttributesW(next.c_str(), FILE_ATTRIBUTE_NORMAL)) {
        error = errorText(next.c_str(), GetLastError());
        return false;
    }
    if (!fileMatches(next)) {
        DeleteFileW(next.c_str());
        error = L"the copied service program differs from the original";
        return false;
    }
    // The stopped service's process may hold its file for a moment longer.
    if (!retryFor(5000, [&] {
            return MoveFileExW(next.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        })) {
        error = errorText(target.c_str(), GetLastError());
        DeleteFileW(next.c_str());
        return false;
    }
    return true;
}

bool configureService(std::wstring& error) {
    constexpr wchar_t kDisplayName[] = L"Extended Display Screens";
    const ServiceHandle manager{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE)};
    if (!manager.handle) {
        error = errorText(L"service manager", GetLastError());
        return false;
    }
    const std::wstring command = serviceCommandLine();
    constexpr DWORD kAccess = SERVICE_CHANGE_CONFIG | SERVICE_START | WRITE_DAC;
    ServiceHandle service{CreateServiceW(manager.handle, screens::kServiceName, kDisplayName, kAccess,
                                         SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL,
                                         command.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr)};
    if (!service.handle) {
        if (GetLastError() != ERROR_SERVICE_EXISTS) {
            error = errorText(L"creating the service", GetLastError());
            return false;
        }
        service.handle = OpenServiceW(manager.handle, screens::kServiceName, kAccess);
        if (!service.handle ||
            !ChangeServiceConfigW(service.handle, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                                  SERVICE_ERROR_NORMAL, command.c_str(), L"", nullptr, L"", L"LocalSystem", L"",
                                  kDisplayName)) {
            error = errorText(L"changing the service", GetLastError());
            return false;
        }
    }
    wchar_t text[] = L"Creates the virtual screens of Extended Display while a display is connected.";
    SERVICE_DESCRIPTIONW description{text};
    ChangeServiceConfig2W(service.handle, SERVICE_CONFIG_DESCRIPTION, &description);
    SC_ACTION none{SC_ACTION_NONE, 0};
    SERVICE_FAILURE_ACTIONSW actions{};
    actions.lpsaActions = &none;
    actions.cActions = 0; // deletes whatever was configured
    ChangeServiceConfig2W(service.handle, SERVICE_CONFIG_FAILURE_ACTIONS, &actions);
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const bool secured =
        ConvertStringSecurityDescriptorToSecurityDescriptorW(kServiceSddl, SDDL_REVISION_1, &descriptor, nullptr) &&
        SetServiceObjectSecurity(service.handle, DACL_SECURITY_INFORMATION, descriptor);
    if (!secured) error = errorText(L"service permissions", GetLastError());
    LocalFree(descriptor);
    return secured;
}

void removeOldServiceFile() { deleteProgram(serviceDirectory() + L"\\" + kOldServiceExe); }

bool removeService(std::wstring& error) {
    if (!stopService(error)) return false;
    const ServiceHandle manager{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)};
    const ServiceHandle service{manager.handle ? OpenServiceW(manager.handle, screens::kServiceName, DELETE) : nullptr};
    if (service.handle && !DeleteService(service.handle) && GetLastError() != ERROR_SERVICE_MARKED_FOR_DELETE) {
        error = errorText(L"deleting the service", GetLastError());
        return false;
    }
    for (const wchar_t* name : {kServiceExe, kOldServiceExe}) {
        const std::wstring target = serviceDirectory() + L"\\" + name;
        DeleteFileW((target + L".new").c_str());
        if (!deleteProgram(target)) {
            error = errorText(target.c_str(), GetLastError());
            return false;
        }
    }
    RemoveDirectoryW(serviceDirectory().c_str()); // only when empty
    return true;
}

bool verifyScreen(std::wstring& message) {
    screens::ScreenClient client;
    screens::ClientError error = screens::ClientError::None;
    if (!client.connect(error)) {
        const char* text = screens::toString(error);
        message = std::wstring(text, text + strlen(text));
        if (error != screens::ClientError::InUse) return false;
        message = L"the screen test was skipped, a program is using the screens";
        return true;
    }
    const auto reply = client.request(screens::Command::Create, 0);
    if (!reply || reply->status != screens::Status::Ok) {
        message = L"the service could not create a screen" +
                  (reply ? L" (" + std::to_wstring(reply->detail) + L")" : std::wstring());
        return false;
    }
    const auto present = [] {
        const auto targets = display::screenTargets();
        return std::any_of(targets.begin(), targets.end(), [](const auto& t) { return t.slot == 0; });
    };
    ULONGLONG deadline = GetTickCount64() + 10'000;
    while (!present() && GetTickCount64() < deadline) Sleep(100);
    const bool appeared = present();
    client.request(screens::Command::Remove, 0);
    client.close();
    deadline = GetTickCount64() + 5'000;
    while (present() && GetTickCount64() < deadline) Sleep(100);
    if (!appeared) message = L"no monitor appeared for a created screen";
    return appeared;
}

// ---- display arrangement ----

size_t connectedVirtualMonitors() {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    if (display::queryConfig(QDC_ALL_PATHS, paths, modes) != ERROR_SUCCESS) return 0;
    std::set<std::tuple<LONG, DWORD, UINT32>> seen;
    size_t count = 0;
    for (const auto& path : paths) {
        const auto& target = path.targetInfo;
        if (!target.targetAvailable ||
            !seen.insert({target.adapterId.HighPart, target.adapterId.LowPart, target.id}).second) {
            continue;
        }
        DISPLAYCONFIG_TARGET_DEVICE_NAME name;
        if (display::queryTargetName(target.adapterId, target.id, name) &&
            isVirtualMonitorPath(name.monitorDevicePath)) {
            ++count;
        }
    }
    return count;
}

bool restoreTopology(const Topology& before, std::wstring& error) {
    const Topology desired = withoutVirtualMonitors(before);
    if (desired.paths.empty()) return true; // never apply an empty desktop
    const ULONGLONG deadline = GetTickCount64() + 15000;
    ULONGLONG stableSince = 0;
    LONG applyResult = ERROR_SUCCESS;
    for (;;) {
        Topology current;
        if (!queryActiveTopology(current, error)) return false;
        const ULONGLONG now = GetTickCount64();
        if (sameArrangement(withoutVirtualMonitors(current), desired)) {
            if (stableSince == 0) stableSince = now;
            if (now - stableSince >= 3000) return true;
        } else {
            stableSince = 0;
            if (now >= deadline) break;
            const Topology screens = display::onlyVirtualMonitors(current);
            applyResult = display::applyTopology(display::mergeTopologies(desired, screens), screens.paths.empty());
        }
        Sleep(500);
    }
    error = applyResult == ERROR_SUCCESS ? std::wstring(L"the display arrangement keeps changing")
                                         : errorText(L"SetDisplayConfig", static_cast<DWORD>(applyResult));
    return false;
}

} // namespace ed::driver_setup
