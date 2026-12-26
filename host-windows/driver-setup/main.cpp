// SPDX-License-Identifier: GPL-3.0-only
// wifidisplay-driver-setup: elevated installer of the virtual display driver (docs/adr/0001-virtual-display-driver.md).
#include <windows.h>
#include <shellapi.h>

#include <algorithm>

#include "core.h"
#include "devices.h"
#include "ed/host/driver_status.h"
#include "ed/host/screen_protocol.h"
#include "system.h"

namespace ed::driver_setup {
namespace {

// The exe has the windows subsystem (no console window of its own): use redirected handles when the
// caller gave some, otherwise the parent's console.
void print(const std::wstring& text) {
    static const HANDLE out = [] {
        HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
        if ((handle == nullptr || handle == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS)) {
            handle = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 nullptr, OPEN_EXISTING, 0, nullptr);
        }
        return handle;
    }();
    if (out == nullptr || out == INVALID_HANDLE_VALUE) return;
    const std::wstring line = text + L"\n";
    DWORD written = 0;
    DWORD mode = 0;
    if (GetConsoleMode(out, &mode)) {
        WriteConsoleW(out, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    } else {
        const std::string utf8 = toUtf8(line);
        WriteFile(out, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    }
}

bool writeLog(const std::wstring& path, const std::string& line) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const std::string text = line + "\n";
    DWORD written = 0;
    const bool ok = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) != FALSE;
    CloseHandle(file);
    return ok;
}

Result done(Result result, int code, std::wstring message) {
    result.exitCode = code;
    result.message = std::move(message);
    return result;
}

void printTopology(const Topology& t) {
    print(L"  Active display paths now (the physical monitors stay as they are):");
    for (size_t i = 0; i < t.paths.size(); ++i) {
        std::wstring mode = L"?";
        const UINT32 index = t.paths[i].sourceInfo.modeInfoIdx;
        if (index < t.modes.size()) {
            const auto& s = t.modes[index].sourceMode;
            mode = std::to_wstring(s.width) + L"x" + std::to_wstring(s.height) + L" at (" +
                   std::to_wstring(s.position.x) + L"," + std::to_wstring(s.position.y) + L")";
        }
        print(L"    " + mode + (isVirtualMonitorPath(t.devicePaths[i]) ? L" [VDD] " : L" ") + t.devicePaths[i]);
    }
}

void describeDevices(const wchar_t* what, const std::vector<VddDevice>& devices) {
    print(std::wstring(L"  ") + what + L": " + std::to_wstring(devices.size()) +
          L" (no other device is ever touched)");
    for (const auto& d : devices) {
        print(L"    " + d.instanceId + L" version " + d.version + L" package " + d.infName +
              (d.present ? L"" : L" (not present)"));
    }
}

// The devices of the old design (root) or of the service (screen).
bool queryDevices(DeviceKind kind, std::vector<VddDevice>& devices, std::wstring& error) {
    const DWORD result = listDevices(kind, devices);
    if (result != ERROR_SUCCESS) error = errorText(L"enumerating devices", result);
    return result == ERROR_SUCCESS;
}

struct FileLock {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~FileLock() {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    }
};

Result install(const Options& o, Result result) {
    const std::wstring package = o.packageDir.empty() ? executableDirectory() + L"\\driver" : o.packageDir;
    std::wstring full(32768, L'\0');
    full.resize(GetFullPathNameW(package.c_str(), static_cast<DWORD>(full.size()), full.data(), nullptr));
    const std::wstring source = executableDirectory() + L"\\" + kServiceExe;

    PackageLock lock; // held until the installation is over
    FileLock sourceLock;
    std::wstring error;
    if (!lock.open(full, error) || !verifySignature(full + L"\\MttVDD.cat", error)) {
        return done(result, kPackageRejected, L"driver package rejected: " + error);
    }
    if (!verifyServiceSource(source, sourceLock.handle, error)) {
        return done(result, kPackageRejected, L"service program rejected: " + error);
    }

    std::vector<VddDevice> roots;
    if (!queryDevices(DeviceKind::Root, roots, error)) return done(result, kFailure, error);

    const std::wstring directory = configDirectory();
    const std::wstring settingsPath = directory + L"\\" + kSettingsFile;
    const auto gpu = resolveRenderGpu(o.gpu, adapterNames(), friendlyNameOf(readFileUtf8AsWide(settingsPath)));
    if (!gpu) {
        std::wstring names;
        for (const auto& name : adapterNames()) names += L" \"" + name + L"\"";
        return done(result, kUsage, L"no graphics adapter named \"" + o.gpu + L"\"; there are:" + names);
    }
    // One monitor per screen device.
    const std::string xml = generateSettingsXml(1, *gpu);
    std::wstring xmlWide(static_cast<size_t>(
                             MultiByteToWideChar(CP_UTF8, 0, xml.data(), static_cast<int>(xml.size()), nullptr, 0)),
                         L'\0');
    MultiByteToWideChar(CP_UTF8, 0, xml.data(), static_cast<int>(xml.size()), xmlWide.data(),
                        static_cast<int>(xmlWide.size()));
    const auto vddPath = readRegistryString(kVddKey, kVddPathValue);

    SetupFacts facts;
    facts.install = queryInstallFacts();
    facts.rootDevices = roots.size();
    facts.settingsChanged = !facts.install.marker || readFileUtf8AsWide(settingsPath) != xmlWide || !vddPath ||
                            _wcsicmp(vddPath->c_str(), directory.c_str()) != 0;
    facts.serviceRunning = serviceRunning();
    facts.serviceFileCurrent = installedServiceIsCurrent();
    facts.serviceConfigured = serviceIsConfigured();
    // Packages of this driver that an earlier installation of ours left in the store.
    if (facts.install.marker) {
        std::vector<std::wstring> candidates = oemPackages(roots);
        if (const auto recorded = readRegistryString(kMarkerKey, kPublishedInfValue)) candidates.push_back(*recorded);
        for (const auto& name : candidates) {
            if (!isCurrentPackage(name) && isVddInf(readPublishedInf(name)) &&
                std::find(facts.oldPackages.begin(), facts.oldPackages.end(), name) == facts.oldPackages.end()) {
                facts.oldPackages.push_back(name);
            }
        }
    }
    const SetupPlan plan = planInstall(facts);
    if (plan.refuse) {
        return done(result, kNotOurs,
                    L"the virtual display driver was installed by another program; nothing is changed");
    }

    Topology before;
    if (!queryActiveTopology(before, error)) return done(result, kFailure, error);

    if (o.dryRun) {
        print(L"Dry run of install; nothing is changed.");
        print(L"  Package verified (SHA-256 and signature): " + full);
        print(L"  Service program verified (SHA-256): " + source);
        describeDevices(L"Devices with hardware id exactly Root\\MttVDD (old design)", roots);
        printTopology(before);
        if (plan.changesNothing()) print(L"  Already installed and current; nothing would be changed.");
        if (plan.stopService) print(L"  Would stop the service (its screens disappear).");
        if (plan.removeRootDevices) {
            for (const auto& d : roots) print(L"  Would remove device " + d.instanceId);
        }
        for (const auto& p : facts.oldPackages) print(L"  Would delete driver package " + p);
        if (plan.stagePackage) print(L"  Would add MttVDD.inf to the driver store (no device is created).");
        if (plan.writeSettings) {
            print(L"  Would write " + settingsPath + L" (1 monitor, gpu " + *gpu + L") and set HKLM\\" + kVddKey +
                  L"\\" + kVddPathValue + L" = " + directory);
        }
        if (plan.copyService) print(L"  Would copy " + source + L" to " + serviceDirectory());
        if (plan.configureService) {
            print(std::wstring(L"  Would set up the service ") + screens::kServiceName +
                  L" (LocalSystem, started on demand); permissions " + kServiceSddl);
        }
        if (const std::wstring old = serviceDirectory() + L"\\" + kOldServiceExe;
            plan.configureService && GetFileAttributesW(old.c_str()) != INVALID_FILE_ATTRIBUTES) {
            print(L"  Would delete " + old);
        }
        if (plan.writeMarker) {
            print(std::wstring(L"  Would set HKLM\\") + kMarkerKey + L": " + kMarkerValue + L", " +
                  kMarkerVersionValue + L" = " + kDriverVersion + L", " + kPublishedInfValue + L", " + kDesignValue +
                  L" = " + std::to_wstring(kDesign) + L", " + kModesValue + L" = " + std::to_wstring(kModes));
        }
        print(L"  Would then create one screen through the service, wait for its monitor and remove it; the\n"
              L"  installation counts as complete (" + std::wstring(kDesignValue) + L") only if that works.");
        return done(result, kOk, L"dry run");
    }

    bool reboot = false;
    // On failure the desktop is still put back; what was done stays for the next attempt (修复).
    auto failed = [&](int code, std::wstring text) {
        std::wstring ignored;
        restoreTopology(before, ignored);
        return done(result, code, std::move(text));
    };
    // From here until the screen check has passed this is a broken installation of ours: 修复.
    if (!plan.changesNothing() &&
        !(writeMarkerDword(kMarkerValue, 1, error) && writeMarkerDword(kDesignValue, 0, error))) {
        return done(result, kConfigFailed, error);
    }
    if (plan.stopService && !stopService(error)) return failed(kInstallFailed, error);
    if (plan.removeRootDevices && !removeDevices(DeviceKind::Root, reboot, error)) return failed(kRemoveFailed, error);
    for (const auto& name : facts.oldPackages) {
        if (!removeDriverPackage(name, error)) return failed(kRemoveFailed, error);
    }
    if (plan.stagePackage) {
        std::wstring published;
        if (!stagePackage(full + L"\\MttVDD.inf", published, error)) return failed(kInstallFailed, error);
        if (!writeMarkerString(kPublishedInfValue, published, error)) return failed(kConfigFailed, error);
    }
    if (plan.writeSettings && !(writeSettings(xml, error) && writeVddPath(error))) return failed(kConfigFailed, error);
    if (plan.copyService && !copyService(source, error)) return failed(kInstallFailed, error);
    if (plan.configureService) {
        if (!configureService(error)) return failed(kInstallFailed, error);
        removeOldServiceFile();
    }
    // Only now that the settings file holds these modes.
    if (plan.writeMarker && !(writeMarkerString(kMarkerVersionValue, kDriverVersion, error) &&
                              writeMarkerDword(kModesValue, kModes, error))) {
        return failed(kConfigFailed, error);
    }
    result.rebootRequired = reboot;

    std::wstring test;
    const bool works = verifyScreen(test);
    if (const auto design = designAfterCheck(readRegistryDword(kMarkerKey, kDesignValue), works, reboot);
        design && !writeMarkerDword(kDesignValue, *design, error)) {
        return failed(kConfigFailed, error);
    }
    if (!restoreTopology(before, error)) return done(result, kTopologyNotRestored, L"installed, but " + error);
    if (reboot) return done(result, kRebootRequired, L"installed; a reboot is required");
    if (!works) return done(result, kDeviceNotRunning, L"installed, but " + test);
    std::wstring message = plan.changesNothing() ? L"already installed, nothing changed" : L"installed";
    if (!test.empty()) message += L"; " + test;
    return done(result, kOk, message);
}

Result uninstall(const Options& o, Result result) {
    std::wstring error;
    std::vector<VddDevice> roots;
    std::vector<VddDevice> screenDevices;
    if (!queryDevices(DeviceKind::Root, roots, error) || !queryDevices(DeviceKind::Screen, screenDevices, error)) {
        return done(result, kFailure, error);
    }
    const InstallFacts facts = queryInstallFacts();
    if (!facts.marker && !o.force) {
        if (roots.empty() && !facts.serviceExists) return done(result, kOk, L"nothing to uninstall");
        return done(result, kNotOurs, L"not installed by Extended Display (--force removes it anyway)");
    }
    std::vector<VddDevice> all = roots;
    all.insert(all.end(), screenDevices.begin(), screenDevices.end());
    std::vector<std::wstring> packages = oemPackages(all);
    if (const auto recorded = readRegistryString(kMarkerKey, kPublishedInfValue);
        recorded && std::find(packages.begin(), packages.end(), *recorded) == packages.end()) {
        packages.push_back(*recorded);
    }
    std::erase_if(packages, [](const std::wstring& name) { return !isVddInf(readPublishedInf(name)); });
    Topology before;
    if (!queryActiveTopology(before, error)) return done(result, kFailure, error);

    if (o.dryRun) {
        print(L"Dry run of uninstall; nothing is changed.");
        describeDevices(L"Devices with hardware id exactly Root\\MttVDD (old design)", roots);
        describeDevices(L"Screen devices SWD\\ExtendedDisplay\\*", screenDevices);
        printTopology(before);
        print(std::wstring(L"  Would stop and delete the service ") + screens::kServiceName + L" and " +
              serviceDirectory() + L"\\" + kServiceExe);
        if (const std::wstring old = serviceDirectory() + L"\\" + kOldServiceExe;
            GetFileAttributesW(old.c_str()) != INVALID_FILE_ATTRIBUTES) {
            print(L"  Would delete " + old);
        }
        for (const auto& d : all) print(L"  Would remove device " + d.instanceId);
        for (const auto& p : packages) print(L"  Would delete driver package " + p);
        print(L"  Would delete " + configDirectory() + L"\\" + kSettingsFile + L" and the folders if empty.");
        const auto path = readRegistryString(kVddKey, kVddPathValue);
        if (path && _wcsicmp(path->c_str(), configDirectory().c_str()) == 0) print(L"  Would delete VDDPATH.");
        print(std::wstring(L"  Would delete this software's values under HKLM\\") + kMarkerKey);
        return done(result, kOk, L"dry run");
    }

    bool reboot = false;
    if (!removeService(error) || !removeDevices(DeviceKind::Screen, reboot, error) ||
        !removeDevices(DeviceKind::Root, reboot, error)) {
        return done(result, kRemoveFailed, error);
    }
    for (const auto& package : packages) {
        if (!removeDriverPackage(package, error)) return done(result, kRemoveFailed, error);
    }
    removeSettings();
    removeRegistry();
    result.rebootRequired = reboot;
    if (!restoreTopology(before, error)) return done(result, kTopologyNotRestored, L"removed, but " + error);
    if (reboot) return done(result, kRebootRequired, L"removed; a reboot is required");
    return done(result, kOk, L"removed");
}

Result restart(const Options& o, Result result) {
    const InstallFacts facts = queryInstallFacts();
    if (!facts.serviceExists) return done(result, kNotInstalled, L"not installed");
    if (!facts.marker && !o.force) {
        return done(result, kNotOurs, L"not installed by Extended Display (--force restarts it anyway)");
    }
    Topology before;
    std::wstring error;
    if (!queryActiveTopology(before, error)) return done(result, kFailure, error);
    if (o.dryRun) {
        print(L"Dry run of restart; nothing is changed.");
        print(L"  Would stop the service, then create one screen through it and remove it.");
        return done(result, kOk, L"dry run");
    }
    if (!stopService(error)) return done(result, kRemoveFailed, error);
    std::wstring test;
    const bool works = verifyScreen(test);
    if (const auto design = designAfterCheck(facts.design, works, false);
        facts.marker && design && !writeMarkerDword(kDesignValue, *design, error)) {
        return done(result, kConfigFailed, error);
    }
    if (!restoreTopology(before, error)) return done(result, kTopologyNotRestored, L"restarted, but " + error);
    if (!works) return done(result, kDeviceNotRunning, L"restarted, but " + test);
    return done(result, kOk, L"restarted");
}

int run(const std::vector<std::wstring>& args) {
    const Options o = parseArguments(args);
    Result result;
    result.command = o.command;
    result.dryRun = o.dryRun;

    if (o.help) {
        print(usageText());
        return kOk;
    }
    if (!o.error.empty()) {
        print(o.error + L"\n\n" + usageText());
        result = done(result, kUsage, o.error);
    } else if (o.command != Command::Status && !o.dryRun && !isElevated()) {
        result = done(result, kNotElevated, L"administrator rights are required");
    } else {
        switch (o.command) {
        case Command::Install: result = install(o, result); break;
        case Command::Uninstall: result = uninstall(o, result); break;
        case Command::Restart: result = restart(o, result); break;
        default: break;
        }
    }

    const auto status = ed::host::queryDriverStatus();
    result.state = ed::host::driverStateName(status.state);
    result.driverVersion = status.version;
    result.serviceRunning = status.serviceRunning;
    result.installedByUs = status.installedByUs;
    result.updateAvailable = status.updateAvailable;
    result.monitors = connectedVirtualMonitors();

    const std::string line = toJsonLine(result);
    if (o.command == Command::Status && o.error.empty()) {
        const std::wstring version = status.version.empty() ? L"-" : status.version;
        print(L"state: " + std::wstring(result.state.begin(), result.state.end()) +
              (status.updateAvailable ? L" (update available)" : L"") + L"\nversion: " + version +
              L"\nservice running: " + (status.serviceRunning ? L"yes" : L"no") + L"\ninstalled by us: " +
              (status.installedByUs ? L"yes" : L"no") + L"\nvirtual monitors: " + std::to_wstring(result.monitors));
    } else if (o.error.empty()) {
        print(result.message + L" (exit code " + std::to_wstring(result.exitCode) + L")");
    }
    if (!o.logFile.empty() && !writeLog(o.logFile, line)) print(L"cannot write the log file " + o.logFile);
    return result.exitCode;
}

} // namespace
} // namespace ed::driver_setup

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetErrorMode(SEM_FAILCRITICALERRORS); // no message boxes
    int count = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!argv) return ed::driver_setup::kFailure;
    const std::vector<std::wstring> args(argv + std::min(count, 1), argv + count);
    LocalFree(argv);
    return ed::driver_setup::run(args);
}
