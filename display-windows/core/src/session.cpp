// SPDX-License-Identifier: GPL-3.0-only
#include "ed/display/session.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>
#include <vector>

#include "ed/crypto/pairing_code.h"
#include "ed/log/log.h"
#include "ed/net/aes_gcm.h"
#include "ed/net/clock.h"
#include "ed/net/control_channel.h"
#include "ed/net/identity.h"
#include "ed/net/mdns.h"
#include "ed/net/random.h"
#include "ed/net/trust_store.h"
#include "ed/net/udp_socket.h"
#include "ed/proto/media_packet.h"
#include "ed/proto/reassembler.h"
#include "ed/stats/clock_sync.h"
#include "ed/stats/stats.h"

namespace ed::display {
namespace {

using net::nowUs;

constexpr std::uint64_t kKeyframeIntervalUs = 200'000;
constexpr std::uint64_t kStartGraceUs = 500'000;  // for the first keyframe to complete
constexpr std::uint64_t kStatsIntervalUs = 500'000;
constexpr std::uint64_t kHostStatsStaleUs = 2'000'000;
constexpr std::uint64_t kMaxPresentGapUs = 100'000;  // present even when behind after this long
constexpr std::int64_t kLatencyWindowUs = 2'000'000;
constexpr std::size_t kMaxQueuedFrames = 30;

struct QueuedFrame {
  proto::CompletedFrame frame;
  std::uint64_t completeUs = 0;
  std::optional<std::uint32_t> netUs;
  std::uint64_t overflows = 0;  // Stream::overflows when it was queued
};

// One stream: created at StartStream, destroyed (threads joined) when the session ends.
struct Stream {
  Stream(IPresenter& p, std::uint32_t id, std::uint32_t host, const DecodeConfig& decode,
         std::atomic<std::uint64_t>& total)
      : presenter(p), sessionId(id), hostIp(host), presentedTotal(total), decodeConfig(decode) {}
  ~Stream() { shutdown(); }

  IPresenter& presenter;
  const std::uint32_t sessionId;
  const std::uint32_t hostIp;
  std::atomic<std::uint64_t>& presentedTotal;
  net::UdpSocket socket;
  std::unique_ptr<net::AesGcm> cipher;  // encrypted session; used by the receive thread only
  std::atomic<bool> stop{false};
  std::thread receiver;
  std::thread decoderThread;

  // Hand-over receive -> decode (and decoder settings).
  std::mutex queueMutex;
  std::condition_variable queueSignal;
  std::deque<QueuedFrame> queue;
  DecodeConfig decodeConfig;
  bool reconfigure = false;
  // A full queue was thrown away: the reference chain is broken until the next keyframe arrives, and
  // a frame queued before (an older count) is no longer to be decoded or shown.
  bool awaitKey = false;
  std::uint64_t overflows = 0;

  // Keyframe wanted: after network loss / because the decoder cannot continue.
  std::atomic<bool> needKeyNet{true};
  std::atomic<bool> needKeyDecoder{false};
  std::atomic<std::uint64_t> firstPacketUs{0};

  // Everything below is guarded by statsMutex.
  std::mutex statsMutex;
  stats::ClockSync clock;
  stats::JitterEstimator jitter;
  stats::BitrateMeter bitrate;
  stats::FpsMeter fps;
  stats::LossTracker loss;
  stats::LatencyWindow netTimes{kLatencyWindowUs}, displayTimes{kLatencyWindowUs}, totalTimes{kLatencyWindowUs},
      decodeTime{kLatencyWindowUs};
  std::uint32_t pcUs = 0;
  std::uint64_t pcAtUs = 0;  // 0 = no HostStats yet
  codec::DecoderKind active = codec::DecoderKind::Auto;
  int width = 0, height = 0;
  std::uint64_t packets = 0, completed = 0, decoded = 0, presented = 0, dropped = 0;

  bool start(std::string* error, bool* mediaFailed) {
    if (!socket.bind(0)) {
      *error = "cannot open a UDP port";
      *mediaFailed = true;
      return false;
    }
    std::promise<std::string> ready;
    auto result = ready.get_future();
    decoderThread = std::thread([this, p = std::move(ready)]() mutable { decodeThread(p); });
    *error = result.get();
    if (!error->empty()) return false;
    receiver = std::thread([this] { receiveThread(); });
    return true;
  }

  void shutdown() {
    {
      std::lock_guard lock(queueMutex);
      stop = true;
    }
    queueSignal.notify_all();
    socket.close();
    if (receiver.joinable()) receiver.join();
    if (decoderThread.joinable()) decoderThread.join();
  }

  void lost(std::uint64_t frames) {
    std::lock_guard lock(statsMutex);
    dropped += frames;
    loss.add(static_cast<std::int64_t>(nowUs()), 0, frames);
  }

  // -------------------------------------------------------------------- receive thread
  void receiveThread() {
    try {
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
      receiveLoop();
    } catch (const std::exception& e) {
      log::error("session: receive thread failed: {}", std::string(e.what()));
    } catch (...) {
      log::error("session: receive thread failed");
    }
  }

  void receiveLoop() {
    proto::Reassembler reassembler({.sessionId = sessionId, .cipher = cipher.get()});
    std::uint64_t netLost = 0;
    std::vector<std::uint8_t> buffer(proto::kMaxPacketSize + 64);
    while (!stop) {
      net::Endpoint from;
      const int n = socket.recv(buffer, 100, &from);
      if (n == net::UdpSocket::kClosed) break;
      if (n <= 0 || from.ip != hostIp) continue;
      const std::uint64_t now = nowUs();
      const auto result = reassembler.push({buffer.data(), static_cast<std::size_t>(n)});
      if (result == proto::PushResult::WrongSession || result == proto::PushResult::Malformed) {
        needKeyNet = reassembler.keyframeNeeded();
        continue;
      }
      if (!firstPacketUs) firstPacketUs = now;
      {
        std::lock_guard lock(statsMutex);
        ++packets;
        bitrate.addBytes(static_cast<std::int64_t>(now), static_cast<std::uint64_t>(n));
      }
      const std::uint64_t gap = reassembler.stats().framesDropped - netLost;
      if (gap) {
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
      std::lock_guard lock(statsMutex);
      ++completed;
      jitter.update(frame.sendTimestampUs, static_cast<std::int64_t>(now));
      item.netUs = clock.networkUs(now, frame.sendTimestampUs);
      if (item.netUs) netTimes.add(static_cast<std::int64_t>(now), *item.netUs);
    }
    // A delta frame after a loss refers to pictures that never arrived: it is never decoded.
    if (chainBroken && !frame.keyframe) {
      lost(1);
      return;
    }
    item.frame = std::move(frame);
    std::size_t discarded = 0;  // frames that will never be decoded
    {
      std::lock_guard lock(queueMutex);
      if (item.frame.keyframe) {
        // A keyframe needs nothing before it.
        discarded = queue.size();
        queue.clear();
        if (awaitKey) needKeyDecoder = false;
        awaitKey = false;
      } else if (awaitKey) {
        discarded = 1;
      } else if (queue.size() >= kMaxQueuedFrames) {
        discarded = queue.size() + 1;
        queue.clear();
        awaitKey = true;
        ++overflows;
        needKeyDecoder = true;
      }
      if (!awaitKey) {
        item.overflows = overflows;
        queue.push_back(std::move(item));
      }
    }
    if (discarded) lost(discarded);
    queueSignal.notify_one();
  }

  // -------------------------------------------------------------------- decode thread
  void decodeThread(std::promise<std::string>& ready) {
    bool reported = false;
    bool showing = false;
    try {
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
      const auto decoder = createDecoder();
      DecodeConfig config;
      {
        std::lock_guard lock(queueMutex);
        config = decodeConfig;
        reconfigure = false;
      }
      std::string error;
      if (!decoder->configure(config, &error)) {
        ready.set_value(error.empty() ? "no decoder" : error);
        return;
      }
      setActive(decoder->active());
      reported = true;
      ready.set_value({});
      decodeLoop(*decoder, showing);
    } catch (const std::exception& e) {
      log::error("session: decode thread failed: {}", std::string(e.what()));
      if (!reported) ready.set_value(e.what());
    } catch (...) {
      log::error("session: decode thread failed");
      if (!reported) ready.set_value("decoder failed");
    }
    try {
      if (showing) presenter.clear();
    } catch (...) {
      log::warn("session: cannot clear the picture");
    }
  }

  bool overtaken(const QueuedFrame& item) {
    std::lock_guard lock(queueMutex);
    return item.overflows != overflows;
  }

  void setActive(codec::DecoderKind kind) {
    std::lock_guard lock(statsMutex);
    active = kind;
  }

  void decodeLoop(IDecoder& decoder, bool& showing) {
    struct Meta {
      std::uint64_t completeUs;
      std::optional<std::uint32_t> netUs;
    };
    std::map<std::int64_t, Meta> meta;  // by tag; a decoder may hold a few pictures back
    bool waitingKey = false;
    std::int64_t sequence = 0;
    std::uint64_t lastPresentUs = 0;
    for (;;) {
      QueuedFrame item;
      std::optional<DecodeConfig> changed;
      {
        std::unique_lock lock(queueMutex);
        queueSignal.wait(lock, [this] { return stop || reconfigure || !queue.empty(); });
        if (stop) return;
        if (reconfigure) {
          reconfigure = false;
          changed = decodeConfig;
        } else {
          item = std::move(queue.front());
          queue.pop_front();
        }
      }
      if (changed) {
        std::string error;
        if (!decoder.configure(*changed, &error)) log::error("session: decoder: {}", error);
        setActive(decoder.active());
        meta.clear();
        waitingKey = true;
        needKeyDecoder = true;
        continue;
      }
      if ((waitingKey && !item.frame.keyframe) || overtaken(item)) {
        lost(1);
        continue;
      }

      // The tag is the frame id in the low half, so that a presenter can tell pictures apart.
      const std::int64_t tag = (++sequence << 32) | item.frame.frameId;
      meta[tag] = {item.completeUs, item.netUs};
      while (meta.size() > 64) meta.erase(meta.begin());
      std::optional<DecodedFrame> picture;
      const std::uint64_t before = nowUs();
      const bool ok = decoder.decode(item.frame.data, item.frame.keyframe, tag,
                                     [&picture](const DecodedFrame& f) { picture = f; });
      const std::uint64_t after = nowUs();
      setActive(decoder.active());
      if (!ok) {
        waitingKey = true;
        needKeyDecoder = true;
        lost(1);
        continue;
      }
      waitingKey = false;
      // The queue may have overflowed while this frame was being decoded.
      bool stale;
      {
        std::lock_guard lock(queueMutex);
        stale = item.overflows != overflows;
        if (!stale) needKeyDecoder = false;
      }
      if (stale) {
        waitingKey = true;
        lost(1);
        continue;
      }
      {
        std::lock_guard lock(statsMutex);
        ++decoded;
        loss.add(static_cast<std::int64_t>(after), 1, 0);
        decodeTime.add(static_cast<std::int64_t>(after), static_cast<double>(after - before));
        if (picture) {
          width = picture->width;
          height = picture->height;
        }
      }
      if (!picture) continue;
      {
        std::lock_guard lock(queueMutex);
        // Behind: decode on, show only the newest.
        if (!queue.empty() && nowUs() - lastPresentUs < kMaxPresentGapUs) continue;
      }
      const PresentResult result = presenter.present(*picture);
      showing = true;
      if (result.status != PresentStatus::Ok && result.status != PresentStatus::Occluded) continue;
      lastPresentUs = result.presentedUs;
      ++presentedTotal;
      const auto it = meta.find(picture->tag);
      std::lock_guard lock(statsMutex);
      const auto now = static_cast<std::int64_t>(result.presentedUs);
      ++presented;
      fps.tick(now);
      if (it == meta.end()) continue;
      const double shownUs = static_cast<double>(result.presentedUs - std::min(result.presentedUs, it->second.completeUs));
      displayTimes.add(now, shownUs);
      if (it->second.netUs && pcAtUs && result.presentedUs - pcAtUs < kHostStatsStaleUs)
        totalTimes.add(now, static_cast<double>(pcUs) + *it->second.netUs + shownUs);
      meta.erase(meta.begin(), std::next(it));
    }
  }

  // Fills the stream part of `out`.
  void read(LinkStats& out) {
    std::lock_guard lock(statsMutex);
    const std::uint64_t nowValue = nowUs();
    const auto now = static_cast<std::int64_t>(nowValue);
    if (pcAtUs && nowValue - pcAtUs < kHostStatsStaleUs) out.pcMs = pcUs / 1000.0;
    if (netTimes.count(now)) out.netMs = netTimes.medianUs(now) / 1000.0;
    if (displayTimes.count(now)) out.displayMs = displayTimes.medianUs(now) / 1000.0;
    if (totalTimes.count(now)) {
      out.latencyMs = totalTimes.medianUs(now) / 1000.0;
      out.latencyP95Ms = totalTimes.p95Us(now) / 1000.0;
    }
    if (jitter.samples() > 1) out.jitterMs = jitter.jitterUs() / 1000.0;
    if (packets) {
      out.kbps = bitrate.bitsPerSecond(now) / 1000.0;
      out.fps = fps.fps(now);
    }
    if (decoded || dropped) out.lossPct = loss.lossRate(now) * 100.0;
    if (width > 0) {
      out.width = width;
      out.height = height;
    }
    out.decoder = active;
    out.framesDecoded = decoded;
    out.framesPresented = presented;
    out.framesDropped = dropped;
  }
};

struct Event {
  enum class Type { Connection, Authenticated, Refused, Message, Closed, Unpair } type = Type::Unpair;
  int connection = 0;
  std::unique_ptr<net::ControlChannel> channel;
  proto::ControlMessage message;
  std::string reason;
  std::uint64_t atUs = 0;
  crypto::PeerInfo peer;                                    // Authenticated
  crypto::SessionKeys keys;                                 // Authenticated
  bool newlyPaired = false;                                 // Authenticated
  crypto::HandshakeError error = crypto::HandshakeError::None;  // Refused
};

struct Connection {
  int id = 0;
  std::uint64_t sinceUs = 0;
  // Channel thread only; released once the handshake has succeeded.
  std::unique_ptr<crypto::DisplayHandshake> handshake;
  bool open = false;  // authenticated: messages go to the control thread
  bool dead = false;  // the handshake failed

  // Control thread, from authentication on.
  crypto::PeerInfo peer;
  crypto::SessionKeys keys;
  std::uint64_t authUs = 0;
  std::set<std::uint32_t> sessionIds;  // used on this connection (nonce reuse)

  std::unique_ptr<net::ControlChannel> channel;  // last: its thread ends before the rest goes
};

std::int64_t unixNow() { return static_cast<std::int64_t>(std::time(nullptr)); }

std::string hex(const std::uint8_t* data, std::size_t size) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string out;
  for (std::size_t i = 0; i < size; ++i) {
    out += kDigits[data[i] >> 4];
    out += kDigits[data[i] & 15];
  }
  return out;
}

int ceilSeconds(std::chrono::milliseconds t) { return static_cast<int>((t.count() + 999) / 1000); }

}  // namespace

struct DisplaySession::Impl {
  Impl(IPresenter& p, SessionConfig c, SessionCallbacks cb)
      : presenter(p), config(std::move(c)), callbacks(std::move(cb)), store(config.dataDir / "trust.json") {
    std::string error;
    if (auto loaded = net::loadOrCreateIdentity(config.dataDir, &error))
      identity.emplace(std::move(*loaded));
    else
      log::error("session: no device identity: {}", error);
    code.setOpen(!store.only());
  }

  IPresenter& presenter;
  SessionConfig config;  // deviceName, autoConnect and decode are guarded by stateMutex
  const SessionCallbacks callbacks;

  std::optional<net::DeviceIdentity> identity;  // set once, in the constructor
  net::TrustStore store;
  std::mutex ownerMutex;  // makes "check the owner, then change it" one step
  mutable crypto::PairingCode code{net::randomBytes};
  std::atomic<bool> connected{false};  // an authenticated Host is there

  net::ControlListener listener;
  std::thread controlThread;
  std::thread acceptThread;
  std::atomic<bool> stopping{false};
  std::atomic<std::uint64_t> presentedTotal{0};

  std::mutex eventMutex;
  std::condition_variable eventSignal;
  std::deque<Event> events;

  // Shared with stats() and the setters.
  mutable std::mutex stateMutex;
  SessionState state = SessionState::NotListening;
  std::uint16_t listenPort = 0;
  std::string hostName, hostAddress;
  std::shared_ptr<Stream> stream;  // created, replaced and released by the control thread only
  int fpsConfigured = 0, kbpsConfigured = 0, widthConfigured = 0, heightConfigured = 0;
  std::uint64_t keyframeRequests = 0;

  // Control thread only.
  std::unique_ptr<Connection> host;                  // authenticated
  std::vector<std::unique_ptr<Connection>> pending;  // handshake not finished, oldest first
  net::MdnsResponder responder;
  std::optional<discovery::ServiceInfo> announced;
  int nextConnection = 0;
  std::uint64_t streamStartUs = 0, nextPingUs = 0, nextStatsUs = 0, lastKeyRequestUs = 0;
  int pings = 0;

  void post(Event e) {
    {
      std::lock_guard lock(eventMutex);
      events.push_back(std::move(e));
    }
    eventSignal.notify_one();
  }

  bool listenNow() {
    bool ok = listener.listen(config.port);
    if (!ok && config.port != 0) ok = listener.listen(0);
    std::lock_guard lock(stateMutex);
    listenPort = ok ? listener.localPort() : 0;
    state = ok ? SessionState::Waiting : SessionState::NotListening;
    return ok;
  }

  void acceptLoop() {
    try {
      while (!stopping) {
        auto channel = listener.accept(200, {.idleTimeoutMs = config.idleTimeoutMs});
        if (!channel) {
          std::this_thread::sleep_for(std::chrono::milliseconds(listener.localPort() ? 0 : 200));
          continue;
        }
        Event e;
        e.type = Event::Type::Connection;
        e.channel = std::move(channel);
        post(std::move(e));
      }
    } catch (...) {
      log::error("session: accept thread failed");
    }
  }

  void controlLoop() {
    std::uint64_t nextListenUs = 0;
    while (!stopping) {
      std::deque<Event> batch;
      {
        std::unique_lock lock(eventMutex);
        eventSignal.wait_for(lock, std::chrono::milliseconds(20), [this] { return !events.empty() || stopping; });
        batch.swap(events);
      }
      for (Event& e : batch) {
        try {
          handle(e);
        } catch (const std::exception& ex) {
          log::error("session: {}", std::string(ex.what()));
          end(EndReason::ProtocolError, ex.what());
        }
      }
      const std::uint64_t now = nowUs();
      if (!listener.localPort() && now >= nextListenUs) {
        listenNow();
        nextListenUs = now + 1'000'000;
      }
      const auto limit = static_cast<std::uint64_t>(config.handshakeTimeoutMs) * 1000;
      std::erase_if(pending, [&](const std::unique_ptr<Connection>& c) {
        if (now - c->sinceUs <= limit) return false;
        c->channel->send(proto::Bye{"handshake timeout"});
        return true;
      });
      timers(now);
      announce();
    }
  }

  // ------------------------------------------------------------------ discovery
  std::uint32_t pairState() const {
    if (connected) return 3;
    return store.only() ? 2u : 1u;
  }

  void announce() {
    discovery::ServiceInfo info;
    {
      std::lock_guard lock(stateMutex);
      info.name = config.deviceName;
      info.autoConnect = config.autoConnect;
      info.port = listenPort;
    }
    if (!config.announce || !info.port) return;
    info.id = identity->deviceId;
    info.version = config.appVersion;
    info.protocol = static_cast<int>(proto::kProtocolVersion);
    const std::uint32_t s = pairState();
    info.state = s == 3   ? discovery::DeviceState::Busy
                 : s == 2 ? discovery::DeviceState::Paired
                          : discovery::DeviceState::Pairing;
    info.fingerprint = hex(identity->key.publicKey().data(), 8);
    if (announced == info) return;
    announced = info;
    responder.start(std::move(info));  // updates a running one
  }

  // ------------------------------------------------------------------ handshake (channel thread)
  std::optional<crypto::Key32> ownerKey() const {
    const auto owner = store.only();
    return owner ? std::optional(owner->publicKey) : std::nullopt;
  }

  bool storeOwner(const crypto::PeerInfo& peer) {
    std::lock_guard lock(ownerMutex);
    const auto current = store.only();
    if (current && current->publicKey != peer.identityKey) return false;  // another one was faster
    if (!store.setOnly({peer.id, peer.name, peer.identityKey, 0, unixNow(), {}})) return false;
    code.setOpen(false);
    return true;
  }

  std::unique_ptr<crypto::DisplayHandshake> makeHandshake() {
    std::string name;
    bool autoConnect;
    {
      std::lock_guard lock(stateMutex);
      name = config.deviceName;
      autoConnect = config.autoConnect;
    }
    crypto::DisplayHandshakeConfig c{{identity->deviceId, name, config.appVersion, identity->key}};
    c.random = net::randomBytes;
    c.pairState = pairState();
    c.autoConnect = autoConnect;
    c.gate = &code;
    c.ownerKey = [this] { return ownerKey(); };
    c.storeOwner = [this](const crypto::PeerInfo& peer) { return storeOwner(peer); };
    return std::make_unique<crypto::DisplayHandshake>(std::move(c));
  }

  void received(Connection& c, net::ControlChannel& channel, std::span<const std::uint8_t> body,
                const proto::ControlMessage& message) {
    if (c.dead) return;
    if (c.open) {
      Event e;
      e.type = Event::Type::Message;
      e.connection = c.id;
      e.message = message;
      e.atUs = nowUs();
      post(std::move(e));
      return;
    }
    if (!c.handshake) c.handshake = makeHandshake();
    const crypto::HandshakeStep step = c.handshake->receive(body, message);
    const crypto::HandshakeResult& result = c.handshake->result();
    Event e;
    e.connection = c.id;
    if (step.done && result.ok()) {
      // docs/03-protocol.md §3.1: open with the new key before AuthResult leaves, seal after it.
      channel.secureReceive(result.keys.controlRecv);
      channel.sendBodyAndSecure(step.send.front(), result.keys.controlSend);
      c.open = true;
      e.type = Event::Type::Authenticated;
      e.peer = result.peer;
      e.keys = result.keys;
      e.newlyPaired = result.newlyPaired;
    } else {
      for (const auto& reply : step.send) channel.sendBody(reply);
      if (!step.done) return;
      c.dead = true;
      channel.close();
      e.type = Event::Type::Refused;
      e.error = result.error;
      e.reason = result.detail;
    }
    c.handshake.reset();
    post(std::move(e));
  }

  // ------------------------------------------------------------------ events
  std::unique_ptr<Connection> takePending(int id) {
    const auto it = std::find_if(pending.begin(), pending.end(), [id](const auto& c) { return c->id == id; });
    if (it == pending.end()) return nullptr;
    auto out = std::move(*it);
    pending.erase(it);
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
      case Event::Type::Refused:
        if (!takePending(e.connection)) break;
        log::info("session: connection refused: {} ({})", std::string(crypto::toString(e.error)), e.reason);
        if (e.error == crypto::HandshakeError::Version && !host && callbacks.onEnded)
          callbacks.onEnded(EndReason::VersionMismatch, e.reason);
        break;
      case Event::Type::Message:
        if (host && e.connection == host->id) message(e);
        break;
      case Event::Type::Closed:
        if (host && e.connection == host->id)
          end(e.reason == "idle timeout" ? EndReason::Timeout : EndReason::ConnectionLost, e.reason);
        else
          takePending(e.connection);
        break;
      case Event::Type::Unpair:
        if (host && ownerKey() != std::optional(host->peer.identityKey)) {
          host->channel->send(proto::Bye{"unpaired"});
          end(EndReason::Unpaired, "unpaired");
        }
        break;
    }
  }

  void accepted(std::unique_ptr<net::ControlChannel> channel) {
    if (pending.size() >= kMaxPendingConnections) pending.erase(pending.begin());
    auto c = std::make_unique<Connection>();
    c->id = ++nextConnection;
    c->sinceUs = nowUs();
    c->channel = std::move(channel);
    Connection* const connection = c.get();
    net::ControlChannel* const raw = c->channel.get();
    const int id = c->id;
    pending.push_back(std::move(c));
    raw->start(
        net::ControlChannel::RawMessageHandler(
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
    const std::string address = net::Endpoint{next->channel->peer().ip, 0}.toString();
    bool isOwner = false;
    {
      std::lock_guard lock(ownerMutex);
      // Unpaired while the event was on its way: no session.
      if (auto owner = store.only(); owner && owner->publicKey == e.peer.identityKey) {
        isOwner = true;
        owner->id = e.peer.id;
        owner->name = e.peer.name;
        owner->lastSeen = unixNow();
        owner->lastAddress = address;
        if (!store.setOnly(*owner)) log::warn("session: cannot update trust.json");
      }
    }
    if (!isOwner) {
      next->channel->send(proto::Bye{"unpaired"});
      return;
    }
    if (host) {
      host->channel->send(proto::Bye{"replaced by a new connection"});
      end(EndReason::Replaced, "replaced by a new connection");
    }
    host = std::move(next);
    host->peer = e.peer;
    host->keys = e.keys;
    host->authUs = nowUs();
    connected = true;
    // Pings start at once: opening capture and encoder can take the Host longer than the idle
    // timeout, and only Ping / Pong flow until it has.
    nextPingUs = host->authUs;
    pings = 0;
    {
      std::lock_guard lock(stateMutex);
      state = SessionState::Connected;
      hostName = e.peer.name;
      hostAddress = address;
    }
    if (e.newlyPaired && callbacks.onPaired) callbacks.onPaired(e.peer.name);
  }

  void message(const Event& e) {
    if (std::holds_alternative<proto::Bye>(e.message)) {
      end(EndReason::HostLeft, std::get<proto::Bye>(e.message).reason);
      return;
    }
    if (const auto* start = std::get_if<proto::StartStream>(&e.message)) {
      startStream(*start);
      return;
    }
    const auto current = stream;
    if (!current) return;
    if (const auto* pong = std::get_if<proto::Pong>(&e.message)) {
      std::lock_guard lock(current->statsMutex);
      current->clock.add(pong->t0Us, pong->hostUs, e.atUs);
    } else if (const auto* hs = std::get_if<proto::HostStats>(&e.message)) {
      if (hs->sessionId != current->sessionId) return;
      std::lock_guard lock(current->statsMutex);
      current->pcUs = hs->captureToSendUs;
      current->pcAtUs = e.atUs;
    } else if (const auto* update = std::get_if<proto::ConfigUpdate>(&e.message)) {
      if (update->sessionId != current->sessionId) return;
      std::lock_guard lock(stateMutex);
      widthConfigured = static_cast<int>(update->width);
      heightConfigured = static_cast<int>(update->height);
      fpsConfigured = static_cast<int>(update->fps);
      kbpsConfigured = static_cast<int>(update->bitrateKbps);
    }
  }

  void startStream(const proto::StartStream& s) {
    const auto refuse = [&](EndReason reason, const std::string& why) {
      host->channel->send(proto::StreamStarted{s.sessionId, 0, why});
      end(reason, why);
    };
    if (s.sessionId == 0) return refuse(EndReason::ProtocolError, "session id 0");
    if (!host->sessionIds.insert(s.sessionId).second) return refuse(EndReason::ProtocolError, "session id reused");

    releaseStream();  // a new StartStream replaces the running one
    DecodeConfig decode;
    {
      std::lock_guard lock(stateMutex);
      decode = config.decode;
    }
    if (s.width > 0 && s.width <= 8192 && s.height > 0 && s.height <= 8192) {
      decode.width = static_cast<int>(s.width);
      decode.height = static_cast<int>(s.height);
    }
    auto next = std::make_shared<Stream>(presenter, s.sessionId, host->channel->peer().ip, decode, presentedTotal);
    if (s.encrypted) {
      next->cipher = net::AesGcm::create(host->keys.mediaKey(s.sessionId));
      if (!next->cipher) return refuse(EndReason::MediaFailed, "cannot set up decryption");
    }
    std::string error;
    bool mediaFailed = false;
    if (!next->start(&error, &mediaFailed))
      return refuse(mediaFailed ? EndReason::MediaFailed : EndReason::DecoderFailed, error);
    const std::uint16_t udpPort = next->socket.localPort();
    std::string name;
    {
      std::lock_guard lock(stateMutex);
      stream = next;
      widthConfigured = decode.width;
      heightConfigured = decode.height;
      fpsConfigured = static_cast<int>(s.fps);
      kbpsConfigured = static_cast<int>(s.bitrateKbps);
      keyframeRequests = 0;
      name = hostName;
    }
    streamStartUs = nowUs();
    nextPingUs = streamStartUs;  // a fast round again, for the stream's clock
    nextStatsUs = streamStartUs + kStatsIntervalUs;
    lastKeyRequestUs = 0;
    pings = 0;
    host->channel->send(proto::StreamStarted{s.sessionId, udpPort, {}});
    if (callbacks.onStarted) callbacks.onStarted(name);
  }

  void timers(std::uint64_t now) {
    if (!host) return;
    const auto current = stream;
    if (!current && now - host->authUs > static_cast<std::uint64_t>(config.startTimeoutMs) * 1000) {
      host->channel->send(proto::Bye{"no StartStream"});
      end(EndReason::StartTimeout, "no StartStream");
      return;
    }
    if (now >= nextPingUs) {
      host->channel->send(proto::Ping{nowUs()});
      ++pings;
      nextPingUs = now + (current && pings < 5 ? 100'000 : 1'000'000);
    }
    if (!current) return;  // Pongs until here only keep the connection alive
    const std::uint64_t first = current->firstPacketUs;
    bool wanted = current->needKeyDecoder;
    if (current->needKeyNet) {
      // At the very start the first keyframe may simply still be on its way.
      bool anyFrame;
      {
        std::lock_guard lock(current->statsMutex);
        anyFrame = current->completed > 0;
      }
      wanted = wanted || anyFrame || (first && now - first > kStartGraceUs) || now - streamStartUs > 2 * kStartGraceUs;
    }
    if (wanted && now - lastKeyRequestUs >= kKeyframeIntervalUs) {
      lastKeyRequestUs = now;
      host->channel->send(proto::KeyframeRequest{current->sessionId});
      std::lock_guard lock(stateMutex);
      ++keyframeRequests;
    }
    if (now >= nextStatsUs) {
      nextStatsUs = now + kStatsIntervalUs;
      proto::StatsReport r;
      r.sessionId = current->sessionId;
      {
        std::lock_guard lock(current->statsMutex);
        const auto t = static_cast<std::int64_t>(now);
        r.packetsReceived = current->packets;
        r.framesCompleted = current->completed;
        r.framesDropped = current->dropped;
        r.jitterUs = static_cast<std::uint32_t>(current->jitter.jitterUs());
        r.latencyUs = static_cast<std::uint32_t>(current->totalTimes.medianUs(t));
        r.decodeUs = static_cast<std::uint32_t>(current->decodeTime.medianUs(t));
        r.renderFpsX100 = static_cast<std::uint32_t>(current->fps.fps(t) * 100.0);
        r.recvKbps = static_cast<std::uint32_t>(current->bitrate.bitsPerSecond(t) / 1000.0);
      }
      host->channel->send(r);
    }
  }

  void releaseStream() {
    std::shared_ptr<Stream> old;
    {
      std::lock_guard lock(stateMutex);
      old = std::move(stream);
      stream.reset();
    }
    if (old) old->shutdown();
  }

  // Ends the Host's session and goes back to waiting.
  void end(EndReason reason, const std::string& detail) {
    if (!host) return;
    releaseStream();
    {
      std::lock_guard lock(ownerMutex);
      if (ownerKey() == std::optional(host->peer.identityKey)) store.touch(host->peer.id);
    }
    host.reset();
    connected = false;
    {
      std::lock_guard lock(stateMutex);
      state = listener.localPort() ? SessionState::Waiting : SessionState::NotListening;
      hostName.clear();
      hostAddress.clear();
    }
    log::info("session: ended: {}", detail);
    if (callbacks.onEnded) callbacks.onEnded(reason, detail);
  }

  void run() {
    try {
      controlLoop();
    } catch (const std::exception& e) {
      log::error("session: control thread failed: {}", std::string(e.what()));
    } catch (...) {
      log::error("session: control thread failed");
    }
    try {
      if (host) host->channel->send(proto::Bye{"display closed"});
      end(EndReason::Stopped, "stopped");
      pending.clear();
      responder.stop();  // says goodbye
      announced.reset();
    } catch (...) {
      log::error("session: shutdown failed");
    }
  }
};

DisplaySession::DisplaySession(IPresenter& presenter, SessionConfig config, SessionCallbacks callbacks)
    : impl_(std::make_unique<Impl>(presenter, std::move(config), std::move(callbacks))) {}

DisplaySession::~DisplaySession() { stop(); }

bool DisplaySession::start() {
  if (!impl_->identity) return false;
  if (impl_->controlThread.joinable()) return port() != 0;
  impl_->stopping = false;
  const bool listening = impl_->listenNow();
  impl_->controlThread = std::thread([p = impl_.get()] { p->run(); });
  impl_->acceptThread = std::thread([p = impl_.get()] { p->acceptLoop(); });
  return listening;
}

void DisplaySession::stop() {
  Impl& impl = *impl_;
  if (!impl.controlThread.joinable()) return;
  {
    std::lock_guard lock(impl.eventMutex);
    impl.stopping = true;
  }
  impl.eventSignal.notify_all();
  if (impl.acceptThread.joinable()) impl.acceptThread.join();
  impl.controlThread.join();
  impl.listener.close();
  impl.events.clear();  // no other thread is left
  std::lock_guard lock(impl.stateMutex);
  impl.state = SessionState::NotListening;
  impl.listenPort = 0;
}

std::uint16_t DisplaySession::port() const {
  std::lock_guard lock(impl_->stateMutex);
  return impl_->listenPort;
}

std::string DisplaySession::deviceId() const { return impl_->identity ? impl_->identity->deviceId : std::string(); }

PairingStatus DisplaySession::pairing() const {
  PairingStatus out;
  if (const auto owner = impl_->store.only()) {
    out.paired = true;
    out.ownerName = owner->name;
    out.lastSeen = owner->lastSeen;
    return out;
  }
  out.lockSeconds = ceilSeconds(impl_->code.lockRemaining());
  if (out.lockSeconds > 0) return out;
  out.code = impl_->code.code();
  out.secondsLeft = ceilSeconds(impl_->code.remaining());
  out.attempts = crypto::PairingCode::kMaxAttempts - impl_->code.attemptsLeft();
  return out;
}

void DisplaySession::newCode() { impl_->code.newCode(); }

bool DisplaySession::unpair() {
  {
    std::lock_guard lock(impl_->ownerMutex);
    // More than one entry only in an edited file.
    while (const auto owner = impl_->store.only())
      if (!impl_->store.remove(owner->id)) return false;
    impl_->code.newCode();
    impl_->code.setOpen(true);
  }
  Event e;
  e.type = Event::Type::Unpair;
  impl_->post(std::move(e));
  return true;
}

void DisplaySession::setAutoConnect(bool on) {
  std::lock_guard lock(impl_->stateMutex);
  impl_->config.autoConnect = on;
}

LinkStats DisplaySession::stats() const {
  LinkStats out;
  std::shared_ptr<Stream> stream;
  {
    std::lock_guard lock(impl_->stateMutex);
    out.state = impl_->state;
    out.hostName = impl_->hostName;
    out.hostAddress = impl_->hostAddress;
    stream = impl_->stream;
    if (stream) {
      out.streaming = true;
      out.width = impl_->widthConfigured;
      out.height = impl_->heightConfigured;
      out.fpsConfigured = impl_->fpsConfigured;
      out.kbpsConfigured = impl_->kbpsConfigured;
      out.keyframeRequests = impl_->keyframeRequests;
    }
  }
  if (stream) stream->read(out);
  return out;
}

std::uint64_t DisplaySession::framesPresentedTotal() const { return impl_->presentedTotal; }

void DisplaySession::setDeviceName(std::string name) {
  std::lock_guard lock(impl_->stateMutex);
  impl_->config.deviceName = std::move(name);
}

void DisplaySession::setDecodeConfig(const DecodeConfig& config) {
  std::shared_ptr<Stream> stream;
  {
    std::lock_guard lock(impl_->stateMutex);
    impl_->config.decode = config;
    stream = impl_->stream;
  }
  if (!stream) return;
  {
    std::lock_guard lock(stream->queueMutex);
    DecodeConfig next = config;
    next.width = stream->decodeConfig.width;
    next.height = stream->decodeConfig.height;
    stream->decodeConfig = next;
    stream->reconfigure = true;
  }
  stream->queueSignal.notify_all();
}

}  // namespace ed::display
