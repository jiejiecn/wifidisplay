// SPDX-License-Identifier: GPL-3.0-only
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>

#include "core.h"
#include "devices.h"
#include "ed/host/driver_status.h"

using namespace ed::driver_setup;

namespace {

size_t countOf(const std::string& text, const std::string& part) {
    size_t n = 0;
    for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) ++n;
    return n;
}

std::string mode(int width, int height, int rate) {
    return "<width>" + std::to_string(width) + "</width><height>" + std::to_string(height) + "</height><refresh_rate>" +
           std::to_string(rate) + "</refresh_rate>";
}

bool contains(const std::wstring& multiSz) {
    return multiSzContains(multiSz.data(), multiSz.size(), kHardwareId);
}

// A path with its own source and target mode.
void addPath(Topology& t, UINT32 targetId, LONG x, const wchar_t* devicePath) {
    DISPLAYCONFIG_PATH_INFO path{};
    path.flags = DISPLAYCONFIG_PATH_ACTIVE;
    path.sourceInfo.id = targetId;
    path.targetInfo.id = targetId;
    path.targetInfo.refreshRate = {60, 1};

    DISPLAYCONFIG_MODE_INFO source{};
    source.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE;
    source.sourceMode.width = 1920;
    source.sourceMode.height = 1080;
    source.sourceMode.position.x = x;
    path.sourceInfo.modeInfoIdx = static_cast<UINT32>(t.modes.size());
    t.modes.push_back(source);

    DISPLAYCONFIG_MODE_INFO target{};
    target.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_TARGET;
    target.targetMode.targetVideoSignalInfo.activeSize = {1920, 1080};
    target.targetMode.targetVideoSignalInfo.vSyncFreq = {60, 1};
    path.targetInfo.modeInfoIdx = static_cast<UINT32>(t.modes.size());
    t.modes.push_back(target);

    t.paths.push_back(path);
    t.devicePaths.push_back(devicePath);
}

constexpr wchar_t kPhysical[] = L"\\\\?\\DISPLAY#DEL40F4#4&1&0&UID1#{e6f07b5f}";
constexpr wchar_t kVirtual[] = L"\\\\?\\DISPLAY#MTT1337#1&2&0&UID256#{e6f07b5f}";
constexpr wchar_t kOtherVirtual[] = L"\\\\?\\DISPLAY#GVD0001#1&3&0&UID1#{e6f07b5f}";

} // namespace

TEST(DriverSetupXml, ModesMonitorsAndSwitches) {
    const std::string xml = generateSettingsXml(2, L"default");
    EXPECT_NE(xml.find("<count>2</count>"), std::string::npos);
    EXPECT_NE(xml.find("<friendlyname>default</friendlyname>"), std::string::npos);
    EXPECT_EQ(countOf(xml, "<resolution>"), 24u);
    for (const auto& [w, h] : {std::pair{1280, 720}, {1366, 768}, {1600, 900}, {1920, 1080}, {1920, 1200},
                               {2560, 1440}, {2560, 1600}, {3840, 2160}}) {
        EXPECT_NE(xml.find(mode(w, h, 60)), std::string::npos) << w << "x" << h;
        EXPECT_NE(xml.find(mode(w, h, 75)), std::string::npos) << w << "x" << h;
        EXPECT_NE(xml.find(mode(w, h, 30)), std::string::npos) << w << "x" << h;
    }
    // The driver prefers the first mode of the list.
    EXPECT_EQ(xml.find("<width>"), xml.find(mode(1920, 1080, 60)));
    EXPECT_EQ(countOf(xml, "g_refresh_rate"), 0u);
    EXPECT_NE(xml.find("<SendLogsThroughPipe>false</SendLogsThroughPipe>"), std::string::npos);
    EXPECT_NE(xml.find("<logging>false</logging>"), std::string::npos);
    EXPECT_NE(xml.find("<HardwareCursor>true</HardwareCursor>"), std::string::npos);
    EXPECT_NE(xml.find("<AlphaCursorSupport>true</AlphaCursorSupport>"), std::string::npos);
    EXPECT_EQ(countOf(xml, "<enabled>true"), 0u);
}

TEST(DriverSetupXml, GpuNameIsEscaped) {
    const std::string xml = generateSettingsXml(1, L"A <B> & C");
    EXPECT_NE(xml.find("<friendlyname>A &lt;B&gt; &amp; C</friendlyname>"), std::string::npos);
    EXPECT_NE(xml.find("<count>1</count>"), std::string::npos);
}

TEST(DriverSetupGpu, ResolvesAgainstTheAdapters) {
    const std::vector<std::wstring> adapters{L"Intel(R) UHD Graphics", L"NVIDIA Quadro P520"};
    EXPECT_EQ(resolveRenderGpu(L"intel(r) uhd graphics", adapters, L""), adapters[0]);
    EXPECT_EQ(resolveRenderGpu(L"default", adapters, adapters[0]), L"default");
    EXPECT_EQ(resolveRenderGpu(L"auto", adapters, adapters[1]), adapters[1]);
    EXPECT_EQ(resolveRenderGpu(L"auto", adapters, L"a removed card"), L"default");
    EXPECT_EQ(resolveRenderGpu(L"auto", adapters, L""), L"default");
    EXPECT_FALSE(resolveRenderGpu(L"Voodoo 2", adapters, L""));
    const std::string xml = generateSettingsXml(2, L"A <B> & C");
    EXPECT_EQ(friendlyNameOf(std::wstring(xml.begin(), xml.end())), L"A <B> & C");
    EXPECT_EQ(friendlyNameOf(L"<nothing/>"), L"");
}

TEST(DriverSetupHardwareId, OnlyTheExactIdMatches) {
    using namespace std::string_literals;
    EXPECT_TRUE(contains(L"Root\\MttVDD\0\0"s));
    EXPECT_TRUE(contains(L"ROOT\\MTTVDD\0\0"s));
    EXPECT_TRUE(contains(L"Other\0root\\mttvdd\0\0"s));
    EXPECT_FALSE(contains(L"Root\\GameViewerIddDriver\0\0"s));
    EXPECT_FALSE(contains(L"MttVDD\0\0"s));
    EXPECT_FALSE(contains(L"Root\\MttVDD2\0\0"s));
    EXPECT_FALSE(contains(L"Root\\MttVD\0\0"s));
    EXPECT_FALSE(contains(L"\0Root\\MttVDD\0\0"s)); // past the end of the list
    EXPECT_FALSE(contains(L""s));
}

TEST(DriverSetupTopology, FilterRemovesOnlyVddPaths) {
    Topology t;
    addPath(t, 1, 0, kPhysical);
    addPath(t, 256, 1920, kVirtual);
    addPath(t, 2, -1920, kOtherVirtual);
    EXPECT_EQ(virtualPathCount(t), 1u);

    const Topology f = withoutVirtualMonitors(t);
    ASSERT_EQ(f.paths.size(), 2u);
    EXPECT_EQ(f.modes.size(), 4u);
    EXPECT_EQ(f.devicePaths[1], kOtherVirtual);
    for (const auto& path : f.paths) {
        ASSERT_LT(path.sourceInfo.modeInfoIdx, f.modes.size());
        ASSERT_LT(path.targetInfo.modeInfoIdx, f.modes.size());
    }
    EXPECT_EQ(f.modes[f.paths[1].sourceInfo.modeInfoIdx].sourceMode.position.x, -1920);
}

TEST(DriverSetupTopology, ClonesShareOneSourceModeAndInvalidIndicesStay) {
    Topology t;
    addPath(t, 1, 0, kPhysical);
    addPath(t, 2, 0, kPhysical);
    t.paths[1].sourceInfo.modeInfoIdx = t.paths[0].sourceInfo.modeInfoIdx;
    t.paths[1].targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
    const Topology f = withoutVirtualMonitors(t);
    EXPECT_EQ(f.modes.size(), 2u);
    EXPECT_EQ(f.paths[0].sourceInfo.modeInfoIdx, f.paths[1].sourceInfo.modeInfoIdx);
    EXPECT_EQ(f.paths[1].targetInfo.modeInfoIdx, DISPLAYCONFIG_PATH_MODE_IDX_INVALID);
}

TEST(DriverSetupTopology, ArrangementComparison) {
    Topology a;
    addPath(a, 1, 0, kPhysical);
    addPath(a, 2, 1920, kPhysical);

    Topology b; // same paths in another order
    addPath(b, 2, 1920, kPhysical);
    addPath(b, 1, 0, kPhysical);
    EXPECT_TRUE(sameArrangement(a, b));

    Topology moved = b;
    moved.modes[0].sourceMode.position.x = -1920;
    EXPECT_FALSE(sameArrangement(a, moved));

    Topology slower = b;
    slower.paths[0].targetInfo.refreshRate = {30, 1};
    EXPECT_FALSE(sameArrangement(a, slower));

    Topology extra = a;
    addPath(extra, 256, 3840, kVirtual);
    EXPECT_FALSE(sameArrangement(a, extra));
    EXPECT_TRUE(sameArrangement(a, withoutVirtualMonitors(extra)));
}

TEST(DriverSetupArguments, Commands) {
    const Options install = parseArguments({L"install"});
    EXPECT_TRUE(install.error.empty());
    EXPECT_EQ(install.command, Command::Install);
    EXPECT_EQ(install.gpu, L"auto");

    const Options all = parseArguments({L"install", L"--gpu", L"NVIDIA GeForce", L"--dry-run",
                                        L"--log", L"a.json", L"--package", L"d"});
    EXPECT_TRUE(all.error.empty());
    EXPECT_EQ(all.gpu, L"NVIDIA GeForce");
    EXPECT_TRUE(all.dryRun);
    EXPECT_EQ(all.logFile, L"a.json");
    EXPECT_EQ(all.packageDir, L"d");

    EXPECT_TRUE(parseArguments({L"uninstall", L"--force"}).force);
    EXPECT_EQ(parseArguments({L"restart"}).command, Command::Restart);
    EXPECT_EQ(parseArguments({L"status"}).command, Command::Status);
    EXPECT_EQ(parseArguments({L"repair"}).command, Command::Install);
    EXPECT_TRUE(parseArguments({L"--help"}).error.empty());
}

TEST(DriverSetupArguments, Errors) {
    for (const std::vector<std::wstring>& args : std::vector<std::vector<std::wstring>>{
             {}, {L"frobnicate"}, {L"install", L"uninstall"}, {L"install", L"--gpu"}, {L"install", L"--monitors", L"2"},
             {L"install", L"--log", L"--dry-run"}, {L"status", L"--gpu", L"x"}}) {
        EXPECT_FALSE(parseArguments(args).error.empty()) << args.size();
    }
}

TEST(DriverSetupService, NameIsTheOneThatIsBuilt) { EXPECT_EQ(toUtf8(kServiceExe), ED_SCREEN_SERVICE_FILE); }

TEST(DriverSetupService, ProgramOfTheNewAndTheOldName) {
    const std::wstring directory = L"C:\\Program Files\\ExtendedDisplay";
    const std::wstring current = directory + L"\\" + kServiceExe;
    const std::wstring old = directory + L"\\ed-screen-service.exe";
    EXPECT_EQ(serviceProgram(L"\"" + current + L"\"", directory), current);
    EXPECT_EQ(serviceProgram(L"\"" + old + L"\"", directory), old);
    // Any case; the path comes back as the registry has it.
    const std::wstring upper = L"C:\\PROGRAM FILES\\EXTENDEDDISPLAY\\ED-SCREEN-SERVICE.EXE";
    EXPECT_EQ(serviceProgram(L"\"" + upper + L"\"", directory), upper);
}

TEST(DriverSetupService, OtherImagePathsAreNotOurs) {
    const std::wstring directory = L"C:\\Program Files\\ExtendedDisplay";
    const std::wstring current = directory + L"\\" + kServiceExe;
    for (const std::wstring& image : std::vector<std::wstring>{
             L"", current, L"\"" + current, L"\"" + current + L"\" --extra",
             L"\"C:\\Temp\\" + std::wstring(kServiceExe) + L"\"", L"\"C:\\Temp\\ed-screen-service.exe\"",
             L"\"" + directory + L"\\other.exe\""}) {
        EXPECT_TRUE(serviceProgram(image, directory).empty()) << toUtf8(image);
    }
}

TEST(DriverSetupPackage, ShippedFilesPassAndATamperedCopyFails) {
    namespace fs = std::filesystem;
    const fs::path source = ED_VDD_PACKAGE_DIR;
    std::wstring error;
    {
        PackageLock lock;
        EXPECT_TRUE(lock.open(source.wstring(), error)) << toUtf8(error);
    }
    const std::wstring folder = L"wifidisplay-driver-setup-test-" + std::to_wstring(GetCurrentProcessId());
    const fs::path copy = fs::temp_directory_path() / folder;
    fs::create_directories(copy);
    for (const auto& file : kPackageFiles) {
        fs::copy_file(source / file.name, copy / file.name, fs::copy_options::overwrite_existing);
    }
    std::ofstream(copy / L"MttVDD.dll", std::ios::binary | std::ios::app) << 'x';
    {
        PackageLock lock;
        EXPECT_FALSE(lock.open(copy.wstring(), error));
        EXPECT_NE(error.find(L"MttVDD.dll"), std::wstring::npos);
    }
    fs::remove(copy / L"MttVDD.cat");
    {
        PackageLock lock;
        EXPECT_FALSE(lock.open(copy.wstring(), error));
    }
    fs::remove_all(copy);
}

TEST(DriverSetupPackage, VersionMatchesTheInf) {
    std::ifstream file(std::filesystem::path(ED_VDD_PACKAGE_DIR) / L"MttVDD.inf", std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    ASSERT_GT(bytes.size(), 2u);
    ASSERT_EQ(static_cast<unsigned char>(bytes[0]), 0xff); // UTF-16 LE
    std::wstring inf((bytes.size() - 2) / 2, L'\0');
    std::memcpy(inf.data(), bytes.data() + 2, inf.size() * sizeof(wchar_t));
    EXPECT_NE(inf.find(std::wstring(L",") + kDriverVersion), std::wstring::npos);
}

namespace {

InstallFacts current() {
    InstallFacts f;
    f.marker = true;
    f.design = kDesign;
    f.modes = kModes;
    f.driverVersion = kDriverVersion;
    f.packagePresent = f.serviceExists = f.serviceImagePresent = true;
    return f;
}

SetupFacts upToDate() {
    SetupFacts f;
    f.install = current();
    f.serviceFileCurrent = f.serviceConfigured = true;
    return f;
}

} // namespace

TEST(DriverSetupState, Classification) {
    using ed::host::DriverState;
    EXPECT_EQ(classify({}), DriverState::NotInstalled);
    EXPECT_EQ(classify(current()), DriverState::Installed);
    auto with = [](auto change) {
        InstallFacts f = current();
        change(f);
        return classify(f);
    };
    // The old installation: our marker, no design value, no service.
    EXPECT_EQ(with([](InstallFacts& f) {
                  f.design.reset();
                  f.serviceExists = f.serviceImagePresent = false;
              }),
              DriverState::UpdateNeeded);
    EXPECT_EQ(with([](InstallFacts& f) { f.driverVersion = L"26.12.3.103"; }), DriverState::UpdateNeeded);
    EXPECT_EQ(with([](InstallFacts& f) { f.design = 0; }), DriverState::Broken); // did not finish
    EXPECT_EQ(with([](InstallFacts& f) { f.serviceExists = false; }), DriverState::Broken);
    EXPECT_EQ(with([](InstallFacts& f) { f.serviceDisabled = true; }), DriverState::Broken);
    EXPECT_EQ(with([](InstallFacts& f) { f.serviceImagePresent = false; }), DriverState::Broken);
    EXPECT_EQ(with([](InstallFacts& f) { f.packagePresent = false; }), DriverState::Broken);
}

TEST(DriverSetupState, CompleteOnlyAfterTheScreenCheck) {
    using ed::host::DriverState;
    // During an installation the value is 0.
    EXPECT_EQ(designAfterCheck(0u, true, false), kDesign);
    EXPECT_EQ(designAfterCheck(0u, false, false), std::nullopt); // stays broken
    EXPECT_EQ(designAfterCheck(0u, false, true), kDesign);       // cannot be checked before the reboot
    // A healthy installation: a passing check writes nothing, a failing one makes it broken.
    EXPECT_EQ(designAfterCheck(kDesign, true, false), std::nullopt);
    EXPECT_EQ(designAfterCheck(kDesign, false, false), 0u);
    // restart does not turn an old installation into a current or broken one.
    EXPECT_EQ(designAfterCheck(std::nullopt, true, false), std::nullopt);
    EXPECT_EQ(designAfterCheck(std::nullopt, false, false), std::nullopt);

    InstallFacts f = current();
    f.design = designAfterCheck(f.design, false, false);
    EXPECT_EQ(classify(f), DriverState::Broken);
    SetupFacts again = upToDate();
    again.install = f;
    const SetupPlan repair = planInstall(again);
    EXPECT_TRUE(repair.writeMarker);
    EXPECT_FALSE(repair.stagePackage || repair.copyService || repair.configureService);
}

TEST(DriverSetupState, AnInstallationWithoutTheModesStaysUsableAndIsOfferedAnUpdate) {
    using ed::host::DriverState;
    InstallFacts f = current();
    EXPECT_FALSE(updateAvailable(f));
    f.modes.reset(); // as 0.2.1 left it
    EXPECT_EQ(classify(f), DriverState::Installed);
    EXPECT_TRUE(updateAvailable(f));
    // Only a usable installation: a broken or older one has its own card.
    f.serviceExists = false;
    EXPECT_FALSE(updateAvailable(f));
    EXPECT_FALSE(updateAvailable(InstallFacts{}));
}

TEST(DriverSetupPlan, AnInstallationWithoutTheModesGetsTheSettingsAndTheMarker) {
    SetupFacts f = upToDate();
    f.install.modes.reset();
    f.settingsChanged = true; // the new settings file differs
    f.serviceRunning = true;
    SetupPlan p = planInstall(f);
    EXPECT_TRUE(p.stopService && p.writeSettings && p.writeMarker);
    EXPECT_FALSE(p.stagePackage || p.copyService || p.configureService || p.removeRootDevices);
    // Settings written but the value missing: still recorded, without stopping anything.
    f.settingsChanged = false;
    p = planInstall(f);
    EXPECT_TRUE(p.writeMarker);
    EXPECT_FALSE(p.changesNothing() || p.stopService || p.writeSettings);
}

TEST(DriverSetupPlan, FreshAndIdempotent) {
    const SetupPlan fresh = planInstall([] {
        SetupFacts f;
        f.settingsChanged = true;
        return f;
    }());
    EXPECT_TRUE(fresh.stagePackage && fresh.writeSettings && fresh.copyService && fresh.configureService &&
                fresh.writeMarker);
    EXPECT_FALSE(fresh.refuse || fresh.stopService || fresh.removeRootDevices || fresh.removePackages);

    SetupFacts again = upToDate();
    again.serviceRunning = true;
    EXPECT_TRUE(planInstall(again).changesNothing());
}

TEST(DriverSetupPlan, MigrationFromTheRootDevice) {
    SetupFacts old;
    old.install.marker = true;
    old.install.driverVersion = kDriverVersion;
    old.rootDevices = 1;
    old.settingsChanged = true; // two monitors become one
    const SetupPlan p = planInstall(old);
    EXPECT_TRUE(p.removeRootDevices && p.stagePackage && p.writeSettings && p.copyService && p.configureService &&
                p.writeMarker);
    EXPECT_FALSE(p.removePackages); // the same driver version stays in the store
    old.oldPackages = {L"oem203.inf"};
    EXPECT_TRUE(planInstall(old).removePackages);

    old.install.marker = false; // another program's
    const SetupPlan refused = planInstall(old);
    EXPECT_TRUE(refused.refuse);
    EXPECT_FALSE(refused.removeRootDevices || refused.writeSettings || refused.stagePackage);
}

TEST(DriverSetupPlan, ARunningOlderServiceIsStoppedAndReplaced) {
    SetupFacts f = upToDate();
    f.serviceRunning = true;
    f.serviceFileCurrent = false;
    const SetupPlan p = planInstall(f);
    EXPECT_TRUE(p.stopService && p.copyService);
    EXPECT_FALSE(p.configureService || p.writeMarker || p.stagePackage);
    f.serviceRunning = false;
    EXPECT_FALSE(planInstall(f).stopService);
    f = upToDate();
    f.install.serviceDisabled = true;
    EXPECT_TRUE(planInstall(f).configureService);
}

TEST(DriverSetupDevices, OnlyOurOwnAreEverMatched) {
    EXPECT_TRUE(isScreenDeviceId(L"SWD\\ExtendedDisplay\\Screen1"));
    EXPECT_TRUE(isScreenDeviceId(L"swd\\EXTENDEDDISPLAY\\SCREEN2"));
    EXPECT_FALSE(isScreenDeviceId(L"SWD\\ExtendedDisplayX\\Screen1"));
    EXPECT_FALSE(isScreenDeviceId(L"ROOT\\DISPLAY\\0000"));
    EXPECT_FALSE(isScreenDeviceId(L"SWD\\GameViewer\\1"));

    for (const wchar_t* name : {L"oem1.inf", L"OEM203.INF"}) EXPECT_TRUE(isPublishedInfName(name));
    for (const wchar_t* name : {L"", L"oem.inf", L"display.inf", L"oem1x.inf", L"oem1.inf.bak", L"..\\oem1.inf"}) {
        EXPECT_FALSE(isPublishedInfName(name));
    }

    std::ifstream file(std::filesystem::path(ED_VDD_PACKAGE_DIR) / L"MttVDD.inf", std::ios::binary);
    const std::string inf((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    EXPECT_TRUE(isVddInf(inf));
    EXPECT_FALSE(isVddInf("[Version]\nCatalogFile=gv.cat\n%d%=x, Root\\GameViewerIddDriver\n"));
    EXPECT_FALSE(isVddInf(""));
}

TEST(DriverSetupPlan, OnlyPublishedPackagesAreListed) {
    std::vector<VddDevice> devices(4);
    devices[0].infName = L"oem12.inf";
    devices[1].infName = L"oem12.inf";
    devices[2].infName = L"display.inf";
    const auto packages = oemPackages(devices);
    ASSERT_EQ(packages.size(), 1u);
    EXPECT_EQ(packages[0], L"oem12.inf");
}

TEST(DriverSetupLog, OneJsonLine) {
    Result r;
    r.command = Command::Install;
    r.exitCode = kRebootRequired;
    r.rebootRequired = true;
    r.message = L"line one\nline two \"quoted\"";
    r.state = ed::host::driverStateName(ed::host::DriverState::Installed);
    r.driverVersion = kDriverVersion;
    const std::string line = toJsonLine(r);
    EXPECT_EQ(line.find('\n'), std::string::npos);
    const auto j = nlohmann::json::parse(line);
    EXPECT_EQ(j["command"], "install");
    EXPECT_EQ(j["ok"], true);
    EXPECT_EQ(j["exitCode"], 3010);
    EXPECT_EQ(j["message"], "line one\nline two \"quoted\"");
    EXPECT_EQ(j["state"], "installed");
    EXPECT_EQ(j["driverVersion"], "11.30.4.434");

    EXPECT_EQ(j["monitors"], 0);

    r.exitCode = kNotOurs;
    EXPECT_EQ(nlohmann::json::parse(toJsonLine(r))["ok"], false);
}
