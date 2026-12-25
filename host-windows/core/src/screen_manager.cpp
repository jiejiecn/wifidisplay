// SPDX-License-Identifier: GPL-3.0-only
// ScreenManager: see ed/host/screen_manager.h.
#include <algorithm>
#include <atomic>
#include <climits>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <future>
#include <mutex>
#include <thread>

#include "ed/host/screen_manager.h"
#include "ed/log/log.h"
#include "ed/net/control_channel.h"
#include "ed/proto/control_messages.h"
#include "ed/util/json_file.h"

namespace ed::host {
namespace {

using nlohmann::json;

template <class T>
T field(const json& object, const char* key, T fallback) {
    try {
        const auto it = object.find(key);
        if (it != object.end()) return it->template get<T>();
    } catch (const json::exception&) {
    }
    return fallback;
}

std::string addressName(const net::Endpoint& e) {
    net::Endpoint shown = e;
    if (shown.port == net::kDefaultControlPort) shown.port = 0;
    return shown.toString();
}

std::string fingerprintOf(const crypto::Key32& key) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    for (std::size_t i = 0; i < 8; ++i) {
        out.push_back(kHex[key[i] >> 4]);
        out.push_back(kHex[key[i] & 15]);
    }
    return out;
}

}  // namespace

const char* toString(LinkState state) {
    switch (state) {
        case LinkState::Disconnected: return "disconnected";
        case LinkState::Connecting: return "connecting";
        case LinkState::Connected: return "connected";
        case LinkState::Reconnecting: return "reconnecting";
    }
    return "?";
}

// A thread that runs posted tasks in order. The destructor runs what is left and joins.
struct ScreenManager::Worker {
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<std::function<void()>> tasks;
    bool stopping = false;
    std::thread thread;

    Worker() : thread([this] { run(); }) {}
    ~Worker() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        ready.notify_one();
        thread.join();
    }
    void post(std::function<void()> task) {
        {
            std::lock_guard lock(mutex);
            tasks.push_back(std::move(task));
        }
        ready.notify_one();
    }
    void run() {
#ifdef _WIN32
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
#endif
        for (;;) {
            std::function<void()> task;
            {
                std::unique_lock lock(mutex);
                ready.wait(lock, [this] { return stopping || !tasks.empty(); });
                if (tasks.empty()) return;
                task = std::move(tasks.front());
                tasks.pop_front();
            }
            try {
                task();
            } catch (const std::exception& e) {
                log::warn("screens: {}", e.what());
            }
        }
    }
};

// What one session attempt shares with its threads.
struct ScreenManager::Prep {
    std::atomic<bool> cancelled{false};
    std::atomic<int> width{1920}, height{1080}, hz{refreshFor(codec::kDefaultFps)};
    std::mutex mutex;  // guards the rest
    std::string peerId;
    int slot = -1;         // of the virtual screen that was added
    bool failed = false;   // the driver's screen did not come
    bool pending = false;  // ... and is tried again
};

// What a check of the virtual screens did to one of them.
struct ScreenManager::ScreenChange {
    enum class Kind { Restored, Renamed, Closed };
    int key = 0;
    Kind kind = Kind::Restored;
    std::wstring device;
};

// The virtual screens. Everything here runs on the display executor, one operation after the other.
struct ScreenManager::Displays {
    struct Holder {
        int key = 0;
        unsigned generation = 0;
        int width = 0, height = 0, hz = 0;
        std::wstring device;  // as last seen in the desktop
        bool missing = false;
        std::uint64_t retryAtMs = 0;
        std::vector<std::uint64_t> readds;  // times
    };

    std::unique_ptr<IVirtualDisplayBackend> backend;
    std::function<std::uint64_t()> clockMs;
    std::map<int, Holder> holders;  // by slot
    bool paused = false;            // the component is being updated: nothing is added

    std::optional<int> slotOf(int key) const {
        for (const auto& [slot, holder] : holders)
            if (holder.key == key) return slot;
        return std::nullopt;
    }

    // The screen's own slot if it is free, else another free one. -1: none.
    int choose(int slots, int preferred, const std::vector<int>& others) const {
        const auto usable = [&](int slot) { return slot >= 0 && slot < slots && !holders.count(slot); };
        if (usable(preferred)) return preferred;
        // The slot the fewest other screens call their own.
        int best = -1;
        std::ptrdiff_t bestCount = 0;
        for (int slot = 0; slot < slots; ++slot) {
            if (!usable(slot)) continue;
            const auto count = std::count(others.begin(), others.end(), slot);
            if (best < 0 || count < bestCount) {
                best = slot;
                bestCount = count;
            }
        }
        return best;
    }

    // `expected`: the screen had its virtual screen before, so a refusal is tried again (checkScreens).
    void acquire(int key, unsigned generation, int preferred, const std::vector<int>& others, bool expected,
                 Prep& prep) {
        const int slots = backend->slots();
        if (slots <= 0 || paused) return;
        const std::optional<int> held = slotOf(key);
        const int slot = held ? *held : choose(slots, preferred, others);
        if (slot < 0) return;
        Holder& holder = holders[slot];
        std::vector<std::uint64_t> readds;
        if (holder.key == key) readds = holder.readds;
        holder = {key, generation, prep.width, prep.height, prep.hz};
        holder.readds = std::move(readds);
        std::string error;
        const auto screen = backend->add(slot, holder.width, holder.height, holder.hz, &error);
        std::lock_guard lock(prep.mutex);
        if (!screen) {
            log::warn("screens: virtual screen {} did not come: {}", slot, error);
            prep.failed = true;
            if (expected) {
                holder.missing = true;
                holder.retryAtMs = clockMs() + kReaddRetryMs;
                prep.pending = true;
            } else {
                holders.erase(slot);
                backend->remove(slot);
            }
            return;
        }
        holder.device = screen->deviceName;
        prep.slot = slot;
    }

    // Every held slot has to be in the desktop. A duplicate of another monitor counts as in it: it is
    // captured under the shared name, and what the user chose stays. True in `pending` while one is missing.
    std::vector<ScreenChange> check(bool& pending) {
        std::vector<ScreenChange> changes;
        pending = false;
        const std::uint64_t now = clockMs();
        for (auto it = holders.begin(); it != holders.end();) {
            const int slot = it->first;
            Holder& h = it->second;
            if (const auto screen = backend->find(slot)) {
                const bool back = h.missing;
                if (back || screen->deviceName != h.device)
                    changes.push_back({h.key, back ? ScreenChange::Kind::Restored : ScreenChange::Kind::Renamed,
                                       screen->deviceName});
                h.missing = false;
                h.device = screen->deviceName;
                ++it;
                continue;
            }
            if (!h.missing) {
                h.missing = true;
                h.retryAtMs = now;
            }
            if (paused) {
                ++it;
                continue;
            }
            if (now < h.retryAtMs) {
                pending = true;
                ++it;
                continue;
            }
            std::erase_if(h.readds, [now](std::uint64_t at) { return now - at >= kReaddWindowMs; });
            if (h.readds.size() >= kMaxReadds) {
                log::warn("screens: virtual screen {} keeps being switched off, giving it up", slot);
                changes.push_back({h.key, ScreenChange::Kind::Closed, {}});
                backend->remove(slot);
                it = holders.erase(it);
                continue;
            }
            std::string error;
            if (const auto screen = backend->add(slot, h.width, h.height, h.hz, &error)) {
                log::info("screens: virtual screen {} added again", slot);
                h.readds.push_back(now);
                h.missing = false;
                h.device = screen->deviceName;
                changes.push_back({h.key, ScreenChange::Kind::Restored, screen->deviceName});
            } else {
                log::debug("screens: virtual screen {} cannot be added yet: {}", slot, error);
                h.retryAtMs = now + kReaddRetryMs;
                pending = true;
            }
            ++it;
        }
        return changes;
    }

    // After sleep: what Windows did then says nothing about another program.
    void forgetReadds() {
        for (auto& [slot, holder] : holders) holder.readds.clear();
    }

    std::wstring deviceName(int slot) {
        const auto screen = backend->find(slot);
        return screen ? screen->deviceName : std::wstring();
    }

    // Removes the screen of `key`, unless a session of `notBefore` or later has taken it meanwhile.
    void release(int key, unsigned notBefore) {
        const auto slot = slotOf(key);
        if (!slot || holders[*slot].generation >= notBefore) return;
        holders.erase(*slot);
        backend->remove(*slot);
    }

    void setMode(int key, int width, int height, int hz) {
        const auto slot = slotOf(key);
        if (!slot) return;
        holders[*slot].width = width;
        holders[*slot].height = height;
        holders[*slot].hz = hz;
        std::string error;
        if (!backend->setMode(*slot, width, height, hz, &error))
            log::warn("screens: virtual screen {} keeps its mode: {}", *slot, error);
    }
};

struct ScreenManager::Entry {
    Screen data;
    int key = 0;  // what session callbacks refer to; data.id may be taken over from another entry
    bool saved = false;
    std::unique_ptr<ISession> session;
    unsigned generation = 1;
    std::shared_ptr<Prep> prep;
    int attempt = 0;
    std::function<void(ScreenSettings&)> adjust;
    bool noVirtual = false;
    bool automatic = false;  // connected without the user asking now
    bool streamed = false;   // this connection has streamed
    bool hadScreen = false;  // ... on its virtual screen
    bool closed = false;     // the virtual screen was given up; the user's next connect tries again
    std::size_t retry = 0;
    std::uint64_t retryAtMs = 0;   // 0: nothing scheduled
    std::uint64_t removeAtMs = 0;  // of the virtual screen while reconnecting
};

ScreenManager::ScreenManager(ScreenManagerOptions options)
    : options_(std::move(options)), trust_(options_.dataDir / L"trust.json"), alive_(std::make_shared<bool>(true)) {
    if (options_.executor) {
        onDisplayThread_ = options_.executor;
        onReaper_ = options_.executor;
    } else {
        displayWorker_ = std::make_unique<Worker>();
        reaper_ = std::make_unique<Worker>();
        onDisplayThread_ = [w = displayWorker_.get()](std::function<void()> t) { w->post(std::move(t)); };
        onReaper_ = [w = reaper_.get()](std::function<void()> t) { w->post(std::move(t)); };
    }
    const bool migrated = load();
    if (migrated) save();  // once: a later choice of the old values stays
    if (options_.createBackend) {
        VirtualDisplayOptions display;
        display.positions = positions_;
        display.positionChanged = [this, post = options_.post, alive = std::weak_ptr<bool>(alive_)](int slot, POINT p) {
            post([this, alive, slot, p] {
                if (!alive.lock()) return;
                positions_[slot] = p;
                save();
            });
        };
        displays_ = std::make_shared<Displays>();
        displays_->backend = options_.createBackend(std::move(display));
        displays_->clockMs = options_.clockMs;
        if (!displays_->backend) displays_.reset();
    }
    refreshDisplays();
}

ScreenManager::~ScreenManager() { shutdown(); }

// ------------------------------------------------------------------ storage
bool ScreenManager::load() {
    const auto stored = util::loadJson(options_.dataDir / L"host.json");
    if (!stored || !stored->is_object()) return false;
    // Without "defaults" the file is from before 0.2.2, when 30 frames and 8000 kbps were the default.
    const bool old = field(*stored, "defaults", 0) < 1;
    lowLatency_ = field(*stored, "low_latency", false);
    const auto list = stored->find("devices");
    if (list != stored->end() && list->is_array()) {
        for (const auto& item : *list) {
            if (!item.is_object()) continue;
            const auto address = net::Endpoint::parse(field<std::string>(item, "address", ""), net::kDefaultControlPort);
            if (!address) continue;
            auto e = std::make_unique<Entry>();
            Screen& d = e->data;
            d.id = nextId_++;
            e->key = nextKey_++;
            e->saved = true;
            d.address = *address;
            d.peerId = field<std::string>(item, "id", "");
            d.name = field<std::string>(item, "name", "");
            if (d.name.empty()) d.name = addressName(d.address);
            ScreenSettings& s = d.settings;
            s.width = field(item, "width", s.width);
            s.height = field(item, "height", s.height);
            s.fps = field(item, "fps", s.fps);
            s.kbps = field(item, "kbps", s.kbps);
            if (old && s.fps == 30 && s.kbps == 8000) {
                s.fps = codec::kDefaultFps;
                s.kbps = codec::kDefaultKbps;
            }
            s.fps = nearestFrameRate(s.fps);
            s.kbps = std::clamp(s.kbps, 2000, 20000);
            s.encoder = codec::encoderKindFromId(field<std::string>(item, "encoder", "auto"));
            s.gpu = field<std::string>(item, "gpu", "");
            s.encrypt = field(item, "encrypt", false);
            d.lastConnected = field<std::int64_t>(item, "last_connected", 0);
            d.wasConnected = field(item, "was_connected", false);
            d.slot = field(item, "slot", -1);
            entries_.push_back(std::move(e));
        }
    }
    const auto positions = stored->find("positions");
    if (positions != stored->end() && positions->is_object()) {
        for (const auto& [key, value] : positions->items()) {
            if ((key != "0" && key != "1") || !value.is_array() || value.size() != 2 || !value[0].is_number_integer() ||
                !value[1].is_number_integer())
                continue;
            positions_[key == "0" ? 0 : 1] = {value[0].get<LONG>(), value[1].get<LONG>()};
        }
    }
    return old;
}

void ScreenManager::save() const {
    json list = json::array();
    for (const auto& e : entries_) {
        if (!e->saved) continue;
        const Screen& d = e->data;
        const ScreenSettings& s = d.settings;
        list.push_back({{"id", d.peerId},
                        {"name", d.name},
                        {"address", d.address.toString()},
                        {"width", s.width},
                        {"height", s.height},
                        {"fps", s.fps},
                        {"kbps", s.kbps},
                        {"encoder", std::string(codec::toId(s.encoder))},
                        {"gpu", s.gpu},
                        {"encrypt", s.encrypt},
                        {"last_connected", d.lastConnected},
                        {"was_connected", d.wasConnected},
                        {"slot", d.slot}});
    }
    json positions = json::object();
    for (const auto& [slot, p] : positions_) positions[std::to_string(slot)] = {p.x, p.y};
    if (!util::saveJson(options_.dataDir / L"host.json", {{"defaults", kSettingsDefaults},
                                                          {"devices", list},
                                                          {"positions", positions},
                                                          {"low_latency", lowLatency_}}))
        log::warn("host.json could not be written");
}

// ------------------------------------------------------------------ lookup
ScreenManager::Entry* ScreenManager::byId(int id) {
    for (auto& e : entries_)
        if (e->data.id == id) return e.get();
    return nullptr;
}

const ScreenManager::Entry* ScreenManager::byId(int id) const {
    for (const auto& e : entries_)
        if (e->data.id == id) return e.get();
    return nullptr;
}

ScreenManager::Entry* ScreenManager::byKey(int key) {
    for (auto& e : entries_)
        if (e->key == key) return e.get();
    return nullptr;
}

std::size_t ScreenManager::indexOf(const Entry& entry) const {
    std::size_t i = 0;
    while (i < entries_.size() && entries_[i].get() != &entry) ++i;
    return i;
}

int ScreenManager::activeCount() const {
    int n = 0;
    for (const auto& e : entries_) n += e->data.state != LinkState::Disconnected ? 1 : 0;
    return n;
}

std::vector<Screen> ScreenManager::screens() const {
    std::vector<Screen> out;
    for (const auto& e : entries_)
        if (e->saved) out.push_back(e->data);
    return out;
}

std::optional<Screen> ScreenManager::screen(int id) const {
    const Entry* e = byId(id);
    if (!e || !e->saved) return std::nullopt;
    return e->data;
}

bool ScreenManager::trusted(const std::string& peerId) const { return !peerId.empty() && trust_.find(peerId); }

void ScreenManager::changed() const {
    if (options_.onChanged && !shutDown_) options_.onChanged();
}

// ------------------------------------------------------------------ sessions
StreamSettings ScreenManager::streamSettings(const Entry& entry) const {
    const ScreenSettings& s = entry.data.settings;
    StreamSettings out;
    out.encoder = s.encoder;
    if (options_.gpuLuid && !s.gpu.empty()) out.gpu = options_.gpuLuid(s.gpu);
    out.width = s.width;
    out.height = s.height;
    out.fps = s.fps;
    out.kbps = s.kbps;
    out.encrypt = s.encrypt;
    out.lowLatency = lowLatency_;
    return out;
}

void ScreenManager::retire(Entry& entry) {
    ++entry.generation;  // its reports no longer count
    if (entry.prep) entry.prep->cancelled = true;
    entry.prep.reset();
    if (!entry.session) return;
    entry.session->requestStop();
    // Its threads are joined elsewhere: that can take as long as opening an encoder.
    std::shared_ptr<ISession> old = std::move(entry.session);
    onReaper_([old] { old->stop(); });
}

void ScreenManager::start(Entry& entry, const SessionAuth& auth) {
    retire(entry);
    entry.retryAtMs = 0;
    auto prep = std::make_shared<Prep>();
    entry.prep = prep;
    prep->width = entry.data.settings.width;
    prep->height = entry.data.settings.height;
    prep->hz = refreshFor(entry.data.settings.fps);
    prep->peerId = entry.data.peerId;

    const int key = entry.key;
    const unsigned generation = entry.generation;
    const std::weak_ptr<bool> alive = alive_;

    SessionOptions options;
    options.appVersion = options_.appVersion;
    options.knownDisplayKey = [trust = &trust_, prep](const std::string& id) -> std::optional<crypto::Key32> {
        {
            std::lock_guard lock(prep->mutex);
            prep->peerId = id;
        }
        const auto peer = trust->find(id);
        if (!peer) return std::nullopt;
        return peer->publicKey;
    };
    options.storeDisplay = [trust = &trust_, address = entry.data.address.toString()](const crypto::PeerInfo& peer) {
        net::TrustedPeer stored;
        stored.id = peer.id;
        stored.name = peer.name;
        stored.publicKey = peer.identityKey;
        stored.lastAddress = address;
        return trust->add(std::move(stored));
    };
    if (displays_ && !entry.noVirtual && !entry.closed) {
        std::vector<int> others;
        for (const auto& e : entries_)
            if (e.get() != &entry && e->saved && e->data.slot >= 0) others.push_back(e->data.slot);
        options.prepareOutput = [displays = displays_, execute = onDisplayThread_, prep, key, generation,
                                 preferred = entry.data.slot, others, expected = entry.hadScreen] {
            auto done = std::make_shared<std::promise<std::wstring>>();
            auto name = done->get_future();
            execute([displays, prep, key, generation, preferred, others, expected, done] {
                std::wstring device;
                if (!prep->cancelled) {
                    displays->acquire(key, generation, preferred, others, expected, *prep);
                    std::lock_guard lock(prep->mutex);
                    if (prep->slot >= 0) device = displays->deviceName(prep->slot);
                }
                done->set_value(std::move(device));
            });
            return name.get();
        };
    }
    options.onStatus = [this, post = options_.post, alive, key, generation](const SessionStatus& status) {
        post([this, alive, key, generation, status] {
            if (alive.lock()) onStatus(key, generation, status);
        });
    };
    options.onCaptureLost = [this, post = options_.post, alive] {
        post([this, alive] {
            if (alive.lock()) checkScreens();
        });
    };
    options.onStats = [report = options_.onStats, prep, attempt = entry.attempt](const SessionStats& stats) {
        if (!report) return;
        std::string peerId;
        {
            std::lock_guard lock(prep->mutex);
            peerId = prep->peerId;
        }
        report(peerId, attempt, stats);
    };

    entry.session = options_.createSession(std::move(options));
    entry.session->start(entry.data.address, options_.self, streamSettings(entry), auth);
}

void ScreenManager::releaseScreen(const Entry& entry) {
    if (!displays_) return;
    onDisplayThread_([displays = displays_, key = entry.key, generation = entry.generation] {
        displays->release(key, generation);
    });
}

void ScreenManager::end(Entry& entry) {
    retire(entry);
    releaseScreen(entry);
    entry.data.state = LinkState::Disconnected;
    entry.data.virtualScreen = entry.data.screenFailed = entry.data.screenClosed = false;
    entry.data.output.clear();
    entry.retryAtMs = entry.removeAtMs = 0;
    if (!entry.saved) entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(indexOf(entry)));
}

void ScreenManager::onStatus(int key, unsigned generation, const SessionStatus& status) {
    Entry* entry = byKey(key);
    if (!entry || entry->generation != generation) return;
    const int attemptHandle = entry->attempt;
    if (status.state == SessionState::Connecting && status.authenticated) authenticated(entry, status);

    Screen report = entry->data;
    if (status.state == SessionState::Streaming) {
        Screen& d = entry->data;
        d.state = LinkState::Connected;
        d.error = SessionError::None;
        d.lastConnected = static_cast<std::int64_t>(std::time(nullptr));
        d.wasConnected = true;
        d.output = status.output;
        // Only a virtual screen is captured by name.
        d.virtualScreen = !status.outputFallback && !status.output.empty();
        d.screenClosed = entry->closed;
        d.screenFailed = false;
        if (entry->prep) {
            std::lock_guard lock(entry->prep->mutex);
            d.screenFailed = !d.virtualScreen && !entry->closed && (entry->prep->failed || entry->prep->slot >= 0);
            if (d.slot < 0) d.slot = entry->prep->slot;
            if (entry->prep->pending && checkAtMs_ == 0) checkAtMs_ = options_.clockMs() + kReaddRetryMs;
        }
        entry->hadScreen = entry->hadScreen || d.virtualScreen;
        entry->streamed = true;
        entry->retry = 0;
        entry->removeAtMs = 0;
        report = d;
        save();
    } else if (status.state == SessionState::Failed) {
        report.error = status.error;
        failed(*entry, status);
        entry = nullptr;  // may be gone
    }
    if (options_.onStatus) options_.onStatus(attemptHandle, report, status);
    updateBrowsing();
    changed();
}

// The handshake succeeded: the screen is known now, under the id it gave.
void ScreenManager::authenticated(Entry*& entry, const SessionStatus& status) {
    Screen& d = entry->data;
    const std::string previous = d.peerId;
    d.peerId = status.peerId;
    d.name = status.peerName.empty() ? addressName(d.address) : status.peerName;

    // The same screen saved before (perhaps at another address), or an unpaired one at this address.
    Entry* old = nullptr;
    for (auto& e : entries_) {
        if (e.get() == entry || !e->saved) continue;
        if (e->data.peerId == d.peerId) {
            old = e.get();
            break;
        }
        if (!entry->saved && e->data.address == d.address && !trusted(e->data.peerId)) old = e.get();
    }
    if (old) {
        const ScreenSettings before = d.settings;
        d.id = old->data.id;
        d.settings = old->data.settings;
        if (entry->adjust) entry->adjust(d.settings);
        if (old->data.slot >= 0) d.slot = old->data.slot;
        d.lastConnected = old->data.lastConnected;
        retire(*old);
        old->saved = false;  // its virtual screen goes with it
        releaseScreen(*old);
        entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(indexOf(*old)));
        if (d.settings != before) setSettings(d.id, d.settings);
    }
    entry->saved = true;
    trust_.touch(d.peerId, d.address.toString());
    if (entry->attempt) {
        Attempt& a = attempts_[entry->attempt];
        a.busy = false;
        a.succeeded = true;
        a.name = d.name;
        a.screenId = d.id;
    }
    save();
}

void ScreenManager::failed(Entry& entry, const SessionStatus& status) {
    Screen& d = entry.data;
    const bool wasStreaming = d.state == LinkState::Connected;
    if (entry.attempt) {
        Attempt& a = attempts_[entry.attempt];
        if (a.busy) {
            a.busy = false;
            a.error = status.error;
            a.name = status.peerName;
        }
    }
    const bool interrupted =
        status.error == SessionError::ConnectionLost || status.error == SessionError::ConnectFailed ||
        status.error == SessionError::NetworkFailed || status.error == SessionError::OtherDevice ||
        (status.error == SessionError::PeerClosed && status.byeReason == kDisplayClosedReason);
    const bool again = interrupted && entry.saved &&
                       (entry.streamed || entry.automatic || d.state == LinkState::Reconnecting);
    d.error = status.error == SessionError::ManualOnly ? SessionError::None : status.error;
    d.errorWhileStreaming = wasStreaming;
    if (wasStreaming) d.lastConnected = static_cast<std::int64_t>(std::time(nullptr));
    if (again) {
        const std::uint64_t now = options_.clockMs();
        if (d.state != LinkState::Reconnecting) entry.removeAtMs = now + kKeepScreenMs;
        d.state = LinkState::Reconnecting;
        retire(entry);
        entry.retryAtMs = now + kRetryDelaysMs[std::min(entry.retry, kRetryDelaysMs.size() - 1)];
        ++entry.retry;
        save();
        return;
    }
    if (status.error != SessionError::ManualOnly) d.wasConnected = false;
    end(entry);
    save();
}

// ------------------------------------------------------------------ commands
void ScreenManager::autoConnect() {
    std::vector<Entry*> wanted;
    for (auto& e : entries_)
        if (e->saved && e->data.wasConnected && e->data.state == LinkState::Disconnected && trusted(e->data.peerId))
            wanted.push_back(e.get());
    std::stable_sort(wanted.begin(), wanted.end(),
                     [](const Entry* a, const Entry* b) { return a->data.lastConnected > b->data.lastConnected; });
    for (Entry* e : wanted) {
        if (activeCount() >= kMaxConnections) break;
        e->data.state = LinkState::Connecting;
        e->data.error = SessionError::None;
        e->automatic = true;
        e->streamed = e->closed = e->hadScreen = false;
        e->retry = 0;
        e->attempt = 0;
        start(*e, {{}, e->data.peerId, true});
    }
    updateBrowsing();
    changed();
}

ConnectResult ScreenManager::connect(int screenId) {
    Entry* e = byId(screenId);
    if (!e || !e->saved) return ConnectResult::Unknown;
    if (e->data.state == LinkState::Reconnecting) {
        e->retryAtMs = options_.clockMs();
        tick();
        return ConnectResult::Started;
    }
    if (e->data.state != LinkState::Disconnected) return ConnectResult::AlreadyConnected;
    if (activeCount() >= kMaxConnections) return ConnectResult::LimitReached;
    e->data.state = LinkState::Connecting;
    e->data.error = SessionError::None;
    e->automatic = e->streamed = e->closed = e->hadScreen = false;
    e->retry = 0;
    e->attempt = 0;
    start(*e, {{}, trusted(e->data.peerId) ? e->data.peerId : std::string()});
    updateBrowsing();
    changed();
    return ConnectResult::Started;
}

ScreenManager::Started ScreenManager::connectAddress(const AttemptRequest& request) {
    Entry* target = nullptr;
    const Entry* atAddress = nullptr;
    for (auto& e : entries_) {
        if (!request.peerId.empty() && e->saved && e->data.peerId == request.peerId) target = e.get();
        if (e->data.address == request.address &&
            (request.peerId.empty() || e->data.peerId.empty() || e->data.peerId == request.peerId)) {
            if (e->data.state == LinkState::Connected || e->data.state == LinkState::Connecting)
                return {ConnectResult::AlreadyConnected, 0};
            atAddress = e.get();
        }
    }
    if (target && (target->data.state == LinkState::Connected || target->data.state == LinkState::Connecting))
        return {ConnectResult::AlreadyConnected, 0};
    if (!target && atAddress && atAddress->data.state == LinkState::Reconnecting)
        target = byId(atAddress->data.id);
    if ((!target || target->data.state == LinkState::Disconnected) && activeCount() >= kMaxConnections)
        return {ConnectResult::LimitReached, 0};

    if (!target) {
        auto e = std::make_unique<Entry>();
        e->key = nextKey_++;
        if (atAddress) {
            e->data.settings = atAddress->data.settings;
            e->data.slot = atAddress->data.slot;
            e->data.name = atAddress->data.name;
        }
        e->data.id = nextId_++;
        target = e.get();
        entries_.push_back(std::move(e));
    }
    target->data.address = request.address;
    if (!request.name.empty()) target->data.name = request.name;
    if (target->data.name.empty()) target->data.name = addressName(request.address);
    if (request.adjust) request.adjust(target->data.settings);
    target->adjust = request.adjust;
    target->noVirtual = request.noVirtual;
    target->data.state = LinkState::Connecting;
    target->data.error = SessionError::None;
    target->automatic = target->streamed = target->closed = target->hadScreen = false;
    target->retry = 0;
    target->removeAtMs = 0;

    const int handle = nextKey_++;
    Attempt& a = attempts_[handle];
    a.busy = true;
    a.pairing = request.code.has_value();
    a.address = request.address;
    a.name = target->data.name;
    target->attempt = handle;
    start(*target, {request.code, request.peerId});
    updateBrowsing();
    changed();
    return {ConnectResult::Started, handle};
}

Attempt ScreenManager::attempt(int handle) const {
    const auto it = attempts_.find(handle);
    return it == attempts_.end() ? Attempt{} : it->second;
}

void ScreenManager::cancelAttempt(int handle) {
    const auto it = attempts_.find(handle);
    if (it == attempts_.end() || !it->second.busy) return;
    it->second.busy = false;
    for (auto& e : entries_) {
        if (e->attempt != handle) continue;
        end(*e);
        break;
    }
    updateBrowsing();
    changed();
}

void ScreenManager::disconnect(int screenId) {
    Entry* e = byId(screenId);
    if (!e || e->data.state == LinkState::Disconnected) return;
    if (e->data.state == LinkState::Connected)
        e->data.lastConnected = static_cast<std::int64_t>(std::time(nullptr));
    e->data.wasConnected = false;
    e->data.error = SessionError::None;
    if (e->attempt) attempts_[e->attempt].busy = false;
    end(*e);
    save();
    updateBrowsing();
    changed();
}

void ScreenManager::remove(int screenId) {
    Entry* e = byId(screenId);
    if (!e || e->data.state != LinkState::Disconnected) return;
    e->saved = false;
    end(*e);
    save();
    updateBrowsing();
    changed();
}

void ScreenManager::setSettings(int screenId, const ScreenSettings& settings) {
    Entry* e = byId(screenId);
    if (!e) return;
    const ScreenSettings before = e->data.settings;
    e->data.settings = settings;
    const bool resized = settings.width != before.width || settings.height != before.height;
    const int hz = refreshFor(settings.fps);
    if (e->prep) {
        e->prep->width = settings.width;
        e->prep->height = settings.height;
        e->prep->hz = hz;
    }
    if ((resized || hz != refreshFor(before.fps)) && displays_)
        onDisplayThread_([displays = displays_, key = e->key, settings, hz] {
            displays->setMode(key, settings.width, settings.height, hz);
        });
    if (e->session) e->session->update(streamSettings(*e));
    save();
    changed();
}

void ScreenManager::refreshSettings() {
    for (auto& e : entries_)
        if (e->session) e->session->update(streamSettings(*e));
}

void ScreenManager::setLowLatency(bool on) {
    if (on == lowLatency_) return;
    lowLatency_ = on;
    refreshSettings();
    save();
    changed();
}

void ScreenManager::tick() {
    if (shutDown_) return;
    const std::uint64_t now = options_.clockMs();
    if (checkAtMs_ && now >= checkAtMs_) {
        checkAtMs_ = 0;
        checkScreens();
    }
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        Entry& e = *entries_[i];
        if (e.data.state != LinkState::Reconnecting) continue;
        if (e.removeAtMs && now >= e.removeAtMs) {
            e.removeAtMs = 0;
            // A session that has taken the screen again keeps it.
            if (displays_)
                onDisplayThread_([displays = displays_, key = e.key, generation = e.generation] {
                    displays->release(key, generation);
                });
        }
        if (e.retryAtMs && now >= e.retryAtMs)
            start(e, {{}, trusted(e.data.peerId) ? e.data.peerId : std::string(), e.automatic && !e.streamed});
    }
}

// ------------------------------------------------------------------ discovery
void ScreenManager::updateBrowsing() {
    bool wanted = pageBrowsing_;
    for (const auto& e : entries_) wanted = wanted || e->data.state == LinkState::Reconnecting;
    if (backgroundBrowsing_ && !wanted) {
        // A trusted display that is not connected may be picked from the tray menu.
        for (const auto& peer : trust_.peers()) {
            bool connected = false;
            for (const auto& e : entries_)
                connected = connected || (e->data.peerId == peer.id && e->data.state == LinkState::Connected);
            wanted = wanted || !connected;
        }
    }
    wanted = wanted && !shutDown_;
    if (wanted == browsing_) return;
    browsing_ = wanted;
    if (options_.setBrowsing) options_.setBrowsing(wanted);
}

void ScreenManager::setPageBrowsing(bool visible) {
    pageBrowsing_ = visible;
    updateBrowsing();
}

void ScreenManager::setBackgroundBrowsing(bool on) {
    backgroundBrowsing_ = on;
    updateBrowsing();
}

std::vector<OnlineScreen> ScreenManager::online() const {
    // Discovery's answer, when it is a display of ours that can be connected to.
    const auto reachable = [this](const net::DiscoveredDevice& device) {
        const auto& info = device.info;
        if (info.protocol != 0 && info.protocol != static_cast<int>(proto::kProtocolVersion)) return false;
        if (info.state == discovery::DeviceState::Pairing) return false;
        const auto peer = trust_.find(info.id);
        return peer && (info.fingerprint.empty() || info.fingerprint == fingerprintOf(peer->publicKey));
    };
    std::vector<OnlineScreen> out;
    const auto listed = [&out](const std::string& id) {
        return std::any_of(out.begin(), out.end(), [&id](const OnlineScreen& s) { return s.peerId == id; });
    };
    // Running connections first: an unsaved one does not know its display's id yet, only the address.
    for (const auto& e : entries_) {
        const Screen& d = e->data;
        if (d.state == LinkState::Disconnected) continue;
        const net::DiscoveredDevice* seen = nullptr;
        for (const auto& device : devices_) {
            const bool same = d.peerId.empty() ? device.endpoint == d.address : device.info.id == d.peerId;
            if (same && reachable(device)) seen = &device;
        }
        const std::string id = !d.peerId.empty() ? d.peerId : seen ? seen->info.id : std::string();
        if (!trusted(id) || listed(id)) continue;
        if (d.state == LinkState::Reconnecting && !seen) continue;
        out.push_back({id, d.name, e->saved ? d.id : 0, d.state});
    }
    for (const auto& device : devices_) {
        if (listed(device.info.id) || !reachable(device)) continue;
        const Entry* saved = nullptr;
        for (const auto& e : entries_)
            if (e->saved && e->data.peerId == device.info.id) saved = e.get();
        const std::string name = saved                      ? saved->data.name
                                 : !device.info.name.empty() ? device.info.name
                                                             : addressName(device.endpoint);
        out.push_back({device.info.id, name, saved ? saved->data.id : 0, LinkState::Disconnected});
    }
    // Saved screens keep their order whatever their state is, the others follow.
    std::stable_sort(out.begin(), out.end(), [](const OnlineScreen& a, const OnlineScreen& b) {
        return (a.screenId ? a.screenId : INT_MAX) < (b.screenId ? b.screenId : INT_MAX);
    });
    return out;
}

void ScreenManager::devicesChanged(std::vector<net::DiscoveredDevice> devices) {
    devices_ = std::move(devices);
    bool moved = false;
    for (const auto& device : devices_) {
        for (auto& e : entries_) {
            if (!e->saved || e->data.peerId != device.info.id || e->data.address == device.endpoint ||
                device.endpoint.port == 0)
                continue;
            // Only an address: who answers there is proven by the handshake.
            e->data.address = device.endpoint;
            moved = true;
            if (e->data.state != LinkState::Reconnecting) continue;
            retire(*e);
            e->retryAtMs = options_.clockMs();
        }
    }
    if (moved) save();
    tick();
    changed();
}

std::vector<NearbyDevice> ScreenManager::nearby() const {
    std::vector<NearbyDevice> out;
    for (const auto& device : devices_) {
        const auto& info = device.info;
        NearbyDevice n;
        n.peerId = info.id;
        n.name = info.name.empty() ? addressName(device.endpoint) : info.name;
        n.address = device.endpoint;
        const Entry* saved = nullptr;
        for (const auto& e : entries_)
            if (e->saved && e->data.peerId == info.id) saved = e.get();
        n.screenId = saved ? saved->data.id : 0;
        const auto peer = trust_.find(info.id);
        const bool ours = peer && (info.fingerprint.empty() || info.fingerprint == fingerprintOf(peer->publicKey));
        if (info.protocol != 0 && info.protocol != static_cast<int>(proto::kProtocolVersion))
            n.kind = NearbyKind::OtherVersion;
        else if (saved && saved->data.state == LinkState::Connected)
            n.kind = NearbyKind::Connected;
        else if (info.state == discovery::DeviceState::Pairing)
            n.kind = NearbyKind::Pairable;
        else if (ours)
            n.kind = NearbyKind::Paired;
        else
            n.kind = NearbyKind::Other;
        out.push_back(std::move(n));
    }
    return out;
}

// ------------------------------------------------------------------ displays
bool ScreenManager::displaysKnown() const { return displaysKnown_; }

bool ScreenManager::driverAvailable() const { return slots_ > 0; }

std::vector<MonitorInfo> ScreenManager::monitors() const { return monitors_; }

void ScreenManager::checkScreens() {
    if (!displays_ || shutDown_) return;
    onDisplayThread_([this, displays = displays_, post = options_.post, alive = std::weak_ptr<bool>(alive_)] {
        bool pending = false;
        auto changes = displays->check(pending);
        if (changes.empty() && !pending) return;
        post([this, alive, changes = std::move(changes), pending] {
            if (alive.lock()) screensChecked(changes, pending);
        });
    });
}

void ScreenManager::screensChecked(const std::vector<ScreenChange>& changes, bool pending) {
    if (pending && checkAtMs_ == 0) checkAtMs_ = options_.clockMs() + kReaddRetryMs;
    for (const ScreenChange& change : changes) {
        Entry* e = byKey(change.key);
        if (!e) continue;
        if (change.kind == ScreenChange::Kind::Closed) {
            e->closed = true;
            e->data.screenClosed = e->data.state == LinkState::Connected;
            e->data.virtualScreen = false;
            e->data.output.clear();
        }
        if (e->session) e->session->retarget(change.device);
    }
    if (!changes.empty()) changed();
}

void ScreenManager::resumed() {
    if (shutDown_) return;
    for (auto& e : entries_)
        if (e->data.state == LinkState::Reconnecting && !e->session) e->retryAtMs = options_.clockMs();
    if (displays_) onDisplayThread_([displays = displays_] { displays->forgetReadds(); });
    refreshDisplays();
    tick();
}

void ScreenManager::setScreensPaused(bool paused) {
    if (!displays_ || shutDown_) return;
    onDisplayThread_([displays = displays_, paused] {
        displays->paused = paused;
        if (!paused) displays->forgetReadds();
    });
    if (!paused) checkScreens();
}

void ScreenManager::refreshDisplays() {
    if (!displays_ || shutDown_) return;
    checkScreens();
    onDisplayThread_([this, displays = displays_, post = options_.post, alive = std::weak_ptr<bool>(alive_)] {
        const int slots = displays->backend->slots();
        auto monitors = displays->backend->monitors();
        post([this, alive, slots, monitors = std::move(monitors)] {
            if (!alive.lock()) return;
            slots_ = slots;
            displaysKnown_ = true;
            monitors_ = monitors;
            changed();
        });
    });
}

void ScreenManager::shutdown() {
    if (shutDown_) return;
    shutDown_ = true;
    updateBrowsing();
    for (auto& e : entries_) {
        if (e->prep) e->prep->cancelled = true;
        if (e->data.state == LinkState::Connected)
            e->data.lastConnected = static_cast<std::int64_t>(std::time(nullptr));
        if (e->session) e->session->requestStop();
    }
    for (auto& e : entries_) {
        if (!e->session) continue;
        e->session->stop();  // says Bye
        e->session.reset();
    }
    reaper_.reset();
    if (displays_) onDisplayThread_([displays = displays_] {
        displays->holders.clear();
        displays->backend->removeAll();
    });
    displayWorker_.reset();
    save();
    alive_.reset();
}

}  // namespace ed::host
