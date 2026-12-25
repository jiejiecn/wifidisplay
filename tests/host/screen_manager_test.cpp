// SPDX-License-Identifier: GPL-3.0-only
// ScreenManager with a fake session, a fake virtual display and an injected clock. No sockets, no screens.
#include <gtest/gtest.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <deque>
#include <filesystem>
#include <map>

#include "ed/host/screen_manager.h"
#include "ed/net/control_channel.h"
#include "ed/proto/control_messages.h"
#include "ed/util/json_file.h"

namespace {

#ifndef _WIN32
unsigned long GetCurrentProcessId() { return static_cast<unsigned long>(getpid()); }
#endif

using namespace ed::host;
namespace net = ed::net;
namespace crypto = ed::crypto;
namespace discovery = ed::discovery;

constexpr net::Endpoint kA{0xC0A80115, 47800}, kB{0xC0A80116, 47800}, kC{0xC0A80117, 47800};

crypto::Key32 keyOf(const std::string& id) {
    crypto::Key32 key{};
    for (std::size_t i = 0; i < key.size(); ++i) key[i] = static_cast<std::uint8_t>(id[i % id.size()] + i);
    return key;
}

struct FakeSession;
struct World {
    std::deque<std::function<void()>> posted;
    std::vector<FakeSession*> alive;
    FakeSession* last = nullptr;
    int created = 0;
    std::uint64_t now = 1'000'000;
    std::vector<bool> browsing;

    // fake virtual display
    int slots = 2;
    bool failAdd = false;
    std::map<int, std::pair<int, int>> desktop;  // slot -> mode
    std::map<int, int> hz;                       // slot -> refresh rate last asked for
    std::vector<std::string> log;

    void pump() {
        while (!posted.empty()) {
            auto task = std::move(posted.front());
            posted.pop_front();
            task();
        }
    }
};

struct FakeSession final : ISession {
    FakeSession(World& w, SessionOptions o) : world(w), options(std::move(o)) {
        world.alive.push_back(this);
        world.last = this;
        ++world.created;
    }
    ~FakeSession() override { std::erase(world.alive, this); }
    void start(const net::Endpoint& to, const DeviceIdentity&, const StreamSettings& s,
               const SessionAuth& a) override {
        address = to;
        settings = s;
        auth = a;
    }
    void update(const StreamSettings& s) override {
        settings = s;
        ++updates;
    }
    void retarget(const std::wstring& to) override {
        retargets.push_back(to);
        output = to;
    }
    void requestStop() override { stopRequested = true; }
    void stop() override { stopRequested = true; }

    // ---- what the display does
    void report(SessionStatus s) {
        options.onStatus(s);
        world.pump();
    }
    SessionStatus authenticate(const std::string& id) {
        SessionStatus s;
        s.state = SessionState::Connecting;
        s.peerId = id;
        s.peerName = "name of " + id;
        const auto known = options.knownDisplayKey(id);
        if (auth.code) {
            EXPECT_TRUE(options.storeDisplay({id, s.peerName, keyOf(id)}));
            s.newlyPaired = true;
        } else {
            EXPECT_TRUE(known) << "a fake display was accepted without pairing";
        }
        s.authenticated = true;
        report(s);
        return s;
    }
    void stream(const std::string& id) {
        SessionStatus s = authenticate(id);
        s.state = SessionState::Streaming;
        if (options.prepareOutput) s.output = options.prepareOutput();
        output = s.output;
        report(s);
    }
    void fail(SessionError error, const std::string& bye = {}) {
        SessionStatus s;
        s.state = SessionState::Failed;
        s.error = error;
        s.byeReason = bye;
        report(s);
    }

    World& world;
    SessionOptions options;
    net::Endpoint address;
    StreamSettings settings;
    SessionAuth auth;
    std::wstring output;
    std::vector<std::wstring> retargets;
    int updates = 0;
    bool stopRequested = false;
};

struct FakeBackend final : IVirtualDisplayBackend {
    explicit FakeBackend(World& w) : world(w) {}
    int slots() override { return world.slots; }
    std::optional<VirtualScreen> add(int slot, int w, int h, int hz, std::string* err) override {
        world.log.push_back("add " + std::to_string(slot));
        if (world.failAdd) {
            if (err) *err = "no output";
            return std::nullopt;
        }
        world.desktop[slot] = {w, h};
        world.hz[slot] = hz;
        return find(slot);
    }
    bool setMode(int slot, int w, int h, int hz, std::string*) override {
        world.log.push_back("mode " + std::to_string(slot));
        world.hz[slot] = hz;
        world.desktop[slot] = {w, h};
        return true;
    }
    void remove(int slot) override {
        world.log.push_back("remove " + std::to_string(slot));
        world.desktop.erase(slot);
    }
    void removeAll() override {
        world.log.push_back("removeAll");
        world.desktop.clear();
    }
    std::optional<VirtualScreen> find(int slot) override {
        if (!world.desktop.count(slot)) return std::nullopt;
        VirtualScreen s;
        s.slot = slot;
        s.deviceName = L"VIRTUAL" + std::to_wstring(slot);
        return s;
    }
    std::vector<MonitorInfo> monitors() override { return {}; }
    World& world;
};

class Screens : public ::testing::Test {
protected:
    void SetUp() override {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        dir = std::filesystem::temp_directory_path() /
              ("ed-screens-" + std::to_string(GetCurrentProcessId()) + "-" + info->name());
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
    }
    void TearDown() override {
        manager.reset();
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    ScreenManager& open() {
        manager.reset();
        ScreenManagerOptions o;
        o.dataDir = dir;
        o.self = {"host-id", "PC", crypto::Identity(crypto::Key32{1})};
        o.createSession = [this](SessionOptions s) { return std::make_unique<FakeSession>(world, std::move(s)); };
        o.post = [this](std::function<void()> task) { world.posted.push_back(std::move(task)); };
        o.clockMs = [this] { return world.now; };
        o.createBackend = [this](VirtualDisplayOptions) { return std::make_unique<FakeBackend>(world); };
        o.setBrowsing = [this](bool on) { world.browsing.push_back(on); };
        o.executor = [](std::function<void()> task) { task(); };
        manager = std::make_unique<ScreenManager>(std::move(o));
        world.pump();
        return *manager;
    }

    ScreenManager::Started request(const net::Endpoint& address, const char* code = "123456") {
        AttemptRequest r;
        r.address = address;
        if (code) r.code = code;
        return manager->connectAddress(r);
    }
    // Pairs and streams; returns the screen id.
    int pair(const std::string& id, const net::Endpoint& address) {
        const auto started = request(address);
        EXPECT_EQ(started.result, ConnectResult::Started);
        world.last->stream(id);
        return manager->attempt(started.attempt).screenId;
    }
    Screen screen(int id) { return manager->screen(id).value_or(Screen{}); }
    void wait(std::uint64_t ms) {
        world.now += ms;
        manager->tick();
        world.pump();
    }

    static net::DiscoveredDevice device(const std::string& id, const net::Endpoint& at,
                                        discovery::DeviceState state = discovery::DeviceState::Paired) {
        net::DiscoveredDevice d;
        d.info.id = id;
        d.info.name = id;
        d.info.protocol = ed::proto::kProtocolVersion;
        d.info.state = state;
        d.info.port = at.port;
        d.endpoint = at;
        return d;
    }

    World world;
    std::filesystem::path dir;
    std::unique_ptr<ScreenManager> manager;
};

TEST_F(Screens, PairingSavesTheScreenOnItsOwnVirtualScreen) {
    open();
    const auto started = request(kA);
    ASSERT_EQ(started.result, ConnectResult::Started);
    EXPECT_TRUE(manager->attempt(started.attempt).busy);
    EXPECT_TRUE(manager->screens().empty());  // nothing is saved before the handshake
    ASSERT_TRUE(world.last->auth.code);
    world.last->stream("tv");

    const Attempt a = manager->attempt(started.attempt);
    EXPECT_TRUE(a.succeeded);
    EXPECT_FALSE(a.busy);
    const Screen s = screen(a.screenId);
    EXPECT_EQ(s.state, LinkState::Connected);
    EXPECT_EQ(s.name, "name of tv");
    EXPECT_TRUE(s.virtualScreen);
    EXPECT_EQ(s.slot, 0);
    EXPECT_EQ(world.last->output, L"VIRTUAL0");
    EXPECT_TRUE(manager->trusted("tv"));
    EXPECT_EQ(world.desktop.at(0), (std::pair{1920, 1080}));
}

TEST_F(Screens, FailedPairingLeavesNothing) {
    open();
    const auto started = request(kA, "000000");
    world.last->fail(SessionError::WrongCode);
    EXPECT_EQ(manager->attempt(started.attempt).error, SessionError::WrongCode);
    EXPECT_FALSE(manager->attempt(started.attempt).busy);
    EXPECT_TRUE(manager->screens().empty());
    EXPECT_TRUE(world.desktop.empty());
}

TEST_F(Screens, ReconnectsAfterOneTwoFiveAndTenSeconds) {
    open();
    const int id = pair("tv", kA);
    world.last->fail(SessionError::ConnectionLost);
    for (const std::uint64_t delay : {1000u, 2000u, 5000u, 10000u, 10000u}) {
        EXPECT_EQ(screen(id).state, LinkState::Reconnecting);
        const int before = world.created;
        wait(delay - 1);
        EXPECT_EQ(world.created, before);
        wait(1);
        ASSERT_EQ(world.created, before + 1) << delay;
        EXPECT_EQ(world.last->auth.expectedPeerId, "tv");
        EXPECT_FALSE(world.last->auth.requireAutoConnect);
        world.last->fail(SessionError::ConnectFailed);
    }
    wait(10000);
    world.last->stream("tv");
    EXPECT_EQ(screen(id).state, LinkState::Connected);
    // The next interruption starts over.
    world.last->fail(SessionError::ConnectionLost);
    const int before = world.created;
    wait(1000);
    EXPECT_EQ(world.created, before + 1);
}

TEST_F(Screens, ErrorsThatAreNotRetried) {
    open();
    const int id = pair("tv", kA);
    for (const SessionError error : {SessionError::NotPaired, SessionError::NotOwner, SessionError::VersionMismatch}) {
        world.last->fail(SessionError::ConnectionLost);
        wait(1000);
        world.last->fail(error);
        EXPECT_EQ(screen(id).state, LinkState::Disconnected);
        EXPECT_EQ(screen(id).error, error);
        EXPECT_FALSE(screen(id).wasConnected);
        EXPECT_TRUE(world.desktop.empty());
        const int before = world.created;
        wait(60000);
        EXPECT_EQ(world.created, before);
        ASSERT_EQ(manager->connect(id), ConnectResult::Started);
        world.last->stream("tv");
    }
}

TEST_F(Screens, OnlyTheDisplaysExitByeIsRetried) {
    open();
    const int id = pair("tv", kA);
    world.last->fail(SessionError::PeerClosed, kDisplayClosedReason);
    EXPECT_EQ(screen(id).state, LinkState::Reconnecting);
    wait(1000);
    world.last->stream("tv");
    world.last->fail(SessionError::PeerClosed, "unpaired");
    EXPECT_EQ(screen(id).state, LinkState::Disconnected);
}

TEST_F(Screens, AFirstConnectionThatFailsIsNotRetried) {
    open();
    const int id = pair("tv", kA);
    manager->disconnect(id);
    ASSERT_EQ(manager->connect(id), ConnectResult::Started);
    world.last->fail(SessionError::ConnectFailed);
    EXPECT_EQ(screen(id).state, LinkState::Disconnected);
    EXPECT_EQ(screen(id).error, SessionError::ConnectFailed);
}

TEST_F(Screens, TheUserStopsWhileItWaits) {
    open();
    const int id = pair("tv", kA);
    world.last->fail(SessionError::ConnectionLost);
    manager->disconnect(id);
    EXPECT_EQ(screen(id).state, LinkState::Disconnected);
    EXPECT_FALSE(screen(id).wasConnected);
    EXPECT_TRUE(world.desktop.empty());
    const int before = world.created;
    wait(60000);
    EXPECT_EQ(world.created, before);
}

TEST_F(Screens, DiscoveryBringsTheNewAddress) {
    open();
    const int id = pair("tv", kA);
    EXPECT_TRUE(world.browsing.empty());  // nothing to look for
    world.last->fail(SessionError::ConnectionLost);
    ASSERT_FALSE(world.browsing.empty());
    EXPECT_TRUE(world.browsing.back());
    wait(1000);
    world.last->fail(SessionError::ConnectFailed);
    const int before = world.created;
    manager->devicesChanged({device("tv", kB)});
    ASSERT_EQ(world.created, before + 1);  // at once, not after the delay
    EXPECT_EQ(world.last->address, kB);
    EXPECT_EQ(screen(id).address, kB);
    world.last->stream("tv");
    EXPECT_FALSE(world.browsing.back());
    manager->setPageBrowsing(true);
    EXPECT_TRUE(world.browsing.back());
    manager->setPageBrowsing(false);
    EXPECT_FALSE(world.browsing.back());
}

TEST_F(Screens, TwoAtOnceAndNoThird) {
    open();
    const int a = pair("tv", kA), b = pair("tablet", kB);
    EXPECT_EQ(screen(a).state, LinkState::Connected);
    EXPECT_EQ(screen(b).state, LinkState::Connected);
    EXPECT_EQ(screen(a).slot, 0);
    EXPECT_EQ(screen(b).slot, 1);
    EXPECT_EQ(world.desktop.size(), 2u);
    const int before = world.created;
    EXPECT_EQ(request(kC).result, ConnectResult::LimitReached);
    EXPECT_EQ(world.created, before);
    EXPECT_EQ(request(kA).result, ConnectResult::AlreadyConnected);
    // A screen that reconnects still counts.
    world.alive.back()->fail(SessionError::ConnectionLost);
    EXPECT_EQ(request(kC).result, ConnectResult::LimitReached);
}

TEST_F(Screens, AnUnsavedAttemptCountsTowardsTheLimit) {
    open();
    pair("tv", kA);
    const int tablet = pair("tablet", kB);
    manager->disconnect(tablet);
    EXPECT_EQ(manager->activeCount(), 1);
    ASSERT_EQ(request(kC).result, ConnectResult::Started);  // still connecting
    EXPECT_EQ(manager->screens().size(), 2u);
    EXPECT_EQ(manager->activeCount(), kMaxConnections);
    const int before = world.created;
    EXPECT_EQ(manager->connect(tablet), ConnectResult::LimitReached);
    EXPECT_EQ(world.created, before);
}

TEST_F(Screens, EveryScreenKeepsItsSlot) {
    open();
    const int a = pair("tv", kA), b = pair("tablet", kB);
    manager->disconnect(a);
    manager->disconnect(b);
    ASSERT_EQ(manager->connect(b), ConnectResult::Started);
    world.last->stream("tablet");
    EXPECT_EQ(world.last->output, L"VIRTUAL1");
    ASSERT_EQ(manager->connect(a), ConnectResult::Started);
    world.last->stream("tv");
    EXPECT_EQ(world.last->output, L"VIRTUAL0");

    open();  // and after a restart
    ASSERT_EQ(manager->screens().size(), 2u);
    ASSERT_EQ(manager->connect(manager->screens()[1].id), ConnectResult::Started);
    world.last->stream("tablet");
    EXPECT_EQ(world.last->output, L"VIRTUAL1");

    // A third screen borrows a free slot.
    const int c = pair("projector", kC);
    EXPECT_EQ(screen(c).slot, 0);
}

TEST_F(Screens, TheVirtualScreenStaysThirtySecondsWhileReconnecting) {
    open();
    const int id = pair("tv", kA);
    world.last->fail(SessionError::ConnectionLost);
    wait(29999);
    EXPECT_EQ(world.desktop.size(), 1u);
    wait(1);
    EXPECT_TRUE(world.desktop.empty());
    EXPECT_EQ(screen(id).state, LinkState::Reconnecting);
    wait(10000);
    world.last->stream("tv");  // and comes back with the connection
    EXPECT_EQ(world.desktop.size(), 1u);
}

TEST_F(Screens, DisconnectingAndEndingRemoveTheScreen) {
    open();
    const int id = pair("tv", kA);
    manager->disconnect(id);
    EXPECT_TRUE(world.desktop.empty());
    ASSERT_EQ(manager->connect(id), ConnectResult::Started);
    world.last->stream("tv");
    manager->shutdown();
    EXPECT_TRUE(world.desktop.empty());
    EXPECT_EQ(world.log.back(), "removeAll");
}

TEST_F(Screens, TheRefreshRateFollowsTheFrameRate) {
    open();
    const int id = pair("tv", kA);
    EXPECT_EQ(world.hz.at(0), 60);  // the default is 60 frames
    const auto modes = [&] { return std::count(world.log.begin(), world.log.end(), "mode 0"); };
    ScreenSettings s = screen(id).settings;
    s.fps = 30;
    manager->setSettings(id, s);
    EXPECT_EQ(modes(), 0);  // 30 frames are on a 60 Hz screen too
    s.fps = 75;
    manager->setSettings(id, s);
    EXPECT_EQ(modes(), 1);
    EXPECT_EQ(world.hz.at(0), 75);
    // Added again at the same rate, after it was taken away and on the next connection.
    world.desktop.clear();
    world.hz.clear();
    manager->refreshDisplays();
    world.pump();
    EXPECT_EQ(world.hz.at(0), 75);
    manager->disconnect(id);
    world.hz.clear();
    ASSERT_EQ(manager->connect(id), ConnectResult::Started);
    world.last->stream("tv");
    EXPECT_EQ(world.hz.at(0), 75);
    s.fps = 60;
    manager->setSettings(id, s);
    EXPECT_EQ(world.hz.at(0), 60);
}

TEST_F(Screens, PausedScreensComeBackAfterwardsAndAreNotCountedAsSwitchedOff) {
    open();
    const int id = pair("tv", kA);
    // More rounds than a screen that Windows switches off survives (kMaxReadds).
    for (int round = 0; round < 5; ++round) {
        manager->setScreensPaused(true);
        world.desktop.clear();  // the installer stops the service
        manager->refreshDisplays();
        world.pump();
        wait(5000);
        EXPECT_TRUE(world.desktop.empty()) << round;
        manager->setScreensPaused(false);
        world.pump();
        EXPECT_EQ(world.desktop.size(), 1u) << round;
    }
    EXPECT_FALSE(screen(id).screenClosed);
}

TEST_F(Screens, WithoutDriverOrOutputThePrimaryScreenIsShown) {
    world.slots = 0;
    open();
    EXPECT_FALSE(manager->driverAvailable());
    const int id = pair("tv", kA);
    EXPECT_EQ(screen(id).state, LinkState::Connected);
    EXPECT_FALSE(screen(id).virtualScreen);
    EXPECT_FALSE(screen(id).screenFailed);
    EXPECT_TRUE(world.last->output.empty());

    manager->disconnect(id);
    world.slots = 2;
    world.failAdd = true;
    manager->refreshDisplays();
    world.pump();
    EXPECT_TRUE(manager->driverAvailable());
    ASSERT_EQ(manager->connect(id), ConnectResult::Started);
    world.last->stream("tv");
    EXPECT_EQ(screen(id).state, LinkState::Connected);
    EXPECT_TRUE(screen(id).screenFailed);
    EXPECT_TRUE(world.last->output.empty());
}

TEST_F(Screens, SettingsReachTheSessionAndTheVirtualScreen) {
    open();
    const int id = pair("tv", kA);
    ScreenSettings s = screen(id).settings;
    s.width = 1280;
    s.height = 720;
    s.encrypt = true;
    manager->setSettings(id, s);
    EXPECT_EQ(world.last->settings.width, 1280);
    EXPECT_TRUE(world.last->settings.encrypt);
    EXPECT_EQ(world.desktop.at(0), (std::pair{1280, 720}));
    open();
    EXPECT_EQ(manager->screens().at(0).settings, s);
}

TEST_F(Screens, ConnectsAgainAtStartWhatWasConnected) {
    open();
    pair("tv", kA);
    const int b = pair("tablet", kB);
    manager->disconnect(b);
    manager->shutdown();

    open();
    const int before = world.created;
    manager->autoConnect();
    ASSERT_EQ(world.created, before + 1);
    EXPECT_EQ(world.last->address, kA);
    EXPECT_TRUE(world.last->auth.requireAutoConnect);
    // Not there yet: tried again, still as an automatic connection.
    world.last->fail(SessionError::ConnectFailed);
    wait(1000);
    EXPECT_TRUE(world.last->auth.requireAutoConnect);
    // The display only takes manual connections: given up silently.
    world.last->fail(SessionError::ManualOnly);
    const Screen s = manager->screens().at(0);
    EXPECT_EQ(s.state, LinkState::Disconnected);
    EXPECT_EQ(s.error, SessionError::None);
}

namespace {
nlohmann::json storedScreen(const char* id, const char* address, int fps, int kbps) {
    return {{"id", id}, {"name", id}, {"address", address}, {"fps", fps}, {"kbps", kbps}, {"keep_screen", true}};
}
}  // namespace

TEST_F(Screens, TheOldDefaultRatesAreMigratedOnce) {
    const nlohmann::json old = {{"devices",
                                 {storedScreen("a", "192.168.1.21:47800", 30, 8000),
                                  storedScreen("b", "192.168.1.22:47800", 30, 12000),
                                  storedScreen("c", "192.168.1.23:47800", 24, 8000)}}};
    ASSERT_TRUE(ed::util::saveJson(dir / L"host.json", old));
    open();
    const auto rates = [&](std::size_t i) {
        const ScreenSettings s = manager->screens().at(i).settings;
        return std::pair{s.fps, s.kbps};
    };
    EXPECT_EQ(rates(0), (std::pair{60, 10000}));  // exactly the old default
    EXPECT_EQ(rates(1), (std::pair{30, 12000}));  // chosen: kept
    EXPECT_EQ(rates(2), (std::pair{30, 8000}));   // 24 is no longer offered
    // Written back at once, with the number and without the dropped option.
    const auto stored = ed::util::loadJson(dir / L"host.json");
    ASSERT_TRUE(stored);
    EXPECT_EQ((*stored)["defaults"], kSettingsDefaults);
    EXPECT_FALSE((*stored)["devices"][0].contains("keep_screen"));

    // Choosing the old values afterwards sticks.
    ScreenSettings chosen = manager->screens().at(0).settings;
    chosen.fps = 30;
    chosen.kbps = 8000;
    manager->setSettings(manager->screens().at(0).id, chosen);
    open();
    EXPECT_EQ(rates(0), (std::pair{30, 8000}));
    EXPECT_EQ(rates(2), (std::pair{30, 8000}));
}

TEST(FrameRates, TheNearestOfferedOne) {
    for (const auto& [from, to] : {std::pair{24, 30}, {30, 30}, {44, 30}, {45, 60}, {60, 60}, {68, 75}, {75, 75},
                                   {120, 75}, {0, 30}})
        EXPECT_EQ(nearestFrameRate(from), to) << from;
}

TEST_F(Screens, AnOldHostFileIsMigrated) {
    const nlohmann::json old = {
        {"device_id", "old-host"},
        {"devices",
         {{{"id", "old-display-id"},
           {"name", "Living room"},
           {"address", "192.168.1.21:47800"},
           {"width", 2560},
           {"height", 1440},
           {"fps", 60},
           {"kbps", 12000},
           {"encoder", "software"},
           {"gpu", "Some GPU"},
           {"last_connected", 1700000000}}}}};
    ASSERT_TRUE(ed::util::saveJson(dir / L"host.json", old));
    open();
    ASSERT_EQ(manager->screens().size(), 1u);
    const Screen s = manager->screens()[0];
    EXPECT_EQ(s.peerId, "old-display-id");
    EXPECT_EQ(s.name, "Living room");
    EXPECT_EQ(s.address, kA);
    EXPECT_EQ(s.settings.width, 2560);
    EXPECT_EQ(s.settings.fps, 60);
    EXPECT_EQ(s.settings.kbps, 12000);
    EXPECT_EQ(s.settings.encoder, ed::codec::EncoderKind::Software);
    EXPECT_EQ(s.settings.gpu, "Some GPU");
    EXPECT_EQ(s.lastConnected, 1700000000);
    manager->autoConnect();  // was_connected is unknown: nothing happens
    EXPECT_EQ(world.created, 0);

    // It is not paired, so it has to be. The display's id is a new one: the old entry is replaced.
    ASSERT_EQ(manager->connect(s.id), ConnectResult::Started);
    EXPECT_TRUE(world.last->auth.expectedPeerId.empty());
    world.last->fail(SessionError::NotPaired);
    const auto started = request(kA);
    EXPECT_EQ(world.last->settings.width, 2560);
    world.last->stream("new-id");
    ASSERT_EQ(manager->screens().size(), 1u);
    EXPECT_EQ(manager->screens()[0].id, s.id);
    EXPECT_EQ(manager->screens()[0].peerId, "new-id");
    EXPECT_EQ(manager->screens()[0].settings.kbps, 12000);
    EXPECT_EQ(manager->attempt(started.attempt).screenId, s.id);
}

TEST_F(Screens, LowLatencyIsOffInAFileWithoutTheField) {
    ASSERT_TRUE(ed::util::saveJson(dir / L"host.json",
                                   {{"defaults", kSettingsDefaults},
                                    {"devices", {storedScreen("a", "192.168.1.21:47800", 60, 10000)}}}));
    open();
    EXPECT_FALSE(manager->lowLatency());
    ASSERT_EQ(manager->connect(manager->screens().at(0).id), ConnectResult::Started);
    EXPECT_FALSE(world.last->settings.lowLatency);
}

TEST_F(Screens, LowLatencyOfAnotherTypeIsOff) {
    for (const nlohmann::json& value : {nlohmann::json(1), nlohmann::json("true"), nlohmann::json(nullptr),
                                        nlohmann::json::array({true})}) {
        manager.reset();
        ASSERT_TRUE(ed::util::saveJson(dir / L"host.json",
                                       {{"defaults", kSettingsDefaults},
                                        {"low_latency", value},
                                        {"devices", {storedScreen("a", "192.168.1.21:47800", 60, 10000)}}}));
        open();
        EXPECT_FALSE(manager->lowLatency()) << value.dump();
        EXPECT_EQ(manager->screens().size(), 1u) << value.dump();
    }
}

TEST_F(Screens, LowLatencyIsKeptAcrossRestartsAndOtherChanges) {
    const auto stored = [&] {
        const auto json = ed::util::loadJson(dir / L"host.json");
        return json ? json->value("low_latency", nlohmann::json()) : nlohmann::json();
    };
    open();
    manager->setLowLatency(true);
    EXPECT_EQ(stored(), true);  // written at once

    open();
    EXPECT_TRUE(manager->lowLatency());
    const int id = pair("tv", kA);
    EXPECT_TRUE(world.last->settings.lowLatency);
    ScreenSettings changed = screen(id).settings;
    changed.kbps = 12000;
    manager->setSettings(id, changed);
    EXPECT_TRUE(world.last->settings.lowLatency);
    manager->disconnect(id);
    manager->remove(id);
    EXPECT_EQ(stored(), true);

    manager->setLowLatency(false);
    EXPECT_EQ(stored(), false);
    open();
    EXPECT_FALSE(manager->lowLatency());
}

TEST_F(Screens, LowLatencyReachesOnlyTheRunningSessionsAndOnlyOnAChange) {
    open();
    const int tv = pair("tv", kA);
    FakeSession* const first = world.last;
    pair("tablet", kB);
    FakeSession* const second = world.last;
    const int created = world.created;
    const int firstUpdates = first->updates, secondUpdates = second->updates;

    manager->setLowLatency(false);  // already so
    EXPECT_EQ(first->updates, firstUpdates);
    EXPECT_EQ(second->updates, secondUpdates);

    manager->setLowLatency(true);
    EXPECT_EQ(first->updates, firstUpdates + 1);
    EXPECT_EQ(second->updates, secondUpdates + 1);
    EXPECT_TRUE(first->settings.lowLatency);
    EXPECT_TRUE(second->settings.lowLatency);
    EXPECT_EQ(world.created, created);  // nothing is reconnected

    manager->setLowLatency(true);
    EXPECT_EQ(first->updates, firstUpdates + 1);
    EXPECT_EQ(second->updates, secondUpdates + 1);

    // A screen without a session gets nothing now, and the current value when it connects.
    manager->disconnect(tv);
    world.pump();
    const int disconnected = second->updates;
    manager->setLowLatency(false);
    EXPECT_EQ(second->updates, disconnected + 1);
    EXPECT_FALSE(second->settings.lowLatency);
    manager->setLowLatency(true);
    ASSERT_EQ(manager->connect(tv), ConnectResult::Started);
    EXPECT_TRUE(world.last->settings.lowLatency);
    EXPECT_EQ(world.last->updates, 0);
}

TEST_F(Screens, RemovingKeepsTheTrust) {
    open();
    const int id = pair("tv", kA);
    manager->remove(id);  // not while connected
    EXPECT_EQ(manager->screens().size(), 1u);
    manager->disconnect(id);
    manager->remove(id);
    EXPECT_TRUE(manager->screens().empty());
    EXPECT_TRUE(manager->trusted("tv"));
    const auto started = request(kA, nullptr);
    world.last->stream("tv");
    EXPECT_TRUE(manager->attempt(started.attempt).succeeded);
}

TEST_F(Screens, CancellingAnAttempt) {
    open();
    const auto started = request(kA);
    manager->cancelAttempt(started.attempt);
    EXPECT_FALSE(manager->attempt(started.attempt).busy);
    EXPECT_TRUE(world.alive.empty() || world.last->stopRequested);
    EXPECT_EQ(request(kA).result, ConnectResult::Started);
}

// Windows takes the virtual screen out of the desktop (sleep, hotplug, Win+P, docking).
TEST_F(Screens, AScreenWindowsRemovedIsAddedAgain) {
    open();
    const int id = pair("tv", kA);
    world.desktop.clear();
    manager->refreshDisplays();  // WM_DISPLAYCHANGE
    world.pump();
    ASSERT_EQ(world.desktop.size(), 1u);
    EXPECT_EQ(world.last->retargets, (std::vector<std::wstring>{L"VIRTUAL0"}));
    EXPECT_FALSE(screen(id).screenClosed);
    // A display change that leaves it alone does nothing.
    manager->refreshDisplays();
    world.pump();
    EXPECT_EQ(world.last->retargets.size(), 1u);
    // Lost capture alone is noticed too, and leaves a screen that is there alone.
    world.last->options.onCaptureLost();
    world.pump();
    EXPECT_EQ(world.last->retargets.size(), 1u);
    world.desktop.clear();
    world.last->options.onCaptureLost();
    world.pump();
    EXPECT_EQ(world.desktop.size(), 1u);
    EXPECT_EQ(world.last->retargets.size(), 2u);
}

TEST_F(Screens, ARefusedScreenIsTriedEveryTwoSeconds) {
    open();
    pair("tv", kA);
    world.desktop.clear();
    world.failAdd = true;  // the desktop is locked
    manager->refreshDisplays();
    world.pump();
    const auto adds = [&] { return std::count(world.log.begin(), world.log.end(), "add 0"); };
    const auto before = adds();
    wait(1999);
    EXPECT_EQ(adds(), before);
    wait(1);
    EXPECT_EQ(adds(), before + 1);
    for (int i = 0; i < 10; ++i) wait(2000);  // refusals do not count against it
    EXPECT_EQ(adds(), before + 11);
    world.failAdd = false;
    wait(2000);
    EXPECT_EQ(world.desktop.size(), 1u);
    EXPECT_EQ(world.last->retargets.back(), L"VIRTUAL0");
    wait(10000);
    EXPECT_EQ(adds(), before + 12);
}

TEST_F(Screens, AScreenThatIsSwitchedOffAgainAndAgainIsGivenUp) {
    open();
    const int id = pair("tv", kA);
    const auto drop = [&] {
        world.desktop.clear();
        manager->refreshDisplays();
        world.pump();
    };
    // Now and then is fine.
    for (int i = 0; i < 6; ++i) {
        drop();
        EXPECT_EQ(world.desktop.size(), 1u);
        wait(21000);
    }
    wait(60000);
    for (int i = 0; i < 3; ++i) {
        drop();
        EXPECT_EQ(world.desktop.size(), 1u);
    }
    drop();
    EXPECT_TRUE(world.desktop.empty());
    EXPECT_TRUE(screen(id).screenClosed);
    EXPECT_FALSE(screen(id).virtualScreen);
    EXPECT_EQ(screen(id).state, LinkState::Connected);
    EXPECT_EQ(world.last->retargets.back(), L"");  // the primary screen
    // An automatic reconnection leaves it at that ...
    world.last->fail(SessionError::ConnectionLost);
    wait(1000);
    world.last->stream("tv");
    EXPECT_TRUE(world.desktop.empty());
    EXPECT_TRUE(screen(id).screenClosed);
    // ... the user's own connect tries again.
    manager->disconnect(id);
    ASSERT_EQ(manager->connect(id), ConnectResult::Started);
    world.last->stream("tv");
    EXPECT_EQ(world.desktop.size(), 1u);
    EXPECT_FALSE(screen(id).screenClosed);
}

TEST_F(Screens, WakingUpRetriesAtOnceAndStartsCountingAnew) {
    open();
    const int id = pair("tv", kA);
    for (int i = 0; i < 3; ++i) {
        world.desktop.clear();
        manager->refreshDisplays();
        world.pump();
    }
    manager->resumed();
    world.pump();
    world.desktop.clear();
    manager->refreshDisplays();
    world.pump();
    EXPECT_EQ(world.desktop.size(), 1u);

    world.last->fail(SessionError::ConnectionLost);
    const int before = world.created;
    manager->resumed();
    world.pump();
    EXPECT_EQ(world.created, before + 1);
    EXPECT_EQ(screen(id).state, LinkState::Reconnecting);
}

TEST_F(Screens, AReconnectionWhileTheDesktopIsLockedGetsItsScreenLater) {
    open();
    const int id = pair("tv", kA);
    world.last->fail(SessionError::ConnectionLost);
    wait(31000);  // the screen is gone, a reconnection is under way
    ASSERT_TRUE(world.desktop.empty());
    world.failAdd = true;
    world.last->stream("tv");
    EXPECT_TRUE(world.last->output.empty());
    EXPECT_TRUE(screen(id).screenFailed);
    world.failAdd = false;
    wait(2000);
    EXPECT_EQ(world.desktop.size(), 1u);
    EXPECT_EQ(world.last->output, L"VIRTUAL0");
}

TEST_F(Screens, NearbyKinds) {
    open();
    const int id = pair("tv", kA);
    auto other = device("stranger", kC);
    auto old = device("old", {0xC0A80120, 47800});
    old.info.protocol = 1;
    manager->devicesChanged({device("tv", kA), device("new", kB, discovery::DeviceState::Pairing), other, old});
    auto list = manager->nearby();
    ASSERT_EQ(list.size(), 4u);
    EXPECT_EQ(list[0].kind, NearbyKind::Connected);
    EXPECT_EQ(list[0].screenId, id);
    EXPECT_EQ(list[1].kind, NearbyKind::Pairable);
    EXPECT_EQ(list[2].kind, NearbyKind::Other);
    EXPECT_EQ(list[3].kind, NearbyKind::OtherVersion);
    manager->disconnect(id);
    EXPECT_EQ(manager->nearby()[0].kind, NearbyKind::Paired);
}

TEST_F(Screens, OnlineListsPairedDisplaysThatCanBeSeen) {
    open();
    const int id = pair("tv", kA);
    // Connected and connecting ones are there without discovery.
    ASSERT_EQ(manager->online().size(), 1u);
    EXPECT_EQ(manager->online()[0].state, LinkState::Connected);
    manager->disconnect(id);
    EXPECT_TRUE(manager->online().empty());  // paired but offline
    manager->devicesChanged({device("tv", kA)});
    auto list = manager->online();
    ASSERT_EQ(list.size(), 1u);
    EXPECT_EQ(list[0].peerId, "tv");
    EXPECT_EQ(list[0].name, "name of tv");  // the saved name, not discovery's
    EXPECT_EQ(list[0].screenId, id);
    EXPECT_EQ(list[0].state, LinkState::Disconnected);
    ASSERT_EQ(manager->connect(id), ConnectResult::Started);
    manager->devicesChanged({});
    ASSERT_EQ(manager->online().size(), 1u);
    EXPECT_EQ(manager->online()[0].state, LinkState::Connecting);
}

TEST_F(Screens, OnlineShowsAReconnectingDisplayOnlyWhileDiscoverySeesIt) {
    open();
    pair("tv", kA);
    world.last->fail(SessionError::ConnectionLost);
    EXPECT_TRUE(manager->online().empty());
    manager->devicesChanged({device("tv", kA)});
    ASSERT_EQ(manager->online().size(), 1u);
    EXPECT_EQ(manager->online()[0].state, LinkState::Reconnecting);
}

TEST_F(Screens, OnlineLeavesOutWhatIsNotOursToConnect) {
    open();
    manager->disconnect(pair("tv", kA));
    manager->disconnect(pair("old", kB));
    auto taken = device("tv", kA);
    taken.info.fingerprint = "0000000000000000";  // another identity: not the one we paired with
    auto old = device("old", kB);
    old.info.protocol = 1;
    manager->devicesChanged({taken, old, device("stranger", kC)});
    EXPECT_TRUE(manager->online().empty());
    // Unpaired on the display: it offers a code again.
    manager->devicesChanged({device("tv", kA, discovery::DeviceState::Pairing)});
    EXPECT_TRUE(manager->online().empty());
}

TEST_F(Screens, OnlineKeepsATrustedDisplayThatWasRemovedFromTheList) {
    open();
    const int id = pair("tv", kA);
    manager->disconnect(id);
    manager->remove(id);
    manager->devicesChanged({device("tv", kA)});
    auto list = manager->online();
    ASSERT_EQ(list.size(), 1u);
    EXPECT_EQ(list[0].screenId, 0);
    EXPECT_EQ(list[0].name, "tv");
    EXPECT_EQ(list[0].state, LinkState::Disconnected);
    AttemptRequest r;
    r.address = kA;
    r.peerId = "tv";
    ASSERT_EQ(manager->connectAddress(r).result, ConnectResult::Started);
    list = manager->online();
    ASSERT_EQ(list.size(), 1u);  // once, although the entry has no id yet
    EXPECT_EQ(list[0].state, LinkState::Connecting);
}

TEST_F(Screens, BackgroundBrowsingIsOffUnlessAskedFor) {
    open();
    manager->disconnect(pair("tv", kA));
    EXPECT_TRUE(world.browsing.empty());
}

TEST_F(Screens, BackgroundBrowsingRunsWhileATrustedDisplayIsNotConnected) {
    open();
    manager->setBackgroundBrowsing(true);
    EXPECT_TRUE(world.browsing.empty());  // nothing is paired
    const int a = pair("tv", kA);
    EXPECT_FALSE(!world.browsing.empty() && world.browsing.back());  // all connected
    const int b = pair("tablet", kB);
    EXPECT_FALSE(!world.browsing.empty() && world.browsing.back());
    manager->disconnect(a);
    EXPECT_TRUE(world.browsing.back());
    ASSERT_EQ(manager->connect(a), ConnectResult::Started);
    EXPECT_TRUE(world.browsing.back());  // connecting is not connected
    world.last->stream("tv");
    EXPECT_FALSE(world.browsing.back());
    manager->disconnect(b);
    manager->remove(b);  // trusted, though not in the list
    EXPECT_TRUE(world.browsing.back());
    open();  // and after a restart
    world.browsing.clear();
    manager->setBackgroundBrowsing(true);
    ASSERT_FALSE(world.browsing.empty());
    EXPECT_TRUE(world.browsing.back());
    manager->setBackgroundBrowsing(false);
    EXPECT_FALSE(world.browsing.back());
}

}  // namespace
