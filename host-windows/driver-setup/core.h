// SPDX-License-Identifier: GPL-3.0-only
// The parts of wifidisplay-driver-setup that change nothing on the system, so that tests can cover them.
#pragma once

#include <windows.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ed/host/display_topology.h"
#include "ed/host/driver_status.h"

namespace ed::driver_setup {

inline constexpr wchar_t kHardwareId[] = L"Root\\MttVDD";
inline constexpr wchar_t kDriverVersion[] = L"11.30.4.434";
inline constexpr wchar_t kVddKey[] = L"SOFTWARE\\MikeTheTech\\VirtualDisplayDriver";
inline constexpr wchar_t kVddPathValue[] = L"VDDPATH";
inline constexpr wchar_t kMarkerKey[] = L"SOFTWARE\\ExtendedDisplay";
inline constexpr wchar_t kMarkerValue[] = L"DriverInstalledByUs";
inline constexpr wchar_t kMarkerVersionValue[] = L"DriverVersion";
inline constexpr wchar_t kPublishedInfValue[] = L"PublishedInf";
inline constexpr wchar_t kDesignValue[] = L"Design";
inline constexpr wchar_t kSettingsFile[] = L"vdd_settings.xml";
inline constexpr wchar_t kServiceExe[] = L"wifidisplay-screen-service.exe";
// Its name up to 0.2.10. An installation that still has it keeps working; install and uninstall remove the file.
inline constexpr wchar_t kOldServiceExe[] = L"ed-screen-service.exe";
// What an installation consists of; raise when the service or its protocol changes incompatibly.
// Installations without this value are the old ones with a permanent root device.
inline constexpr DWORD kDesign = 2;
// Version of the modes in vdd_settings.xml, recorded once that file is written. A missing or older value
// leaves the installation usable (at most 60 Hz); it is offered for an update.
inline constexpr wchar_t kModesValue[] = L"Modes";
inline constexpr DWORD kModes = 1;
// SYSTEM and administrators: all. Interactive users: query the status and start it, nothing else.
inline constexpr wchar_t kServiceSddl[] =
    L"D:(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;SY)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;LCRP;;;IU)";

enum ExitCode : int {
    kOk = 0,
    kFailure = 1,
    kUsage = 2,
    kPackageRejected = 3,
    kNotOurs = 4,
    kNotElevated = 5,
    kConfigFailed = 6,
    kInstallFailed = 7,
    kRemoveFailed = 8,
    kTopologyNotRestored = 10,
    kNotInstalled = 11,
    kDeviceNotRunning = 12,
    kRebootRequired = 3010
};

enum class Command { None, Install, Uninstall, Restart, Status };

struct Options {
    Command command = Command::None;
    std::wstring gpu = L"auto";
    std::wstring logFile;
    std::wstring packageDir; // empty: <exe dir>\driver
    bool dryRun = false;
    bool force = false;
    bool help = false;
    std::wstring error; // not empty: the arguments are invalid
};

// `args` excludes the program name.
Options parseArguments(const std::vector<std::wstring>& args);
const char* commandName(Command command);
std::wstring usageText();

// vdd_settings.xml for `monitors` monitors rendered on `gpu` ("default" or an adapter's friendly name).
std::string generateSettingsXml(int monitors, std::wstring_view gpu);

// True when one entry of the REG_MULTI_SZ buffer (`chars` wide characters) equals `id`, ignoring case.
bool multiSzContains(const wchar_t* multiSz, size_t chars, std::wstring_view id);

// ---- package ----

struct PackageFile {
    const wchar_t* name;
    const char* sha256; // lower case hex
};
extern const std::array<PackageFile, 3> kPackageFiles;

// Lower case hex SHA-256 of an open file, read from the start.
std::optional<std::string> sha256Of(HANDLE file);

// Holds the package files open without write or delete sharing, so they cannot change after verification.
class PackageLock {
public:
    PackageLock() = default;
    PackageLock(const PackageLock&) = delete;
    PackageLock& operator=(const PackageLock&) = delete;
    ~PackageLock();
    // Opens the files of `dir` and compares their SHA-256 with the built-in values. False: `error` says why.
    bool open(const std::wstring& dir, std::wstring& error);

private:
    std::vector<HANDLE> files_;
};

// ---- display topology (ed/host/display_topology.h) ----

using display::isVirtualMonitorPath;
using display::sameArrangement;
using display::Topology;
using display::virtualPathCount;
using display::withoutVirtualMonitors;

// ---- render adapter ----

// The adapter name to write as <friendlyname>. `requested`: "auto", "default" or a DXGI description (any
// case). "auto" keeps what the settings name already, if that adapter is still there, else "default".
// Empty: `requested` names no adapter.
std::optional<std::wstring> resolveRenderGpu(std::wstring_view requested, const std::vector<std::wstring>& adapters,
                                             std::wstring_view configured);
// The <friendlyname> of a settings file; empty when there is none.
std::wstring friendlyNameOf(std::wstring_view settingsXml);

// ---- state and plan ----

// What the registry and the file system say; see queryInstallFacts().
struct InstallFacts {
    bool marker = false;                 // installed by us
    std::optional<DWORD> design;         // 0: an installation that did not finish
    std::wstring driverVersion;          // as recorded at the installation
    std::optional<DWORD> modes;
    bool packagePresent = false;         // the recorded published INF is our package's
    bool serviceExists = false;
    bool serviceDisabled = false;
    bool serviceImagePresent = false;
};

// The program the service runs, unquoted, when `imagePath` is exactly "<directory>\<kServiceExe or
// kOldServiceExe>" with its quotes (any case); else empty.
std::wstring serviceProgram(std::wstring_view imagePath, std::wstring_view directory);

host::DriverState classify(const InstallFacts& facts);
// True for a usable installation whose settings lack the newest modes.
bool updateAvailable(const InstallFacts& facts);

struct SetupFacts {
    InstallFacts install;
    size_t rootDevices = 0;              // devices Root\MttVDD, the old design
    bool settingsChanged = false;        // vdd_settings.xml or VDDPATH differ from what is wanted
    bool serviceRunning = false;
    bool serviceFileCurrent = false;     // the installed exe is the one of this build
    bool serviceConfigured = false;      // image path, start type and account are as wanted
    std::vector<std::wstring> oldPackages; // published INFs of other versions of the driver
};

struct SetupPlan {
    bool refuse = false; // the root device is another program's
    bool stopService = false;
    bool removeRootDevices = false;
    bool removePackages = false;
    bool stagePackage = false;
    bool writeSettings = false;
    bool copyService = false;
    bool configureService = false;
    bool writeMarker = false;
    bool changesNothing() const {
        return !(refuse || stopService || removeRootDevices || removePackages || stagePackage || writeSettings ||
                 copyService || configureService || writeMarker);
    }
};

SetupPlan planInstall(const SetupFacts& facts);

// The Design value to write after the screen check of install or restart; empty: leave it as it is. An
// installation is only marked complete once a screen came (or the check could not be made, or a reboot is
// due); else it is 0, which classify() calls broken. `current` other than 0 and kDesign (none yet, or an
// older installation) is not restart's to change.
std::optional<DWORD> designAfterCheck(std::optional<DWORD> current, bool passed, bool rebootRequired);

// True for the text of an INF of this driver (UTF-16 with a byte order mark, or 8 bit): the only packages
// that are ever deleted from the driver store.
bool isVddInf(std::string_view bytes);
// "oem<digits>.inf", the only names that are ever handed to the driver store functions.
bool isPublishedInfName(std::wstring_view name);
// An instance id of a screen device of ours: "SWD\ExtendedDisplay\...".
bool isScreenDeviceId(std::wstring_view instanceId);

// ---- result ----

struct Result {
    Command command = Command::None;
    int exitCode = kOk;
    bool dryRun = false;
    bool rebootRequired = false;
    std::wstring message;
    std::string state; // driverStateName, or empty
    bool updateAvailable = false;
    std::wstring driverVersion;
    bool serviceRunning = false;
    bool installedByUs = false;
    size_t monitors = 0; // connected VDD monitors, in the desktop or not
};

std::string toUtf8(std::wstring_view text);
std::string toJsonLine(const Result& result); // one line, no line break

} // namespace ed::driver_setup
