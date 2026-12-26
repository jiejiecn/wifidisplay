// SPDX-License-Identifier: GPL-3.0-only
// wifidisplay-fake-display (macOS): a display without a window, for trying out and testing the Host. It announces
// itself, pairs, takes the stream and decodes it, and behaves towards the Host as
// display-windows/core/src/session.cpp does (docs/03-protocol.md).
//
//   wifidisplay-fake-display --data-dir <dir> [--name text] [--port n] [--code 123456] [--duration s]
//                   [--png file] [--drop percent] [--no-mdns]
//
// Standard output is JSON lines: "ready", "status", one "stats" a second and a final "summary". Ends after
// --duration, or on SIGINT / SIGTERM. Exit code 0 only if pictures were decoded and none failed to.
#import <Foundation/Foundation.h>

#include <signal.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "ed/crypto/handshake.h"
#include "ed/crypto/pairing_code.h"
#include "ed/log/log.h"
#include "ed/net/aes_gcm.h"
#include "ed/net/clock.h"
#include "ed/net/control_channel.h"
#include "ed/net/identity.h"
#include "ed/net/local_addresses.h"
#include "ed/net/mdns.h"
#include "ed/net/random.h"
#include "ed/net/trust_store.h"
#include "ed/net/udp_socket.h"
#include "ed/proto/reassembler.h"
#include "ed/stats/clock_sync.h"
#include "ed/stats/stats.h"
#include "video_decoder.h"

namespace {

using nlohmann::json;
using ed::net::nowUs;
namespace crypto = ed::crypto;
namespace net = ed::net;
namespace proto = ed::proto;
namespace stats = ed::stats;

// As the Windows display has them.
constexpr std::uint64_t kKeyframeIntervalUs = 200'000;
constexpr std::uint64_t kStartGraceUs = 500'000;
constexpr std::uint64_t kStatsIntervalUs = 500'000;
constexpr std::uint64_t kHostStatsStaleUs = 2'000'000;
constexpr std::uint64_t kStartTimeoutUs = 30'000'000;
constexpr std::uint64_t kHandshakeTimeoutUs = 10'000'000;
constexpr std::int64_t kLatencyWindowUs = 2'000'000;
constexpr std::size_t kMaxQueuedFrames = 30;
constexpr std::size_t kMaxPendingConnections = 4;

std::atomic<bool> gInterrupted{false};

void print(const json& line) {
    static std::mutex mutex;
    const std::lock_guard lock(mutex);
    const std::string text = line.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fflush(stdout);
}

double ms(double us) { return std::round(us / 100.0) / 10.0; }

struct Options {
    std::string name = "Fake display";
    std::uint16_t port = 0;
    std::filesystem::path dataDir;
    std::string code;  // empty: a random one, as a real display shows
    int duration = 0;  // seconds; 0 = until a signal
    std::string png;
    double drop = 0;  // percent of the datagrams
    bool mdns = true;
};

// The counters of the whole run, over all streams.
struct Totals {
    std::mutex mutex;
    std::uint64_t packets = 0, bytes = 0, simulatedDrops = 0;
    std::uint64_t completed = 0, decoded = 0, changed = 0, dropped = 0, decodeErrors = 0, keyframeRequests = 0;
    std::uint64_t authFailures = 0, replayed = 0;
    std::uint64_t firstPictureUs = 0, lastPictureUs = 0;
    int width = 0, height = 0, streams = 0;
    bool encrypted = false;
    std::string lastDecodeError;
    stats::LatencyWindow latency{3'600'000'000};  // every picture of the run
};

// ------------------------------------------------------------------ one stream
struct QueuedFrame {
    proto::CompletedFrame frame;
    std::uint64_t completeUs = 0;
    std::optional<std::uint32_t> netUs;
};

struct Stream {
    Stream(Totals& t, const Options& o, std::uint32_t id, std::uint32_t host) : totals(t), options(o), sessionId(id), hostIp(host) {}
    ~Stream() { shutdown(); }

    Totals& totals;
    const Options& options;
    const std::uint32_t sessionId;
    const std::uint32_t hostIp;
    net::UdpSocket socket;
    std::unique_ptr<net::AesGcm> cipher;  // used by the receive thread only
    std::atomic<bool> stop{false};
    std::thread receiver, decoderThread;

    std::mutex queueMutex;
    std::condition_variable queueSignal;
    std::deque<QueuedFrame> queue;
    bool awaitKey = false;  // the queue overflowed

    std::atomic<bool> needKeyNet{true};
    std::atomic<bool> needKeyDecoder{false};
    std::atomic<std::uint64_t> firstPacketUs{0};

    std::mutex statsMutex;  // guards what follows
    stats::ClockSync clock;
    stats::JitterEstimator jitter;
    stats::BitrateMeter bitrate;
    stats::FpsMeter fps, changedFps;
    stats::LatencyWindow totalTimes{kLatencyWindowUs}, decodeTime{kLatencyWindowUs};
    std::uint32_t pcUs = 0;
    std::uint64_t pcAtUs = 0;
    std::uint64_t packets = 0, completed = 0, decoded = 0, dropped = 0;

    // Survives the stream: the last picture of the run is what --png writes.
    std::shared_ptr<ed::fake::VideoDecoder> decoder;

    bool start() {
        if (!socket.bind(0)) return false;
        decoderThread = std::thread([this] { decodeLoop(); });
        receiver = std::thread([this] { receiveLoop(); });
        return true;
    }

    void shutdown() {
        {
            const std::lock_guard lock(queueMutex);
            stop = true;
        }
        queueSignal.notify_all();
        socket.close();
        if (receiver.joinable()) receiver.join();
        if (decoderThread.joinable()) decoderThread.join();
    }

    void lost(std::uint64_t frames) {
        {
            const std::lock_guard lock(statsMutex);
            dropped += frames;
        }
        const std::lock_guard lock(totals.mutex);
        totals.dropped += frames;
    }

    void receiveLoop() {
        proto::Reassembler reassembler({.sessionId = sessionId, .cipher = cipher.get()});
        std::uint64_t netLost = 0, authFailures = 0, replayed = 0;
        std::mt19937 random{std::random_device{}()};
        std::uniform_real_distribution<double> percent(0.0, 100.0);
        std::vector<std::uint8_t> buffer(proto::kMaxEncryptedPacketSize + 64);
        while (!stop) {
            net::Endpoint from;
            const int n = socket.recv(buffer, 100, &from);
            if (n == net::UdpSocket::kClosed) break;
            if (n <= 0 || from.ip != hostIp) continue;
            if (options.drop > 0 && percent(random) < options.drop) {
                const std::lock_guard lock(totals.mutex);
                ++totals.simulatedDrops;
                continue;
            }
            const std::uint64_t now = nowUs();
            const auto result = reassembler.push({buffer.data(), static_cast<std::size_t>(n)});
            {
                const std::lock_guard lock(totals.mutex);
                totals.authFailures += reassembler.stats().authFailures - authFailures;
                totals.replayed += reassembler.stats().replayedPackets - replayed;
            }
            authFailures = reassembler.stats().authFailures;
            replayed = reassembler.stats().replayedPackets;
            if (result == proto::PushResult::WrongSession || result == proto::PushResult::Malformed) {
                needKeyNet = reassembler.keyframeNeeded();
                continue;
            }
            if (!firstPacketUs) firstPacketUs = now;
            {
                const std::lock_guard lock(statsMutex);
                ++packets;
                bitrate.addBytes(static_cast<std::int64_t>(now), static_cast<std::uint64_t>(n));
            }
            {
                const std::lock_guard lock(totals.mutex);
                ++totals.packets;
                totals.bytes += static_cast<std::uint64_t>(n);
            }
            if (const std::uint64_t gap = reassembler.stats().framesDropped - netLost) {
                netLost += gap;
                lost(gap);
            }
            while (auto frame = reassembler.pop()) deliver(std::move(*frame), now, reassembler.keyframeNeeded());
            needKeyNet = reassembler.keyframeNeeded();
        }
    }

    void deliver(proto::CompletedFrame&& frame, std::uint64_t now, bool chainBroken) {
        QueuedFrame item;
        item.completeUs = now;
        {
            const std::lock_guard lock(statsMutex);
            ++completed;
            jitter.update(frame.sendTimestampUs, static_cast<std::int64_t>(now));
            item.netUs = clock.networkUs(now, frame.sendTimestampUs);
        }
        {
            const std::lock_guard lock(totals.mutex);
            ++totals.completed;
        }
        // A delta frame after a loss refers to pictures that never arrived: it is never decoded.
        if (chainBroken && !frame.keyframe) return lost(1);
        item.frame = std::move(frame);
        std::size_t discarded = 0;
        {
            const std::lock_guard lock(queueMutex);
            if (item.frame.keyframe) {
                discarded = queue.size();
                queue.clear();
                awaitKey = false;
            } else if (awaitKey) {
                discarded = 1;
            } else if (queue.size() >= kMaxQueuedFrames) {
                discarded = queue.size() + 1;
                queue.clear();
                awaitKey = true;
                needKeyDecoder = true;
            }
            if (!awaitKey) queue.push_back(std::move(item));
        }
        if (discarded) lost(discarded);
        queueSignal.notify_one();
    }

    void decodeLoop() {
        bool waitingKey = false;
        std::uint64_t previous = 0;
        for (;;) {
            QueuedFrame item;
            {
                std::unique_lock lock(queueMutex);
                queueSignal.wait(lock, [this] { return stop || !queue.empty(); });
                if (stop) return;
                item = std::move(queue.front());
                queue.pop_front();
            }
            if (waitingKey && !item.frame.keyframe) {
                lost(1);
                continue;
            }
            std::string error;
            const std::uint64_t before = nowUs();
            bool ok;
            std::uint64_t print = 0;
            @autoreleasepool {
                ok = decoder->decode(item.frame.data, &error);
                if (ok) print = decoder->fingerprint();
            }
            const std::uint64_t after = nowUs();
            if (!ok) {
                waitingKey = true;
                needKeyDecoder = true;
                const std::lock_guard lock(totals.mutex);
                ++totals.decodeErrors;
                totals.lastDecodeError = error;
                continue;
            }
            waitingKey = false;
            needKeyDecoder = false;
            const bool changed = print != previous;
            previous = print;
            const auto now = static_cast<std::int64_t>(after);
            std::optional<double> latency;
            {
                const std::lock_guard lock(statsMutex);
                ++decoded;
                fps.tick(now);
                if (changed) changedFps.tick(now);
                decodeTime.add(now, static_cast<double>(after - before));
                // The three segments of the display's own figure; "shown" ends with the decoding here.
                if (item.netUs && pcAtUs && after - pcAtUs < kHostStatsStaleUs) {
                    latency = static_cast<double>(pcUs) + *item.netUs + static_cast<double>(after - item.completeUs);
                    totalTimes.add(now, *latency);
                }
            }
            const std::lock_guard lock(totals.mutex);
            ++totals.decoded;
            if (changed) ++totals.changed;
            if (!totals.firstPictureUs) totals.firstPictureUs = after;
            totals.lastPictureUs = after;
            totals.width = decoder->width();
            totals.height = decoder->height();
            if (latency) totals.latency.add(now, *latency);
        }
    }
};

// ------------------------------------------------------------------ the display
// The code of --code: it neither expires nor locks.
class FixedCode final : public crypto::PairingGate {
 public:
    explicit FixedCode(std::string code) : code_(std::move(code)) {}
    Attempt takeAttempt() override { return {State::Open, code_}; }
    void succeeded() override {}

 private:
    std::string code_;
};

struct Event {
    enum class Type { Connection, Authenticated, Message, Closed } type = Type::Closed;
    int connection = 0;
    std::unique_ptr<net::ControlChannel> channel;
    proto::ControlMessage message;
    std::string reason;
    std::uint64_t atUs = 0;
    crypto::PeerInfo peer;
    crypto::SessionKeys keys;
};

struct Connection {
    int id = 0;
    std::uint64_t sinceUs = 0;
    std::unique_ptr<crypto::DisplayHandshake> handshake;  // channel thread only
    bool open = false;                                    // authenticated
    bool dead = false;                                    // the handshake failed
    crypto::PeerInfo peer;
    crypto::SessionKeys keys;
    std::uint64_t authUs = 0;
    std::set<std::uint32_t> sessionIds;
    std::unique_ptr<net::ControlChannel> channel;  // last: its thread ends before the rest goes
};

class Display {
 public:
    Display(Options options, net::DeviceIdentity identity)
        : options_(std::move(options)),
          identity_(std::move(identity)),
          store_(options_.dataDir / "trust.json"),
          fixed_(options_.code),
          code_(net::randomBytes) {
        code_.setOpen(!store_.only());
    }

    int run() {
        if (!listener_.listen(options_.port)) {
            std::fprintf(stderr, "cannot listen on port %u\n", options_.port);
            return 2;
        }
        const auto addresses = net::localIpv4Addresses();
        json ready = {{"event", "ready"},
                      {"address", addresses.empty() ? std::string("127.0.0.1") : addresses.front()},
                      {"port", listener_.localPort()},
                      {"name", options_.name},
                      {"id", identity_.deviceId},
                      {"paired", store_.only().has_value()},
                      {"code", nullptr}};
        if (!options_.code.empty())
            ready["code"] = options_.code;
        else if (!store_.only())
            ready["code"] = shownCode_ = code_.code();
        print(ready);
        std::thread accept([this] { acceptLoop(); });
        const std::uint64_t started = nowUs();
        std::uint64_t nextLineUs = started + 1'000'000;
        while (!gInterrupted && (!options_.duration || nowUs() - started < options_.duration * 1'000'000ull)) {
            std::deque<Event> batch;
            {
                std::unique_lock lock(eventMutex_);
                eventSignal_.wait_for(lock, std::chrono::milliseconds(20), [this] { return !events_.empty(); });
                batch.swap(events_);
            }
            for (Event& e : batch) handle(e);
            const std::uint64_t now = nowUs();
            std::erase_if(pending_, [&](const auto& c) {
                if (now - c->sinceUs <= kHandshakeTimeoutUs) return false;
                c->channel->send(proto::Bye{"handshake timeout"});
                return true;
            });
            timers(now);
            if (options_.mdns) announce();
            showCode();
            if (now >= nextLineUs) {
                nextLineUs += 1'000'000;
                statsLine();
            }
        }
        if (host_) host_->channel->send(proto::Bye{"display closed"});
        end("stopped");
        stopping_ = true;
        accept.join();
        pending_.clear();
        responder_.stop();
        listener_.close();
        events_.clear();
        return summary();
    }

 private:
    void post(Event e) {
        {
            const std::lock_guard lock(eventMutex_);
            events_.push_back(std::move(e));
        }
        eventSignal_.notify_one();
    }

    void acceptLoop() {
        while (!stopping_) {
            auto channel = listener_.accept(200, {.idleTimeoutMs = 5000});
            if (!channel) continue;
            Event e;
            e.type = Event::Type::Connection;
            e.channel = std::move(channel);
            post(std::move(e));
        }
    }

    std::uint32_t pairState() const {
        if (connected_) return 3;
        return store_.only() ? 2u : 1u;
    }

    void announce() {
        namespace discovery = ed::discovery;
        discovery::ServiceInfo info;
        info.name = options_.name;
        info.autoConnect = true;
        info.port = listener_.localPort();
        info.id = identity_.deviceId;
        info.version = ED_VERSION;
        info.protocol = static_cast<int>(proto::kProtocolVersion);
        const std::uint32_t s = pairState();
        info.state = s == 3   ? discovery::DeviceState::Busy
                     : s == 2 ? discovery::DeviceState::Paired
                              : discovery::DeviceState::Pairing;
        static constexpr char kHex[] = "0123456789abcdef";
        for (std::size_t i = 0; i < 8; ++i) {
            info.fingerprint += kHex[identity_.key.publicKey()[i] >> 4];
            info.fingerprint += kHex[identity_.key.publicKey()[i] & 15];
        }
        if (announced_ == info) return;
        announced_ = info;
        responder_.start(std::move(info));
    }

    // A random code changes when it expires or was tried too often.
    void showCode() {
        if (!options_.code.empty() || store_.only()) return;
        std::string code = code_.code();
        if (code == shownCode_) return;
        shownCode_ = std::move(code);
        print({{"event", "status"}, {"state", "pairing"}, {"code", shownCode_}});
    }

    // Channel thread.
    void received(Connection& c, net::ControlChannel& channel, std::span<const std::uint8_t> body,
                  const proto::ControlMessage& message) {
        if (c.dead) return;
        Event e;
        e.connection = c.id;
        e.atUs = nowUs();
        if (c.open) {
            e.type = Event::Type::Message;
            e.message = message;
            post(std::move(e));
            return;
        }
        if (!c.handshake) {
            crypto::DisplayHandshakeConfig config{{identity_.deviceId, options_.name, ED_VERSION, identity_.key}};
            config.random = net::randomBytes;
            config.pairState = pairState();
            config.autoConnect = true;
            config.gate = options_.code.empty() ? static_cast<crypto::PairingGate*>(&code_) : &fixed_;
            config.ownerKey = [this]() -> std::optional<crypto::Key32> {
                const auto owner = store_.only();
                return owner ? std::optional(owner->publicKey) : std::nullopt;
            };
            config.storeOwner = [this](const crypto::PeerInfo& peer) {
                const std::lock_guard lock(ownerMutex_);
                const auto current = store_.only();
                if (current && current->publicKey != peer.identityKey) return false;
                if (!store_.setOnly({peer.id, peer.name, peer.identityKey, 0, std::time(nullptr), {}})) return false;
                code_.setOpen(false);
                return true;
            };
            c.handshake = std::make_unique<crypto::DisplayHandshake>(std::move(config));
        }
        const crypto::HandshakeStep step = c.handshake->receive(body, message);
        const crypto::HandshakeResult& result = c.handshake->result();
        if (step.done && result.ok()) {
            // docs/03-protocol.md section 3.1: open with the new key before AuthResult leaves, seal after it.
            channel.secureReceive(result.keys.controlRecv);
            channel.sendBodyAndSecure(step.send.front(), result.keys.controlSend);
            c.open = true;
            e.type = Event::Type::Authenticated;
            e.peer = result.peer;
            e.keys = result.keys;
            print({{"event", "status"},
                   {"state", "authenticated"},
                   {"host", result.peer.name},
                   {"newly_paired", result.newlyPaired}});
        } else {
            for (const auto& reply : step.send) channel.sendBody(reply);
            if (!step.done) return;
            c.dead = true;
            channel.close();
            print({{"event", "status"}, {"state", "refused"}, {"error", crypto::toString(result.error)}});
            e.type = Event::Type::Closed;
        }
        c.handshake.reset();
        post(std::move(e));
    }

    std::unique_ptr<Connection> takePending(int id) {
        const auto it = std::find_if(pending_.begin(), pending_.end(), [id](const auto& c) { return c->id == id; });
        if (it == pending_.end()) return nullptr;
        auto out = std::move(*it);
        pending_.erase(it);
        return out;
    }

    void handle(Event& e) {
        switch (e.type) {
            case Event::Type::Connection:
                accepted(std::move(e.channel));
                break;
            case Event::Type::Authenticated:
                authenticated(e);
                break;
            case Event::Type::Message:
                if (host_ && e.connection == host_->id) message(e);
                break;
            case Event::Type::Closed:
                if (host_ && e.connection == host_->id)
                    end(e.reason);
                else
                    takePending(e.connection);
                break;
        }
    }

    void accepted(std::unique_ptr<net::ControlChannel> channel) {
        if (pending_.size() >= kMaxPendingConnections) pending_.erase(pending_.begin());
        auto c = std::make_unique<Connection>();
        c->id = ++nextConnection_;
        c->sinceUs = nowUs();
        c->channel = std::move(channel);
        Connection* const connection = c.get();
        net::ControlChannel* const raw = c->channel.get();
        const int id = c->id;
        pending_.push_back(std::move(c));
        raw->start(net::ControlChannel::RawMessageHandler(
                       [this, connection, raw](std::span<const std::uint8_t> body, const proto::ControlMessage& m) {
                           received(*connection, *raw, body, m);
                       }),
                   [this, id](std::string reason) {
                       Event e;
                       e.type = Event::Type::Closed;
                       e.connection = id;
                       e.reason = std::move(reason);
                       post(std::move(e));
                   });
    }

    void authenticated(Event& e) {
        auto next = takePending(e.connection);
        if (!next) return;
        if (host_) {
            host_->channel->send(proto::Bye{"replaced by a new connection"});
            end("replaced by a new connection");
        }
        host_ = std::move(next);
        host_->peer = e.peer;
        host_->keys = e.keys;
        host_->authUs = nowUs();
        connected_ = true;
        nextPingUs_ = host_->authUs;
        pings_ = 0;
    }

    void message(const Event& e) {
        if (const auto* bye = std::get_if<proto::Bye>(&e.message)) {
            hostBye_ = bye->reason;
            print({{"event", "status"}, {"state", "bye"}, {"reason", bye->reason}});
            end("bye: " + bye->reason);
            return;
        }
        if (const auto* start = std::get_if<proto::StartStream>(&e.message)) return startStream(*start);
        if (!stream_) return;
        if (const auto* pong = std::get_if<proto::Pong>(&e.message)) {
            const std::lock_guard lock(stream_->statsMutex);
            stream_->clock.add(pong->t0Us, pong->hostUs, e.atUs);
        } else if (const auto* host = std::get_if<proto::HostStats>(&e.message)) {
            if (host->sessionId != stream_->sessionId) return;
            encoder_ = host->encoder;
            const std::lock_guard lock(stream_->statsMutex);
            stream_->pcUs = host->captureToSendUs;
            stream_->pcAtUs = e.atUs;
        } else if (const auto* update = std::get_if<proto::ConfigUpdate>(&e.message)) {
            if (update->sessionId != stream_->sessionId) return;
            print({{"event", "status"},
                   {"state", "config"},
                   {"width", update->width},
                   {"height", update->height},
                   {"fps", update->fps},
                   {"kbps", update->bitrateKbps}});
        }
    }

    void startStream(const proto::StartStream& s) {
        const auto refuse = [&](const std::string& why) {
            host_->channel->send(proto::StreamStarted{s.sessionId, 0, why});
            end(why);
        };
        if (s.sessionId == 0) return refuse("session id 0");
        if (!host_->sessionIds.insert(s.sessionId).second) return refuse("session id reused");
        stream_.reset();  // a new StartStream replaces the running one
        auto next = std::make_unique<Stream>(totals_, options_, s.sessionId, host_->channel->peer().ip);
        next->decoder = decoder_ = std::make_shared<ed::fake::VideoDecoder>();
        if (s.encrypted) {
            next->cipher = net::AesGcm::create(host_->keys.mediaKey(s.sessionId));
            if (!next->cipher) return refuse("cannot set up decryption");
        }
        if (!next->start()) return refuse("cannot open a UDP port");
        const std::uint16_t udpPort = next->socket.localPort();
        stream_ = std::move(next);
        {
            const std::lock_guard lock(totals_.mutex);
            ++totals_.streams;
            totals_.encrypted = s.encrypted;
        }
        streamStartUs_ = nowUs();
        nextPingUs_ = streamStartUs_;
        nextStatsUs_ = streamStartUs_ + kStatsIntervalUs;
        lastKeyRequestUs_ = 0;
        pings_ = 0;
        host_->channel->send(proto::StreamStarted{s.sessionId, udpPort, {}});
        print({{"event", "status"},
               {"state", "streaming"},
               {"width", s.width},
               {"height", s.height},
               {"fps", s.fps},
               {"kbps", s.bitrateKbps},
               {"encrypted", s.encrypted}});
    }

    void timers(std::uint64_t now) {
        if (!host_) return;
        if (!stream_ && now - host_->authUs > kStartTimeoutUs) {
            host_->channel->send(proto::Bye{"no StartStream"});
            end("no StartStream");
            return;
        }
        if (now >= nextPingUs_) {
            host_->channel->send(proto::Ping{nowUs()});
            ++pings_;
            nextPingUs_ = now + (stream_ && pings_ < 5 ? 100'000 : 1'000'000);
        }
        if (!stream_) return;
        Stream& s = *stream_;
        const std::uint64_t first = s.firstPacketUs;
        bool wanted = s.needKeyDecoder;
        if (s.needKeyNet) {
            bool anyFrame;
            {
                const std::lock_guard lock(s.statsMutex);
                anyFrame = s.completed > 0;
            }
            wanted = wanted || anyFrame || (first && now - first > kStartGraceUs) ||
                     now - streamStartUs_ > 2 * kStartGraceUs;
        }
        if (wanted && now - lastKeyRequestUs_ >= kKeyframeIntervalUs) {
            lastKeyRequestUs_ = now;
            host_->channel->send(proto::KeyframeRequest{s.sessionId});
            const std::lock_guard lock(totals_.mutex);
            ++totals_.keyframeRequests;
        }
        if (now >= nextStatsUs_) {
            nextStatsUs_ = now + kStatsIntervalUs;
            proto::StatsReport r;
            r.sessionId = s.sessionId;
            {
                const std::lock_guard lock(s.statsMutex);
                const auto t = static_cast<std::int64_t>(now);
                r.packetsReceived = s.packets;
                r.framesCompleted = s.completed;
                r.framesDropped = s.dropped;
                r.jitterUs = static_cast<std::uint32_t>(s.jitter.jitterUs());
                r.latencyUs = static_cast<std::uint32_t>(s.totalTimes.medianUs(t));
                r.decodeUs = static_cast<std::uint32_t>(s.decodeTime.medianUs(t));
                r.renderFpsX100 = static_cast<std::uint32_t>(s.fps.fps(t) * 100.0);
                r.recvKbps = static_cast<std::uint32_t>(s.bitrate.bitsPerSecond(t) / 1000.0);
            }
            host_->channel->send(r);
        }
    }

    void end(const std::string& reason) {
        if (!host_) return;
        stream_.reset();
        store_.touch(host_->peer.id);
        host_.reset();
        connected_ = false;
        print({{"event", "status"}, {"state", "ended"}, {"reason", reason}});
    }

    void statsLine() {
        if (!stream_) return;
        const std::uint64_t now = nowUs();
        json line = {{"event", "stats"}};
        {
            Stream& s = *stream_;
            const std::lock_guard lock(s.statsMutex);
            const auto t = static_cast<std::int64_t>(now);
            line["fps_decoded"] = s.fps.fps(t);
            line["fps_changed"] = s.changedFps.fps(t);
            line["kbps"] = std::round(s.bitrate.bitsPerSecond(t) / 1000.0);
            line["latency_ms"] = s.totalTimes.count(t) ? json(ms(s.totalTimes.medianUs(t))) : json(nullptr);
            line["latency_p95_ms"] = s.totalTimes.count(t) ? json(ms(s.totalTimes.p95Us(t))) : json(nullptr);
            line["decode_ms"] = ms(s.decodeTime.medianUs(t));
            line["jitter_ms"] = ms(s.jitter.jitterUs());
        }
        const std::lock_guard lock(totals_.mutex);
        line["dropped"] = totals_.dropped;
        line["keyframe_requests"] = totals_.keyframeRequests;
        line["decode_errors"] = totals_.decodeErrors;
        print(line);
    }

    int summary() {
        std::string pngError;
        const bool png = !options_.png.empty() && decoder_ && decoder_->savePng(options_.png, &pngError);
        const std::lock_guard lock(totals_.mutex);
        const bool ok = totals_.decoded > 0 && totals_.decodeErrors == 0;
        const auto t = static_cast<std::int64_t>(nowUs());
        const double seconds = static_cast<double>(totals_.lastPictureUs - totals_.firstPictureUs) / 1e6;
        const bool timed = totals_.latency.count(t) > 0;
        json line = {
            {"event", "summary"},
            {"ok", ok},
            {"streams", totals_.streams},
            {"encrypted", totals_.encrypted},
            {"encoder", encoder_},
            {"width", totals_.width},
            {"height", totals_.height},
            {"packets", totals_.packets},
            {"simulated_drops", totals_.simulatedDrops},
            {"frames_completed", totals_.completed},
            {"frames_decoded", totals_.decoded},
            {"frames_changed", totals_.changed},
            {"frames_dropped", totals_.dropped},
            {"decode_errors", totals_.decodeErrors},
            {"keyframe_requests", totals_.keyframeRequests},
            {"auth_failures", totals_.authFailures},
            {"replayed", totals_.replayed},
            {"seconds", seconds},
            {"fps", seconds > 0 ? static_cast<double>(totals_.decoded) / seconds : 0.0},
            {"kbps", seconds > 0 ? std::round(static_cast<double>(totals_.bytes) * 8 / seconds / 1000.0) : 0.0},
            {"latency_ms", timed ? json(ms(totals_.latency.medianUs(t))) : json(nullptr)},
            {"latency_p95_ms", timed ? json(ms(totals_.latency.p95Us(t))) : json(nullptr)},
            {"host_bye", hostBye_ ? json(*hostBye_) : json(nullptr)},
        };
        if (!totals_.lastDecodeError.empty()) line["last_decode_error"] = totals_.lastDecodeError;
        if (png) line["png"] = options_.png;
        if (!pngError.empty()) line["png_error"] = pngError;
        print(line);
        return ok ? 0 : 1;
    }

    const Options options_;
    const net::DeviceIdentity identity_;
    net::TrustStore store_;
    std::mutex ownerMutex_;
    FixedCode fixed_;
    crypto::PairingCode code_;
    std::string shownCode_;
    std::atomic<bool> connected_{false};

    net::ControlListener listener_;
    net::MdnsResponder responder_;
    std::optional<ed::discovery::ServiceInfo> announced_;
    std::atomic<bool> stopping_{false};

    std::mutex eventMutex_;
    std::condition_variable eventSignal_;
    std::deque<Event> events_;

    Totals totals_;
    std::shared_ptr<ed::fake::VideoDecoder> decoder_;  // of the latest stream
    std::unique_ptr<Stream> stream_;
    std::unique_ptr<Connection> host_;
    std::vector<std::unique_ptr<Connection>> pending_;
    int nextConnection_ = 0;
    std::uint64_t streamStartUs_ = 0, nextPingUs_ = 0, nextStatsUs_ = 0, lastKeyRequestUs_ = 0;
    int pings_ = 0;
    std::string encoder_;
    std::optional<std::string> hostBye_;
};

std::optional<Options> parse(int argc, const char* argv[]) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--no-mdns") {
            o.mdns = false;
            continue;
        }
        if (i + 1 >= argc) return std::nullopt;
        const std::string value = argv[++i];
        if (a == "--name")
            o.name = value;
        else if (a == "--data-dir")
            o.dataDir = value;
        else if (a == "--port") {
            const long port = std::strtol(value.c_str(), nullptr, 10);
            if (port < 0 || port > 65535) return std::nullopt;
            o.port = static_cast<std::uint16_t>(port);
        } else if (a == "--code") {
            if (value.size() != 6 || value.find_first_not_of("0123456789") != std::string::npos) return std::nullopt;
            o.code = value;
        } else if (a == "--duration")
            o.duration = static_cast<int>(std::strtol(value.c_str(), nullptr, 10));
        else if (a == "--png")
            o.png = value;
        else if (a == "--drop")
            o.drop = std::strtod(value.c_str(), nullptr);
        else
            return std::nullopt;
    }
    if (o.dataDir.empty()) return std::nullopt;
    return o;
}

}  // namespace

int main(int argc, const char* argv[]) {
    @autoreleasepool {
        const auto options = parse(argc, argv);
        if (!options) {
            std::fputs(
                "usage: wifidisplay-fake-display --data-dir <dir> [--name text] [--port n] [--code 123456] [--duration s]\n"
                "                       [--png file] [--drop percent] [--no-mdns]\n",
                stderr);
            return 2;
        }
        signal(SIGPIPE, SIG_IGN);
        for (const int number : {SIGINT, SIGTERM}) signal(number, [](int) { gInterrupted = true; });
        std::string error;
        auto identity = net::loadOrCreateIdentity(options->dataDir, &error);
        if (!identity) {
            std::fprintf(stderr, "no identity: %s\n", error.c_str());
            return 2;
        }
        Display display(*options, std::move(*identity));
        return display.run();
    }
}
