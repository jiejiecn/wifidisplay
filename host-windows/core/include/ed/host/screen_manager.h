// SPDX-License-Identifier: GPL-3.0-only
// The Host's screens: saved list (host.json), trust (trust.json), up to two connections at once, automatic
// reconnection, address updates from discovery and the lifetime of the virtual screens
// (docs/02-architecture.md section 3.3). No UI and no sockets of its own: sessions, clock, discovery and the
// display backend are injected.
//
// Threading. Every public function belongs to one owner thread (the one `post` delivers to). Sessions report
// from their own threads and are posted over. Virtual screens are added, changed and removed on a worker
// thread, so none of that ever blocks the owner or another screen's stream.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ed/codec/codec_options.h"
#include "ed/host/platform_types.h"
#include "ed/host/session.h"
#include "ed/host/virtual_display.h"
#include "ed/net/endpoint.h"
#include "ed/net/mdns.h"
#include "ed/net/trust_store.h"

namespace ed::host {

inline constexpr int kMaxConnections = 2;
// The offered frame rate closest to `fps` (stored settings); the higher one of two equally close.
constexpr int nearestFrameRate(int fps) {
    int best = codec::kFrameRates.front();
    for (const int rate : codec::kFrameRates)
        if ((rate > fps ? rate - fps : fps - rate) <= (best > fps ? best - fps : fps - best)) best = rate;
    return best;
}
// host.json "defaults": the version of the default values its entries were written with.
inline constexpr int kSettingsDefaults = 1;
inline constexpr std::uint64_t kKeepScreenMs = 30'000;  // while reconnecting
// A virtual screen that Windows takes out of the desktop is added again. After this many times within the
// window something else is switching it off: the primary screen is shown until the user connects again.
inline constexpr std::size_t kMaxReadds = 3;
inline constexpr std::uint64_t kReaddWindowMs = 60'000;
inline constexpr std::uint64_t kReaddRetryMs = 2'000;  // adding was refused (locked or secure desktop)
// Delay before the n-th reconnection; the last one repeats.
inline constexpr std::array<std::uint64_t, 4> kRetryDelaysMs{1'000, 2'000, 5'000, 10'000};
// The reason of the Bye a display sends when its program ends: the only Bye that is retried.
inline constexpr const char* kDisplayClosedReason = "display closed";

enum class LinkState { Disconnected, Connecting, Connected, Reconnecting };

const char* toString(LinkState state);

struct ScreenSettings {
    int width = 1920;
    int height = 1080;
    int fps = codec::kDefaultFps;
    int kbps = codec::kDefaultKbps;
    codec::EncoderKind encoder = codec::EncoderKind::Auto;
    std::string gpu;  // adapter name (UTF-8), empty = automatic
    bool encrypt = false;

    bool operator==(const ScreenSettings&) const = default;
};

struct Screen {
    int id = 0;          // stable for the run
    std::string peerId;  // the display's device id
    std::string name;    // UTF-8
    net::Endpoint address;
    ScreenSettings settings;
    std::int64_t lastConnected = 0;  // Unix seconds
    bool wasConnected = false;       // connect again at the next start
    int slot = -1;                   // the screen's own virtual slot

    LinkState state = LinkState::Disconnected;
    SessionError error = SessionError::None;  // why the last connection ended
    bool errorWhileStreaming = false;
    // Of the running connection:
    bool virtualScreen = false;  // shown on its own virtual screen
    bool screenFailed = false;   // the driver's screen did not come: the primary one is shown
    bool screenClosed = false;   // Windows kept switching it off: the primary one is shown
    std::wstring output;         // captured output, empty = the primary one
};

enum class ConnectResult { Started, AlreadyConnected, LimitReached, Unknown };

// One connection to a typed or discovered address.
struct Attempt {
    bool busy = false;       // connecting
    bool succeeded = false;  // authenticated; the screen is saved
    SessionError error = SessionError::None;
    bool pairing = false;  // a code was given
    net::Endpoint address;
    std::string name;  // of the display, once known
    int screenId = 0;  // once succeeded
};

struct AttemptRequest {
    net::Endpoint address;
    std::optional<std::string> code;
    std::string peerId;  // from discovery: the device expected there
    std::string name;    // from discovery
    // Command line: settings for this connection, and no virtual screen.
    std::function<void(ScreenSettings&)> adjust;
    bool noVirtual = false;
};

enum class NearbyKind { Pairable, Paired, Connected, Other, OtherVersion };

struct NearbyDevice {
    std::string peerId;
    std::string name;
    net::Endpoint address;
    NearbyKind kind = NearbyKind::Other;
    int screenId = 0;  // the saved screen of this device, 0 = none
};

// A paired display that can be seen now (the tray menu, docs/02-architecture.md section 3.3).
struct OnlineScreen {
    std::string peerId;
    std::string name;  // UTF-8, the saved screen's name if there is one
    int screenId = 0;  // the saved screen of this device, 0 = none
    LinkState state = LinkState::Disconnected;
};

struct ScreenManagerOptions {
    std::filesystem::path dataDir;  // host.json and trust.json
    DeviceIdentity self;
    std::string appVersion;

    // Required.
    std::function<std::unique_ptr<ISession>(SessionOptions)> createSession;
    std::function<void(std::function<void()>)> post;  // runs the task on the owner thread; any thread
    std::function<std::uint64_t()> clockMs;           // monotonic

    std::function<std::unique_ptr<IVirtualDisplayBackend>(VirtualDisplayOptions)> createBackend;  // optional
    std::function<void(bool)> setBrowsing;  // discovery on or off
    // Where virtual screens are changed and finished sessions destroyed. Empty: threads of their own.
    std::function<void(std::function<void()>)> executor;
    std::function<std::optional<LUID>(const std::string& gpuName)> gpuLuid;

    // Owner thread.
    std::function<void()> onChanged;
    // status.output and `virtualScreen` are valid with Streaming.
    std::function<void(int attempt, const Screen& screen, const SessionStatus& status)> onStatus;
    // Control thread of the session. `peerId` is the display's, `attempt` as in onStatus.
    std::function<void(const std::string& peerId, int attempt, const SessionStats&)> onStats;
};

class ScreenManager {
 public:
    // Reads host.json and trust.json.
    explicit ScreenManager(ScreenManagerOptions options);
    ~ScreenManager();  // shutdown()
    ScreenManager(const ScreenManager&) = delete;
    ScreenManager& operator=(const ScreenManager&) = delete;

    std::vector<Screen> screens() const;
    std::optional<Screen> screen(int id) const;
    bool trusted(const std::string& peerId) const;
    // The connections that count towards kMaxConnections, attempts that are not saved yet included.
    int activeCount() const;

    // Connects again the screens that were connected when the Host ended and whose display allows it.
    void autoConnect();
    ConnectResult connect(int screenId);
    void disconnect(int screenId);  // by the user: no reconnection
    void remove(int screenId);      // only when disconnected; trust stays
    void setSettings(int screenId, const ScreenSettings& settings);
    // The GPU list changed: hands the running sessions their settings again.
    void refreshSettings();
    // Low latency mode, one setting for all screens (section 3.5): stored, and handed to the running sessions.
    bool lowLatency() const { return lowLatency_; }
    void setLowLatency(bool on);

    struct Started {
        ConnectResult result = ConnectResult::Started;
        int attempt = 0;  // handle for attempt() and cancelAttempt(), 0 unless Started
    };
    Started connectAddress(const AttemptRequest& request);
    Attempt attempt(int handle) const;
    void cancelAttempt(int handle);

    // Discovery. The list is what MdnsBrowser delivers.
    void setPageBrowsing(bool visible);
    void devicesChanged(std::vector<net::DiscoveredDevice> devices);
    std::vector<NearbyDevice> nearby() const;
    // Off by default. On: discovery also runs while any trusted display is not connected.
    void setBackgroundBrowsing(bool on);
    // The trusted displays that are connected or connecting, or that discovery sees right now.
    std::vector<OnlineScreen> online() const;

    // Virtual screens. Both are cached: refreshDisplays() (WM_DISPLAYCHANGE, driver installed) asks anew.
    bool displaysKnown() const;  // the first answer is in
    bool driverAvailable() const;
    std::vector<MonitorInfo> monitors() const;
    void refreshDisplays();
    // The computer woke up: reconnections are tried at once and the virtual screens are checked afresh.
    void resumed();
    // While the screen component is being updated (its service is stopped, so the screens vanish) nothing is
    // added; when that ends the missing screens are added again, and these do not count as removals.
    void setScreensPaused(bool paused);

    // Retries and timeouts that are due; call a few times a second.
    void tick();
    // Says Bye on all connections and removes the virtual screens. Idempotent.
    void shutdown();

 private:
    struct Entry;
    struct Displays;
    struct Worker;
    struct Prep;
    struct ScreenChange;

    Entry* byId(int id);
    const Entry* byId(int id) const;
    Entry* byKey(int key);
    std::size_t indexOf(const Entry& entry) const;
    StreamSettings streamSettings(const Entry& entry) const;
    void start(Entry& entry, const SessionAuth& auth);
    void retire(Entry& entry);
    void end(Entry& entry);  // no connection wanted any more: session and virtual screen go
    void onStatus(int key, unsigned generation, const SessionStatus& status);
    void authenticated(Entry*& entry, const SessionStatus& status);
    void failed(Entry& entry, const SessionStatus& status);
    void releaseScreen(const Entry& entry);
    void checkScreens();  // adds again what is no longer in the desktop
    void screensChecked(const std::vector<ScreenChange>& changes, bool pending);
    void updateBrowsing();
    bool load();  // true: stored defaults were migrated and have to be written back
    void save() const;
    void changed() const;

    const ScreenManagerOptions options_;
    net::TrustStore trust_;
    std::shared_ptr<bool> alive_;  // posted tasks check it
    std::shared_ptr<Displays> displays_;
    std::unique_ptr<Worker> displayWorker_, reaper_;
    std::function<void(std::function<void()>)> onDisplayThread_, onReaper_;
    std::vector<std::unique_ptr<Entry>> entries_;
    std::map<int, Attempt> attempts_;
    std::map<int, POINT> positions_;
    std::vector<net::DiscoveredDevice> devices_;
    std::vector<MonitorInfo> monitors_;
    int slots_ = 0;
    bool lowLatency_ = false;
    std::uint64_t checkAtMs_ = 0;  // another look at a screen that could not be added; 0: none
    int nextId_ = 1, nextKey_ = 1;
    bool pageBrowsing_ = false, backgroundBrowsing_ = false, browsing_ = false, displaysKnown_ = false, shutDown_ = false;
};

}  // namespace ed::host
