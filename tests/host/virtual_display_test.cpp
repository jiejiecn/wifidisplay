// SPDX-License-Identifier: GPL-3.0-only
// Placement, slot order and topology merge; with ED_TEST_VDD=1 also live tests with the installed driver.
// The live tests change the desktop of the machine; they remove every virtual screen again.
#include <gtest/gtest.h>

#include <d3d11.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <thread>

#include "ed/host/clock.h"
#include "ed/host/display_topology.h"
#include "ed/host/frame_source.h"
#include "ed/host/gpu.h"
#include "ed/host/screen_protocol.h"
#include "ed/host/virtual_display.h"
#include "placement.h"

using namespace ed::host;
namespace display = ed::display;

namespace {

bool same(const RECT& a, const RECT& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

void expectRect(const RECT& r, LONG x, LONG y, LONG w, LONG h) {
    EXPECT_EQ(r.left, x);
    EXPECT_EQ(r.top, y);
    EXPECT_EQ(r.right - r.left, w);
    EXPECT_EQ(r.bottom - r.top, h);
}

const RECT kPrimary{0, 0, 1920, 1080};
const RECT kAboveLeft{-1080, -1080, 840, 0}; // the second monitor of the development machine

} // namespace

TEST(RefreshRate, FollowsTheFrameRate) {
    EXPECT_EQ(refreshFor(30), 60);
    EXPECT_EQ(refreshFor(60), 60);
    EXPECT_EQ(refreshFor(75), 75);
}

TEST(RefreshRate, FallsBackTo60WhenTheModeCannotBeHad) {
    EXPECT_EQ(usableRefresh(75, true, std::nullopt), 75);
    EXPECT_EQ(usableRefresh(75, true, true), 75);
    EXPECT_EQ(usableRefresh(75, false, std::nullopt), 60); // component without the modes
    EXPECT_EQ(usableRefresh(75, true, false), 60);         // Windows does not list it
    EXPECT_EQ(usableRefresh(60, false, false), 60);
}

TEST(Placement, RightOfTheRightmostTopAlignedWithThePrimary) {
    expectRect(placeScreen({kPrimary}, 1920, 1080, {}), 1920, 0, 1920, 1080);
    expectRect(placeScreen({kPrimary, kAboveLeft}, 2560, 1440, {}), 1920, 0, 2560, 1440);
    expectRect(placeScreen({kPrimary, {1920, 200, 3200, 1224}}, 1920, 1080, {}), 3200, 0, 1920, 1080);
    expectRect(placeScreen({}, 800, 600, {}), 0, 0, 800, 600);
}

TEST(Placement, FollowsARightmostMonitorThatDoesNotReachThePrimaryRow) {
    const RECT above{0, -1200, 2560, 0}; // rightmost, entirely above y = 0
    const RECT r = placeScreen({kPrimary, above}, 1280, 720, {});
    expectRect(r, 2560, -1200, 1280, 720);
    EXPECT_TRUE(fits(r, {kPrimary, above}));
}

TEST(Placement, PortraitMonitors) {
    const RECT portrait{1920, -400, 3000, 1520};
    const RECT r = placeScreen({kPrimary, portrait}, 1920, 1080, {});
    expectRect(r, 3000, 0, 1920, 1080);
    EXPECT_TRUE(fits(r, {kPrimary, portrait}));
}

TEST(Placement, RememberedPlaceOnlyWhileItFits) {
    const std::vector<RECT> others{kPrimary, kAboveLeft};
    expectRect(placeScreen(others, 1920, 1080, POINT{-1920, 0}), -1920, 0, 1920, 1080);
    expectRect(placeScreen(others, 1920, 1080, POINT{1000, 500}), 1920, 0, 1920, 1080); // overlaps
    expectRect(placeScreen(others, 1920, 1080, POINT{5000, 0}), 1920, 0, 1920, 1080);   // gap
    expectRect(placeScreen(others, 1920, 1080, POINT{1920, 1080}), 1920, 0, 1920, 1080); // corner only
}

TEST(Placement, NeverOverlaps) {
    std::vector<RECT> others{kPrimary, kAboveLeft};
    for (int i = 0; i < 4; ++i) {
        const RECT r = placeScreen(others, 1600, 900, POINT{0, 0});
        EXPECT_TRUE(fits(r, others));
        others.push_back(r);
    }
}

TEST(Slots, ByTheDeviceTheMonitorHangsOn) {
    using display::instanceIdOfDevicePath;
    using display::screenSlotOfInstanceId;
    EXPECT_EQ(instanceIdOfDevicePath(
                  L"\\\\?\\DISPLAY#MTT1337#1&21c26d56&0&UID256#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}"),
              L"DISPLAY\\MTT1337\\1&21c26d56&0&UID256");
    EXPECT_EQ(instanceIdOfDevicePath(L""), L"");
    EXPECT_EQ(instanceIdOfDevicePath(L"DISPLAY#MTT1337#1"), L"");
    EXPECT_EQ(screenSlotOfInstanceId(L"SWD\\ExtendedDisplay\\Screen1"), 0);
    EXPECT_EQ(screenSlotOfInstanceId(L"SWD\\EXTENDEDDISPLAY\\SCREEN2"), 1);
    EXPECT_FALSE(screenSlotOfInstanceId(L"SWD\\ExtendedDisplay\\Screen3"));
    EXPECT_FALSE(screenSlotOfInstanceId(L"SWD\\ExtendedDisplay\\Screen12"));
    EXPECT_FALSE(screenSlotOfInstanceId(L"ROOT\\DISPLAY\\0001")); // the old design's device
}

TEST(Monitors, DepartingScreensAreNotPhysicalMonitors) {
    using display::classifyMonitor;
    using display::MonitorKind;
    constexpr std::wstring_view kVirtual = L"\\\\?\\DISPLAY#MTT1337#1&2&0&UID256#{guid}";
    constexpr std::wstring_view kPhysical = L"\\\\?\\DISPLAY#DELA0A4#4&3&0&UID1#{guid}";
    EXPECT_EQ(classifyMonitor(kPhysical, {}), MonitorKind::Normal);
    EXPECT_EQ(classifyMonitor(L"", {}), MonitorKind::Normal); // a monitor without a device path
    EXPECT_EQ(classifyMonitor(kVirtual, {true, 1}), MonitorKind::Screen);
    EXPECT_EQ(classifyMonitor(kVirtual, {true, std::nullopt}), MonitorKind::Normal); // another program's
    EXPECT_EQ(classifyMonitor(kVirtual, {false, std::nullopt}), MonitorKind::Departing);
    EXPECT_EQ(classifyMonitor(std::nullopt, {}), MonitorKind::Departing); // the name is gone
}

namespace {

void addPath(display::Topology& t, UINT32 id, LONG x, const wchar_t* devicePath) {
    DISPLAYCONFIG_PATH_INFO path{};
    path.sourceInfo.id = id;
    path.targetInfo.id = id;
    path.targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
    path.sourceInfo.modeInfoIdx = static_cast<UINT32>(t.modes.size());
    DISPLAYCONFIG_MODE_INFO mode{};
    mode.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE;
    mode.sourceMode = {1920, 1080, DISPLAYCONFIG_PIXELFORMAT_32BPP, {x, 0}};
    t.modes.push_back(mode);
    t.paths.push_back(path);
    t.devicePaths.push_back(devicePath);
}

} // namespace

TEST(TopologyMerge, PhysicalPlusVirtual) {
    display::Topology before;
    addPath(before, 1, 0, L"DEL");
    addPath(before, 2, -1920, L"LEN");
    display::Topology after;
    addPath(after, 1, 500, L"DEL");
    addPath(after, 256, 1920, L"DISPLAY#MTT1337#1");

    const auto merged = display::mergeTopologies(before, display::onlyVirtualMonitors(after));
    ASSERT_EQ(merged.paths.size(), 3u);
    EXPECT_TRUE(display::sameArrangement(display::withoutVirtualMonitors(merged), before));
    EXPECT_EQ(display::virtualPathCount(merged), 1u);
    ASSERT_TRUE(display::sourceModeOf(merged, 2));
    EXPECT_EQ(display::sourceModeOf(merged, 2)->position.x, 1920);
    EXPECT_EQ(merged.paths[2].targetInfo.modeInfoIdx, DISPLAYCONFIG_PATH_MODE_IDX_INVALID);
}

namespace {

// Target ids 1 and 2 are physical monitors, 256 and 257 our screens of slots 0 and 1.
display::AvailableTarget target(UINT32 id) {
    display::AvailableTarget t;
    t.targetId = id;
    if (id >= 256) t.slot = static_cast<int>(id - 256);
    return t;
}

std::vector<UINT32> targetIds(const display::Topology& t) {
    std::vector<UINT32> ids;
    for (const auto& p : t.paths) ids.push_back(p.targetInfo.id);
    return ids;
}

display::Topology layout(std::initializer_list<std::pair<UINT32, LONG>> monitors) {
    display::Topology t;
    for (const auto& [id, x] : monitors) addPath(t, id, x, L"x");
    return t;
}

} // namespace

TEST(LayoutToKeep, EverythingStandingStaysAsWanted) {
    const auto wanted = layout({{1, 0}, {2, -1920}, {257, 1920}});
    const auto current = layout({{1, 0}, {2, -500}, {257, 3000}, {256, 1920}});
    const std::vector<display::AvailableTarget> all{target(1), target(2), target(256), target(257)};
    const auto kept = display::layoutToKeep(wanted, current, all, {0, 1}, 0);
    EXPECT_TRUE(display::sameArrangement(kept, wanted));
}

TEST(LayoutToKeep, NeverAScreenThatIsNotHeldOrNotAvailable) {
    const std::vector<display::AvailableTarget> all{target(1), target(256), target(257)};
    const auto wanted = layout({{1, 0}, {256, 1920}, {257, 3840}});
    // Slot 1 is not ours; slot 0 is the one being arranged and has its own path.
    EXPECT_EQ(targetIds(display::layoutToKeep(wanted, wanted, all, {0}, 0)), std::vector<UINT32>{1});
    // Held, but its device is gone.
    EXPECT_EQ(targetIds(display::layoutToKeep(wanted, wanted, {target(1)}, {0, 1}, 0)), std::vector<UINT32>{1});
    // A screen of the same slot on an adapter that no longer exists.
    display::AvailableTarget recreated = target(256);
    recreated.adapter.LowPart = 7;
    EXPECT_EQ(targetIds(display::layoutToKeep(wanted, wanted, {target(1), recreated}, {0}, 0)),
              std::vector<UINT32>{1});
}

TEST(LayoutToKeep, AnUnpluggedMonitorTakesTheLayoutWindowsMade) {
    const auto wanted = layout({{1, 0}, {2, 1920}, {257, 3840}});
    const auto current = layout({{1, 0}, {257, 1920}}); // Windows closed the gap
    const auto kept = display::layoutToKeep(wanted, current, {target(1), target(257)}, {1}, 0);
    EXPECT_TRUE(display::sameArrangement(kept, current));
    // The primary monitor went and Windows has not caught up: the others stay, one of them at (0,0).
    const auto lost = display::layoutToKeep(wanted, display::Topology{}, {target(2), target(257)}, {1}, 0);
    ASSERT_EQ(targetIds(lost), (std::vector<UINT32>{2, 257}));
    EXPECT_EQ(display::sourceModeOf(lost, 0)->position.x, 0);
    EXPECT_EQ(display::sourceModeOf(lost, 1)->position.x, 1920);
}

TEST(TopologyMerge, SomeMonitorBecomesPrimaryWhenItIsRemoved) {
    display::Topology t;
    addPath(t, 1, -1920, L"DEL");
    addPath(t, 2, -3840, L"LEN");
    display::normalizePrimary(t);
    EXPECT_EQ(display::sourceModeOf(t, 0)->position.x, 0);
    EXPECT_EQ(display::sourceModeOf(t, 1)->position.x, -1920);
}

// ------------------------------------------------------------------------------------------- live
// Need the installed service and driver: wifidisplay-driver-setup install.

namespace {

bool liveEnabled() {
    wchar_t value[8]{};
    return GetEnvironmentVariableW(L"ED_TEST_VDD", value, 8) == 1 && value[0] == L'1';
}

std::vector<MonitorInfo> physicalOf(const std::vector<MonitorInfo>& all) {
    std::vector<MonitorInfo> result;
    for (const auto& m : all)
        if (m.virtualSlot < 0) result.push_back(m);
    return result;
}

void expectUnchanged(const std::vector<MonitorInfo>& before, const std::vector<MonitorInfo>& now) {
    const auto physical = physicalOf(now);
    ASSERT_EQ(physical.size(), before.size());
    for (const auto& b : before) {
        EXPECT_TRUE(std::any_of(physical.begin(), physical.end(), [&b](const MonitorInfo& p) {
            return p.deviceName == b.deviceName && same(p.rect, b.rect) && p.primary == b.primary;
        })) << "monitor at " << b.rect.left << "," << b.rect.top << " changed";
    }
}

// Monitors of screen devices that exist at all, in the desktop or not.
size_t screenMonitors() { return display::screenTargets().size(); }

bool gone(std::uint64_t timeoutUs = 10'000'000, DWORD pollMs = 50) {
    const std::uint64_t end = qpcNowUs() + timeoutUs;
    while (screenMonitors() != 0 && qpcNowUs() < end) Sleep(pollMs);
    return screenMonitors() == 0;
}

unsigned long long msSince(std::uint64_t start) {
    return static_cast<unsigned long long>((qpcNowUs() - start) / 1000);
}

// A process of this executable that holds one screen until it is killed.
struct Holder {
    PROCESS_INFORMATION process{};
    bool shown = false;

    Holder() {
        const std::wstring ready = L"Local\\ed-vdd-test-ready-" + std::to_wstring(GetCurrentProcessId());
        const HANDLE event = CreateEventW(nullptr, TRUE, FALSE, ready.c_str());
        wchar_t exe[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring command = L"\"" + std::wstring(exe) + L"\" --hold-screen " + ready;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        if (event && CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                                    &startup, &process)) {
            const HANDLE either[2] = {event, process.hProcess};
            shown = WaitForMultipleObjects(2, either, FALSE, 20000) == WAIT_OBJECT_0;
        }
        if (event) CloseHandle(event);
    }
    void kill() {
        if (!process.hProcess) return;
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 5000);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        process = {};
    }
    ~Holder() { kill(); }
};

// The process of the running service; 0 when it does not run.
DWORD servicePid() {
    DWORD pid = 0;
    const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) return 0;
    if (const SC_HANDLE service = OpenServiceW(manager, ed::screens::kServiceName, SERVICE_QUERY_STATUS)) {
        SERVICE_STATUS_PROCESS status{};
        DWORD size = 0;
        if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&status), sizeof(status),
                                 &size)) {
            pid = status.dwProcessId;
        }
        CloseServiceHandle(service);
    }
    CloseServiceHandle(manager);
    return pid;
}

class VddLive : public ::testing::Test {
protected:
    void SetUp() override {
        if (!liveEnabled()) GTEST_SKIP() << "set ED_TEST_VDD=1 to change the desktop of this machine";
        const auto backend = createVddBackend();
        if (backend->slots() < 2) GTEST_SKIP() << "the screen component is not installed";
        ASSERT_EQ(screenMonitors(), 0u) << "another program is using the screens";
        before_ = backend->monitors();
        ran_ = true;
    }
    // A backend removes its screens when it is destroyed, so nothing is left even after a failure.
    void TearDown() override {
        if (!ran_) return;
        EXPECT_TRUE(gone());
        const auto backend = createVddBackend();
        expectUnchanged(before_, backend->monitors());
    }
    std::vector<MonitorInfo> before_;
    bool ran_ = false;
};

} // namespace

TEST_F(VddLive, AddAndRemoveTenTimes) {
    const auto backend = createVddBackend();
    for (int i = 0; i < 10; ++i) {
        const int slot = i % 2;
        std::string error;
        std::uint64_t start = qpcNowUs();
        const auto screen = backend->add(slot, 1920, 1080, 60, &error);
        ASSERT_TRUE(screen) << error;
        const auto addMs = msSince(start);
        EXPECT_EQ(screen->width, 1920);
        EXPECT_EQ(screen->refreshHz, 60);
        for (const auto& m : before_) EXPECT_FALSE(overlaps(screen->rect, m.rect));
        const auto outputs = enumerateOutputs();
        EXPECT_TRUE(std::any_of(outputs.begin(), outputs.end(),
                                [&](const OutputInfo& o) { return o.deviceName == screen->deviceName; }));
        expectUnchanged(before_, backend->monitors());
        start = qpcNowUs();
        backend->remove(slot);
        std::printf("cycle %d slot %d: add %llu ms, remove %llu ms\n", i, slot, addMs, msSince(start));
        EXPECT_FALSE(backend->find(slot));
        EXPECT_EQ(screenMonitors(), 0u);
        expectUnchanged(before_, backend->monitors());
        if (HasFailure()) break;
    }
}

TEST_F(VddLive, ModeChangeSecondClientAndRememberedPlace) {
    std::vector<RECT> physical;
    for (const auto& m : before_) physical.push_back(m.rect);
    const auto primary = std::find_if(before_.begin(), before_.end(), [](const MonitorInfo& m) { return m.primary; });
    ASSERT_NE(primary, before_.end());
    // Left of the primary, 100 px lower: not where a new screen would go.
    const POINT wanted{-1920, 100};
    VirtualDisplayOptions options;
    if (fits({wanted.x, wanted.y, wanted.x + 1920, wanted.y + 1080}, physical)) options.positions[0] = wanted;
    const bool remembered = !options.positions.empty();
    const auto backend = createVddBackend(std::move(options));
    std::string error;
    const auto screen = backend->add(0, 1920, 1080, 60, &error);
    ASSERT_TRUE(screen) << error;
    if (remembered) {
        EXPECT_EQ(screen->rect.left, wanted.x);
        EXPECT_EQ(screen->rect.top, wanted.y);
    }
    const auto other = createVddBackend();
    EXPECT_FALSE(other->add(1, 1280, 720, 60, &error));
    other->removeAll();
    other->remove(0);
    EXPECT_EQ(screenMonitors(), 1u);

    const std::uint64_t start = qpcNowUs();
    ASSERT_TRUE(backend->setMode(0, 1280, 720, 60, &error)) << error;
    std::printf("setMode %llu ms\n", msSince(start));
    const auto smaller = backend->find(0);
    ASSERT_TRUE(smaller);
    EXPECT_EQ(smaller->width, 1280);
    expectUnchanged(before_, backend->monitors());
}

// A second screen comes and goes while the first is captured: how long does the capture stall?
TEST_F(VddLive, SecondScreenWhileTheFirstIsCaptured) {
    const auto backend = createVddBackend();
    std::string error;
    const auto first = backend->add(0, 1920, 1080, 60, &error);
    ASSERT_TRUE(first) << error;
    const auto outputs = enumerateOutputs();
    const auto output = std::find_if(outputs.begin(), outputs.end(),
                                     [&](const OutputInfo& o) { return o.deviceName == first->deviceName; });
    ASSERT_NE(output, outputs.end());
    auto source = createDxgiFrameSource();
    ASSERT_TRUE(source->start(*output, &error)) << error;

    std::atomic<bool> stop{false};
    std::atomic<std::uint64_t> longestUs{0}, frames{0};
    std::thread capture([&] {
        std::uint64_t last = qpcNowUs();
        while (!stop) {
            const auto frame = source->acquire(16);
            const std::uint64_t now = qpcNowUs();
            if (frame) {
                longestUs = std::max<std::uint64_t>(longestUs, now - last);
                last = now;
                ++frames;
            }
            Sleep(1);
        }
        longestUs = std::max<std::uint64_t>(longestUs, qpcNowUs() - last);
    });
    Sleep(1000);
    const auto quiet = longestUs.exchange(0);
    const auto second = backend->add(1, 1920, 1080, 60, &error);
    Sleep(1500);
    const auto whileAdding = longestUs.exchange(0);
    backend->remove(1);
    Sleep(1500);
    const auto whileRemoving = longestUs.load();
    stop = true;
    capture.join();
    ASSERT_TRUE(second) << error;
    EXPECT_GT(frames.load(), 0u);
    std::printf("longest gap between frames: %llu ms alone, %llu ms while adding, %llu ms while removing\n",
                static_cast<unsigned long long>(quiet / 1000), static_cast<unsigned long long>(whileAdding / 1000),
                static_cast<unsigned long long>(whileRemoving / 1000));
    EXPECT_LT(whileAdding, 5'000'000u);
    EXPECT_LT(whileRemoving, 5'000'000u);
}

TEST_F(VddLive, KillingTheClientRemovesItsScreen) {
    Holder holder;
    ASSERT_TRUE(holder.shown) << "the child did not show its screen";
    ASSERT_EQ(screenMonitors(), 1u);
    const std::uint64_t killed = qpcNowUs();
    holder.kill();
    EXPECT_TRUE(gone());
    std::printf("screen gone %llu ms after the client was killed\n", msSince(killed));
}

// The dead client's screen is still on its way out when the next one is asked for. The service removes it
// by other means when it dies itself, which needs elevation to try.
TEST_F(VddLive, AddRightAfterAScreenDied) {
    const auto backend = createVddBackend();
    for (int round = 0; round < 10; ++round) {
        Holder holder;
        ASSERT_TRUE(holder.shown) << "round " << round;
        holder.kill();
        // Even rounds: a little later each time. Odd: as soon as no screen monitor is listed any more.
        if (round % 2) {
            ASSERT_TRUE(gone(10'000'000, 1));
        } else {
            Sleep(static_cast<DWORD>(round) * 25);
        }
        std::string error;
        std::optional<VirtualScreen> screen;
        const std::uint64_t start = qpcNowUs();
        // The service may not have noticed the death yet and then says "in use".
        do {
            screen = backend->add(0, 1920, 1080, 60, &error);
        } while (!screen && error.find("owns") != std::string::npos && qpcNowUs() < start + 2'000'000);
        std::printf("round %d: add %s after %llu ms\n", round, screen ? "ok" : error.c_str(), msSince(start));
        EXPECT_TRUE(screen) << error;
        expectUnchanged(before_, backend->monitors());
        backend->remove(0);
        ASSERT_TRUE(gone());
        if (HasFailure()) break;
    }
}

// What a path of a screen that has gone does to SetDisplayConfig (validated only, nothing is applied), and
// that such a path is not held on to.
TEST_F(VddLive, ALayoutWithADeadScreenIsNotHeldOnTo) {
    const auto validate = [](display::Topology t) {
        return SetDisplayConfig(static_cast<UINT32>(t.paths.size()), t.paths.data(),
                                static_cast<UINT32>(t.modes.size()), t.modes.data(),
                                SDC_VALIDATE | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES);
    };
    display::Topology stale;
    std::wstring error;
    {
        Holder holder;
        ASSERT_TRUE(holder.shown);
        Sleep(700);
        ASSERT_TRUE(display::queryActiveTopology(stale, error));
    }
    ASSERT_TRUE(gone());
    Sleep(500);
    EXPECT_EQ(validate(stale), ERROR_INVALID_PARAMETER);
    display::Topology current;
    ASSERT_TRUE(display::queryActiveTopology(current, error));
    const auto kept = display::layoutToKeep(stale, current, display::availableTargets(), {}, 0);
    EXPECT_EQ(display::virtualPathCount(kept), 0u);
    EXPECT_EQ(validate(kept), ERROR_SUCCESS);
}

// Killing the service needs an elevated test run.
TEST_F(VddLive, ADeadServiceIsStartedAgain) {
    const auto backend = createVddBackend();
    std::string error;
    ASSERT_TRUE(backend->add(0, 1920, 1080, 60, &error)) << error;
    const DWORD pid = servicePid();
    ASSERT_NE(pid, 0u);
    const HANDLE service = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    if (!service) GTEST_SKIP() << "run elevated to kill the service";
    TerminateProcess(service, 1);
    WaitForSingleObject(service, 5000);
    CloseHandle(service);
    EXPECT_TRUE(gone()) << "the screen outlived the service";
    EXPECT_FALSE(backend->find(0));
    const std::uint64_t start = qpcNowUs();
    ASSERT_TRUE(backend->add(0, 1920, 1080, 60, &error)) << error;
    std::printf("screen back %llu ms after asking again\n", msSince(start));
    EXPECT_NE(servicePid(), pid);
    expectUnchanged(before_, backend->monitors());
}

int main(int argc, char** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc == 3 && std::string(argv[1]) == "--hold-screen") {
        const std::string name = argv[2];
        const HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, std::wstring(name.begin(), name.end()).c_str());
        const auto backend = createVddBackend();
        std::string error;
        if (!ready || !backend->add(0, 1920, 1080, 60, &error)) return 1;
        SetEvent(ready);
        Sleep(30000); // the parent kills this process long before
        return 0;
    }
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
