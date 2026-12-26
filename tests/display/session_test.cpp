// SPDX-License-Identifier: GPL-3.0-only
// DisplaySession against a fake Host on 127.0.0.1 (the real HostHandshake, net-win32 + fragmenter),
// software decoder, no window; and what the Display keeps on disk and in the registry.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>
#include <vector>

#include "ed/crypto/handshake.h"
#include "ed/display/autostart.h"
#include "ed/display/session.h"
#include "ed/net/aes_gcm.h"
#include "ed/net/clock.h"
#include "ed/net/control_channel.h"
#include "ed/net/random.h"
#include "ed/net/udp_socket.h"
#include "ed/proto/fragmenter.h"
#include "live_display_view_model.h"

namespace {

using namespace ed;
using namespace std::chrono_literals;
using display::DisplaySession;
using crypto::HandshakeError;
using display::EndReason;
using display::SessionState;

constexpr std::uint64_t kClockOffset = 9'876'543'210ull;  // Host clock - Display clock, above 2^32

template <class F> bool waitFor(F condition, std::chrono::milliseconds limit = 3000ms) {
  const auto deadline = std::chrono::steady_clock::now() + limit;
  while (!condition()) {
    if (std::chrono::steady_clock::now() > deadline) return false;
    std::this_thread::sleep_for(5ms);
  }
  return true;
}

struct AccessUnit {
  std::vector<std::uint8_t> data;
  bool keyframe = false;
};

// Every access unit of the clips starts with an access unit delimiter.
std::vector<AccessUnit> loadClip(const std::string& name) {
  std::ifstream in(std::string(ED_DISPLAY_TEST_ASSETS) + "/" + name, std::ios::binary);
  const std::vector<std::uint8_t> d{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  std::vector<AccessUnit> out;
  std::size_t start = 0;
  bool key = false;
  for (std::size_t i = 0; i + 4 < d.size(); ++i) {
    if (d[i] != 0 || d[i + 1] != 0 || d[i + 2] != 1) continue;
    const int type = d[i + 3] & 0x1F;
    const std::size_t code = (i > 0 && d[i - 1] == 0) ? i - 1 : i;
    if (type == 9 && code > start) {
      out.push_back({{d.begin() + static_cast<std::ptrdiff_t>(start), d.begin() + static_cast<std::ptrdiff_t>(code)}, key});
      start = code;
      key = false;
    }
    key = key || type == 5;
    i += 2;
  }
  if (start < d.size()) out.push_back({{d.begin() + static_cast<std::ptrdiff_t>(start), d.end()}, key});
  return out;
}

struct FakePresenter : display::IPresenter {
  std::mutex mutex;
  std::vector<std::uint32_t> ids;  // frame ids presented
  int width = 0, height = 0, cleared = 0;

  // While held, present() does not return: a Display too slow to keep up with the stream.
  std::condition_variable released;
  bool held = false;
  int waiting = 0;

  void hold() {
    std::lock_guard lock(mutex);
    held = true;
  }
  void release() {
    {
      std::lock_guard lock(mutex);
      held = false;
    }
    released.notify_all();
  }
  bool stuck() {
    std::lock_guard lock(mutex);
    return waiting > 0;
  }

  bool attach(HWND) override { return true; }
  display::PresentResult present(const display::DecodedFrame& f) override {
    std::unique_lock lock(mutex);
    ++waiting;
    released.wait_for(lock, 10s, [this] { return !held; });
    --waiting;
    ids.push_back(static_cast<std::uint32_t>(f.tag & 0xFFFFFFFF));
    width = f.width;
    height = f.height;
    return {display::PresentStatus::Ok, net::nowUs()};
  }
  void setOverlay(const display::OverlayBitmap*) override {}
  void setOverlays(const display::OverlayBitmap*, std::size_t) override {}
  display::PresentResult clear() override {
    std::lock_guard lock(mutex);
    ++cleared;
    return {display::PresentStatus::Ok, net::nowUs()};
  }
  void setVsync(bool) override {}
  void invalidate() override {}
  bool snapshot(int, int, display::Snapshot&) override { return false; }

  std::vector<std::uint32_t> presented() {
    std::lock_guard lock(mutex);
    return ids;
  }
};

// What one computer keeps between connections.
struct Computer {
  std::string id = "host-id";
  std::string name = "study-pc";
  crypto::Identity identity = *crypto::Identity::generate(net::randomBytes);
  std::optional<crypto::Key32> display;  // stored when it paired
};

class FakeHost {
 public:
  explicit FakeHost(Computer& computer) : computer_(computer) {}
  ~FakeHost() { drop(); }

  bool answerPings = true;  // set before connect()

  // TCP only: nothing is sent.
  bool dial(std::uint16_t port, net::Endpoint target = {}) {
    if (!target.ip) target = {0x7F000001, port};
    std::string error;
    channel_ = net::ControlChannel::connect(target, 2000, &error);
    if (!channel_) return false;
    remote_ = target;
    // Not channel_: reset() clears that before the destructor has joined the receive thread.
    net::ControlChannel* channel = channel_.get();
    channel->start(
        net::ControlChannel::RawMessageHandler(
            [this, channel](std::span<const std::uint8_t> body, const proto::ControlMessage& m) {
              received(*channel, body, m);
            }),
        [this](std::string) { closed_ = true; });
    return true;
  }

  // dial() and the handshake; with a code it pairs. None = authenticated.
  HandshakeError connect(std::uint16_t port, std::optional<std::string> code = {}, net::Endpoint target = {}) {
    crypto::HostHandshakeConfig c{{computer_.id, computer_.name, "test", computer_.identity}, net::randomBytes, code};
    c.knownDisplayKey = [this](const std::string&) { return computer_.display; };
    c.storeDisplay = [this](const crypto::PeerInfo& peer) {
      computer_.display = peer.identityKey;
      return true;
    };
    handshake_ = std::make_unique<crypto::HostHandshake>(std::move(c));
    const auto hello = handshake_->start();
    if (!dial(port, target)) return HandshakeError::PeerClosed;
    for (const auto& body : hello.send) channel_->sendBody(body);
    waitFor([this] { return done_.load() || closed_.load(); });
    std::lock_guard lock(mutex_);
    return done_ ? result_.error : HandshakeError::PeerClosed;
  }
  const crypto::HandshakeResult& result() const { return result_; }

  // Closes without saying Bye.
  void drop() {
    channel_.reset();
    udp_.close();
  }

  template <class T> std::optional<T> find() {
    std::lock_guard lock(mutex_);
    for (const auto& m : messages_)
      if (const auto* t = std::get_if<T>(&m)) return *t;
    return std::nullopt;
  }
  template <class T> std::optional<T> await() {
    waitFor([this] { return find<T>().has_value(); });
    return find<T>();
  }

  // Returns the UDP port; 0 when refused.
  std::uint16_t startStream(std::uint32_t session = 77, bool encrypted = false) {
    session_ = session;
    {
      std::lock_guard lock(mutex_);
      std::erase_if(messages_, [](const auto& m) { return std::holds_alternative<proto::StreamStarted>(m); });
    }
    encrypt(encrypted);
    channel_->send(proto::StartStream{session, 320, 180, 30, 8000, encrypted});
    const auto reply = await<proto::StreamStarted>();
    if (!reply || !reply->error.empty()) return 0;
    udp_.connect({remote_.ip, static_cast<std::uint16_t>(reply->udpPort)});
    return static_cast<std::uint16_t>(reply->udpPort);
  }

  // Whether the media packets that follow are sealed.
  void encrypt(bool on) {
    encryption_ = {};
    cipher_.reset();
    if (!on) return;
    cipher_ = net::AesGcm::create(result_.keys.mediaKey(session_));
    encryption_.cipher = cipher_.get();
  }

  // Sends one frame and lets one frame interval pass; `lose` sends nothing but uses up the frame id.
  std::uint32_t frame(const AccessUnit& au, bool lose = false, std::chrono::milliseconds pace = 20ms) {
    const std::uint32_t id = nextFrame_++;
    if (!lose) {
      proto::FragmentParams p{session_, id, au.keyframe, false, proto::PacketType::Video,
                              static_cast<std::uint32_t>(net::nowUs() + kClockOffset)};
      if (cipher_) p.encryption = &encryption_;
      proto::fragment(au.data, p, [this](std::span<const std::uint8_t> packet) { udp_.send(packet); });
    }
    std::this_thread::sleep_for(pace);
    return id;
  }

  void hostStats(std::uint32_t captureToSendUs) {
    channel_->send(proto::HostStats{session_, captureToSendUs, 3000, "software"});
  }
  void send(const proto::ControlMessage& m) { channel_->send(m); }
  int keyframeRequests() {
    std::lock_guard lock(mutex_);
    return keyframeRequests_;
  }
  bool closed() const { return closed_; }
  int pings() const { return pings_; }
  std::uint32_t nextFrame() const { return nextFrame_; }

 private:
  void received(net::ControlChannel& channel, std::span<const std::uint8_t> body, const proto::ControlMessage& m) {
    if (handshake_ && !done_) {
      const auto step = handshake_->receive(body, m);
      for (const auto& reply : step.send) channel.sendBody(reply);
      if (!step.done) return;
      std::lock_guard lock(mutex_);
      result_ = handshake_->result();
      if (result_.ok()) {
        channel.secureReceive(result_.keys.controlRecv);
        channel.secureSend(result_.keys.controlSend);
      }
      done_ = true;
      return;
    }
    if (const auto* ping = std::get_if<proto::Ping>(&m)) {
      ++pings_;
      if (answerPings) channel.send(proto::Pong{ping->t0Us, net::nowUs() + kClockOffset});
      return;
    }
    std::lock_guard lock(mutex_);
    if (std::holds_alternative<proto::KeyframeRequest>(m)) ++keyframeRequests_;
    messages_.push_back(m);
  }

  Computer& computer_;
  std::unique_ptr<crypto::HostHandshake> handshake_;
  crypto::HandshakeResult result_;
  std::atomic<bool> done_{false};
  std::unique_ptr<net::AesGcm> cipher_;
  proto::PacketEncryption encryption_;
  std::unique_ptr<net::ControlChannel> channel_;
  net::Endpoint remote_;
  net::UdpSocket udp_;
  std::mutex mutex_;
  std::vector<proto::ControlMessage> messages_;
  int keyframeRequests_ = 0;
  std::atomic<bool> closed_{false};
  std::atomic<int> pings_{0};
  std::uint32_t session_ = 0;
  std::uint32_t nextFrame_ = 1;
};

struct Events {
  std::mutex mutex;
  std::vector<EndReason> ended;
  std::string started, paired;

  display::SessionCallbacks callbacks() {
    return {[this](const std::string& name) {
              std::lock_guard lock(mutex);
              paired = name;
            },
            [this](const std::string& name) {
              std::lock_guard lock(mutex);
              started = name;
            },
            [this](EndReason reason, const std::string&) {
              std::lock_guard lock(mutex);
              ended.push_back(reason);
            }};
  }
  std::vector<EndReason> ends() {
    std::lock_guard lock(mutex);
    return ended;
  }
};

// A data directory of its own, removed again.
struct TempDir {
  std::filesystem::path path = [] {
    static int counter = 0;
    return std::filesystem::temp_directory_path() /
           ("wifidisplay-display-test-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++counter));
  }();
  TempDir() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
    std::filesystem::create_directories(path);
  }
  ~TempDir() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};

struct Fixture : testing::Test {
  TempDir dir;
  FakePresenter presenter;
  Events events;
  std::vector<AccessUnit> clip = loadClip("clip_320x180.h264");
  Computer computer;
  std::unique_ptr<DisplaySession> session;
  FakeHost host{computer};

  void TearDown() override { presenter.release(); }  // or stopping the session would wait for it

  display::SessionConfig config() {
    display::SessionConfig c;
    c.port = 0;
    c.dataDir = dir.path;
    c.deviceName = "living-room";
    c.appVersion = "test";
    c.announce = false;
    c.decode.decoder = codec::DecoderKind::Software;
    return c;
  }
  void open() { open(config()); }
  void open(display::SessionConfig c) {
    session = std::make_unique<DisplaySession>(presenter, std::move(c), events.callbacks());
    ASSERT_TRUE(session->start());
    ASSERT_NE(session->port(), 0);
  }
  HandshakeError pair(FakeHost& h) { return h.connect(session->port(), session->pairing().code); }
  // A six digit code that is not the shown one.
  std::string wrongCode() {
    std::string code = session->pairing().code;
    code[0] = code[0] == '9' ? '0' : static_cast<char>(code[0] + 1);
    return code;
  }
  bool endsWith(std::vector<EndReason> expected) {
    return waitFor([&] { return events.ends() == expected; });
  }
  void stream(bool encrypted = false) {
    ASSERT_GE(clip.size(), 60u);
    ASSERT_TRUE(clip[0].keyframe);
    open();
    ASSERT_EQ(pair(host), HandshakeError::None);
    ASSERT_NE(host.startStream(77, encrypted), 0);
  }
  void play(FakeHost& h, std::size_t first, std::size_t count) {
    for (std::size_t i = first; i < first + count; ++i) h.frame(clip[i]);
  }
};

TEST_F(Fixture, PairingThenStream) {
  open();
  EXPECT_EQ(session->stats().state, SessionState::Waiting);
  const auto before = session->pairing();
  EXPECT_FALSE(before.paired);
  ASSERT_EQ(before.code.size(), 6u);
  EXPECT_GT(before.secondsLeft, 110);
  EXPECT_EQ(before.attempts, 0);
  EXPECT_EQ(before.lockSeconds, 0);

  ASSERT_EQ(pair(host), HandshakeError::None);
  EXPECT_EQ(host.result().peer.name, "living-room");
  EXPECT_EQ(host.result().peer.id, session->deviceId());
  EXPECT_EQ(host.result().pairState, 1u);
  EXPECT_TRUE(host.result().autoConnect);
  // Connected before any picture: the screen says it is waiting for it.
  EXPECT_TRUE(waitFor([&] { return session->stats().state == SessionState::Connected; }));
  EXPECT_FALSE(session->stats().streaming);
  const auto after = session->pairing();
  EXPECT_TRUE(after.paired);
  EXPECT_EQ(after.ownerName, "study-pc");
  EXPECT_GT(after.lastSeen, 0);
  EXPECT_TRUE(after.code.empty());

  ASSERT_NE(host.startStream(), 0);
  EXPECT_TRUE(waitFor([&] {
    std::lock_guard lock(events.mutex);
    return events.started == "study-pc" && events.paired == "study-pc";
  }));
  EXPECT_EQ(session->stats().hostName, "study-pc");
  // Nothing has been received: nothing is claimed.
  const auto s = session->stats();
  EXPECT_FALSE(s.latencyMs);
  EXPECT_FALSE(s.fps);
  EXPECT_FALSE(s.lossPct);
  play(host, 0, 5);
  EXPECT_TRUE(waitFor([&] { return presenter.presented().size() == 5; }));
}

TEST_F(Fixture, WrongCodeAndLock) {
  open();
  for (int i = 1; i <= 4; ++i) {
    FakeHost guess(computer);
    EXPECT_EQ(guess.connect(session->port(), wrongCode()), HandshakeError::WrongCode);
    EXPECT_EQ(session->pairing().attempts, i);
  }
  FakeHost fifth(computer);
  EXPECT_EQ(fifth.connect(session->port(), wrongCode()), HandshakeError::WrongCode);
  const auto locked = session->pairing();
  EXPECT_GT(locked.lockSeconds, 50);
  EXPECT_TRUE(locked.code.empty());
  FakeHost sixth(computer);
  EXPECT_EQ(sixth.connect(session->port(), "123456"), HandshakeError::Locked);
  session->newCode();  // does not lift the lock
  EXPECT_GT(session->pairing().lockSeconds, 0);
  EXPECT_FALSE(session->pairing().paired);
  EXPECT_TRUE(events.ends().empty());
}

TEST_F(Fixture, NewCodeReplacesTheCode) {
  open();
  const std::string first = session->pairing().code;
  FakeHost guess(computer);
  EXPECT_EQ(guess.connect(session->port(), wrongCode()), HandshakeError::WrongCode);
  session->newCode();
  EXPECT_EQ(session->pairing().attempts, 0);
  EXPECT_NE(session->pairing().code, first);  // one chance in a million
}

TEST_F(Fixture, NotPaired) {
  open();
  EXPECT_EQ(host.connect(session->port()), HandshakeError::NotPaired);
  EXPECT_TRUE(waitFor([&] { return host.closed(); }));
  EXPECT_EQ(session->stats().state, SessionState::Waiting);
  EXPECT_TRUE(events.ends().empty());
}

TEST_F(Fixture, StrangerIsRefusedAndTheStreamGoesOn) {
  stream();
  Computer other{"other-id", "other-pc"};
  FakeHost stranger(other);
  EXPECT_EQ(stranger.connect(session->port()), HandshakeError::NotOwner);
  FakeHost guessing(other);
  EXPECT_EQ(guessing.connect(session->port(), "123456"), HandshakeError::NotOwner);
  play(host, 0, 5);
  EXPECT_TRUE(waitFor([&] { return presenter.presented().size() == 5; }));
  EXPECT_TRUE(events.ends().empty());
}

TEST_F(Fixture, ReconnectsWithoutACodeAfterARestart) {
  open();
  ASSERT_EQ(pair(host), HandshakeError::None);
  const std::string id = session->deviceId();
  host.drop();
  session.reset();
  EXPECT_TRUE(std::filesystem::exists(dir.path / "trust.json"));
  EXPECT_TRUE(std::filesystem::exists(dir.path / "identity.json"));

  open();
  EXPECT_EQ(session->deviceId(), id);
  const auto status = session->pairing();
  EXPECT_TRUE(status.paired);
  EXPECT_EQ(status.ownerName, "study-pc");
  EXPECT_GT(status.lastSeen, 0);
  FakeHost again(computer);
  ASSERT_EQ(again.connect(session->port()), HandshakeError::None);
  EXPECT_EQ(again.result().pairState, 2u);
  EXPECT_NE(again.startStream(), 0);
}

TEST_F(Fixture, NewConnectionOfTheOwnerReplacesTheOld) {
  stream();
  play(host, 0, 5);
  FakeHost again(computer);
  ASSERT_EQ(again.connect(session->port()), HandshakeError::None);
  EXPECT_EQ(again.result().pairState, 3u);
  EXPECT_TRUE(host.await<proto::Bye>());
  EXPECT_TRUE(waitFor([&] { return host.closed(); }));
  EXPECT_TRUE(endsWith({EndReason::Replaced}));
  ASSERT_NE(again.startStream(78), 0);
  const std::size_t before = presenter.presented().size();
  play(again, 0, 5);
  EXPECT_TRUE(waitFor([&] { return presenter.presented().size() == before + 5; }));
  EXPECT_EQ(session->stats().state, SessionState::Connected);
}

TEST_F(Fixture, EncryptedStreamDropsPlainPackets) {
  stream(true);
  play(host, 0, 5);
  EXPECT_TRUE(waitFor([&] { return presenter.presented().size() == 5; }));
  host.encrypt(false);
  play(host, 5, 5);
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(presenter.presented().size(), 5u);
}

TEST_F(Fixture, PlainStreamDropsSealedPackets) {
  stream();
  play(host, 0, 3);
  EXPECT_TRUE(waitFor([&] { return presenter.presented().size() == 3; }));
  host.encrypt(true);
  play(host, 3, 5);
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(presenter.presented().size(), 3u);
}

TEST_F(Fixture, ReusedSessionIdIsRefused) {
  stream(true);
  EXPECT_EQ(host.startStream(77, true), 0);
  const auto reply = host.find<proto::StreamStarted>();
  ASSERT_TRUE(reply);
  EXPECT_FALSE(reply->error.empty());
  EXPECT_TRUE(endsWith({EndReason::ProtocolError}));
}

TEST_F(Fixture, StartStreamBeforeAuthIsRefused) {
  open();
  ASSERT_TRUE(host.dial(session->port()));
  host.send(proto::StartStream{1, 320, 180, 30, 8000, false});
  EXPECT_TRUE(waitFor([&] { return host.closed(); }));
  EXPECT_FALSE(host.find<proto::StreamStarted>());

  // The same after a Hello that was answered.
  FakeHost second(computer);
  ASSERT_TRUE(second.dial(session->port()));
  proto::Hello hello{proto::kProtocolVersion, "host-id", "study-pc", "test"};
  hello.identityKey.assign(computer.identity.publicKey().begin(), computer.identity.publicKey().end());
  hello.ephemeralKey.assign(32, 9);
  second.send(hello);
  EXPECT_TRUE(second.await<proto::Hello>());
  second.send(proto::StartStream{1, 320, 180, 30, 8000, false});
  EXPECT_TRUE(waitFor([&] { return second.closed(); }));
  EXPECT_FALSE(second.find<proto::StreamStarted>());
  EXPECT_EQ(session->stats().state, SessionState::Waiting);
  EXPECT_TRUE(events.ends().empty());
}

TEST_F(Fixture, VersionMismatch) {
  open();
  ASSERT_TRUE(host.dial(session->port()));
  host.send(proto::Hello{99, "host-id", "study-pc", "test"});
  EXPECT_TRUE(host.await<proto::Bye>());
  EXPECT_TRUE(waitFor([&] { return host.closed(); }));
  EXPECT_TRUE(endsWith({EndReason::VersionMismatch}));
  EXPECT_EQ(session->stats().state, SessionState::Waiting);
}

TEST_F(Fixture, HandshakeTimesOut) {
  auto c = config();
  c.handshakeTimeoutMs = 800;
  open(c);
  const auto begin = std::chrono::steady_clock::now();
  ASSERT_TRUE(host.dial(session->port()));
  EXPECT_TRUE(waitFor([&] { return host.closed(); }, 2500ms));
  EXPECT_GE(std::chrono::steady_clock::now() - begin, 700ms);
  EXPECT_TRUE(events.ends().empty());
}

TEST_F(Fixture, IdleConnectionsDoNotBlockTheOwner) {
  open();
  ASSERT_EQ(pair(host), HandshakeError::None);
  std::vector<std::unique_ptr<FakeHost>> idle;
  for (std::size_t i = 0; i < display::kMaxPendingConnections; ++i) {
    idle.push_back(std::make_unique<FakeHost>(computer));
    ASSERT_TRUE(idle.back()->dial(session->port()));
  }
  std::this_thread::sleep_for(200ms);
  EXPECT_FALSE(idle.front()->closed());
  ASSERT_NE(host.startStream(), 0);  // the running connection is not one of the pending
  FakeHost again(computer);
  ASSERT_EQ(again.connect(session->port()), HandshakeError::None);  // the fifth: the oldest goes
  EXPECT_TRUE(waitFor([&] { return idle.front()->closed(); }));
  EXPECT_FALSE(idle.back()->closed());
  EXPECT_NE(again.startStream(5), 0);
}

TEST_F(Fixture, UnpairWhileStreaming) {
  stream();
  play(host, 0, 5);
  const std::string code = session->pairing().code;
  EXPECT_TRUE(code.empty());
  EXPECT_TRUE(session->unpair());
  EXPECT_TRUE(host.await<proto::Bye>());
  EXPECT_TRUE(endsWith({EndReason::Unpaired}));
  EXPECT_EQ(session->stats().state, SessionState::Waiting);
  const auto status = session->pairing();
  EXPECT_FALSE(status.paired);
  EXPECT_EQ(status.code.size(), 6u);

  FakeHost again(computer);
  EXPECT_EQ(again.connect(session->port()), HandshakeError::NotPaired);
  Computer other{"other-id", "other-pc"};
  FakeHost next(other);
  EXPECT_EQ(pair(next), HandshakeError::None);  // another computer may take it now
  EXPECT_EQ(session->pairing().ownerName, "other-pc");
}

TEST_F(Fixture, UnpairSurvivesARestart) {
  open();
  ASSERT_EQ(pair(host), HandshakeError::None);
  EXPECT_TRUE(session->unpair());
  session.reset();
  open();
  EXPECT_FALSE(session->pairing().paired);
}

TEST_F(Fixture, DecodesAndSplitsLatency) {
  stream();
  for (std::size_t i = 0; i < 45; ++i) {
    host.hostStats(7000);
    host.frame(clip[i], false, 33ms);
  }
  EXPECT_TRUE(waitFor([&] { return presenter.presented().size() >= 40; }));
  const auto s = session->stats();
  EXPECT_EQ(s.decoder, codec::DecoderKind::Software);
  EXPECT_EQ(s.width, 320);
  EXPECT_EQ(s.height, 180);
  ASSERT_TRUE(s.pcMs && s.netMs && s.displayMs && s.latencyMs && s.latencyP95Ms);
  EXPECT_DOUBLE_EQ(*s.pcMs, 7.0);
  EXPECT_LT(*s.netMs, 20.0);  // the clock offset is taken out
  EXPECT_GT(*s.displayMs, 0.0);
  EXPECT_LT(*s.displayMs, 100.0);
  EXPECT_NEAR(*s.latencyMs, *s.pcMs + *s.netMs + *s.displayMs, 5.0);
  EXPECT_GE(*s.latencyP95Ms, *s.latencyMs);
  ASSERT_TRUE(s.jitterMs && s.kbps && s.fps && s.lossPct);
  EXPECT_GT(*s.kbps, 20.0);
  EXPECT_GT(*s.fps, 10.0);
  EXPECT_DOUBLE_EQ(*s.lossPct, 0.0);
  EXPECT_EQ(s.framesDropped, 0u);
  EXPECT_TRUE(host.await<proto::StatsReport>());
}

TEST_F(Fixture, LossAsksForAKeyframeAndHidesBrokenPictures) {
  stream();
  std::size_t i = 0;
  for (; i < 10; ++i) host.frame(clip[i]);
  EXPECT_EQ(host.keyframeRequests(), 0);
  const std::uint32_t lost = host.frame(clip[i++], true);
  for (; i < 25; ++i) host.frame(clip[i]);
  EXPECT_TRUE(waitFor([&] { return host.keyframeRequests() >= 1; }));
  const auto broken = session->stats();
  ASSERT_TRUE(broken.lossPct);
  EXPECT_GT(*broken.lossPct, 0.0);
  EXPECT_EQ(broken.framesDropped, 15u);
  EXPECT_LE(host.keyframeRequests(), 4);  // at most one every 200 ms

  const std::uint32_t keyframe = host.nextFrame();
  for (std::size_t k = 0; k < 10; ++k) host.frame(clip[k]);
  EXPECT_TRUE(waitFor([&] { return presenter.presented().back() == keyframe + 9; }));
  for (const std::uint32_t id : presenter.presented()) EXPECT_TRUE(id < lost || id >= keyframe) << "frame " << id;
  const int requests = host.keyframeRequests();
  std::this_thread::sleep_for(300ms);
  EXPECT_EQ(host.keyframeRequests(), requests);  // recovered
}

TEST_F(Fixture, QueueOverflowWaitsForAKeyframe) {
  stream();
  for (std::size_t i = 0; i < 3; ++i) host.frame(clip[i]);
  ASSERT_TRUE(waitFor([&] { return presenter.presented().size() == 3; }));
  presenter.hold();
  const std::uint32_t stuck = host.frame(clip[3]);
  ASSERT_TRUE(waitFor([&] { return presenter.stuck(); }));
  // More than the queue holds (30), and some more after it has overflowed.
  for (std::size_t i = 4; i < 40; ++i) host.frame(clip[i], false, 5ms);
  EXPECT_TRUE(waitFor([&] { return host.keyframeRequests() >= 1; }));
  presenter.release();
  std::this_thread::sleep_for(200ms);
  host.frame(clip[40]);  // still no keyframe
  EXPECT_EQ(presenter.presented().back(), stuck);
  EXPECT_EQ(session->stats().framesDropped, 37u);

  const std::uint32_t keyframe = host.nextFrame();
  for (std::size_t i = 0; i < 10; ++i) host.frame(clip[i]);
  EXPECT_TRUE(waitFor([&] { return presenter.presented().back() == keyframe + 9; }));
  for (const std::uint32_t id : presenter.presented()) EXPECT_TRUE(id <= stuck || id >= keyframe) << "frame " << id;
  EXPECT_EQ(session->stats().framesDropped, 37u);
  const int requests = host.keyframeRequests();
  std::this_thread::sleep_for(300ms);
  EXPECT_EQ(host.keyframeRequests(), requests);
}

TEST_F(Fixture, FramesSupersededByAKeyframeCountAsLost) {
  stream();
  for (std::size_t i = 0; i < 3; ++i) host.frame(clip[i]);
  ASSERT_TRUE(waitFor([&] { return presenter.presented().size() == 3; }));
  presenter.hold();
  host.frame(clip[3]);
  ASSERT_TRUE(waitFor([&] { return presenter.stuck(); }));
  for (std::size_t i = 4; i < 9; ++i) host.frame(clip[i], false, 5ms);
  const std::uint32_t keyframe = host.frame(clip[0]);  // clears the five waiting ones
  presenter.release();
  EXPECT_TRUE(waitFor([&] { return presenter.presented().back() == keyframe; }));
  EXPECT_EQ(session->stats().framesDropped, 5u);
}

TEST_F(Fixture, IgnoresDatagramsFromOthers) {
  open();
  ASSERT_EQ(pair(host), HandshakeError::None);
  const std::uint16_t udpPort = host.startStream();
  ASSERT_NE(udpPort, 0);
  host.frame(clip[0]);

  // Right session id and a far newer frame id, but from another address.
  const SOCKET stranger = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  ASSERT_NE(stranger, INVALID_SOCKET);
  sockaddr_in from{};
  from.sin_family = AF_INET;
  from.sin_addr.s_addr = htonl(0x7F000002);
  ASSERT_EQ(bind(stranger, reinterpret_cast<const sockaddr*>(&from), sizeof from), 0);
  sockaddr_in to = from;
  to.sin_addr.s_addr = htonl(0x7F000001);
  to.sin_port = htons(udpPort);
  const proto::FragmentParams p{77, 500, true, false, proto::PacketType::Video, 0};
  proto::fragment(clip[0].data, p, [&](std::span<const std::uint8_t> packet) {
    sendto(stranger, reinterpret_cast<const char*>(packet.data()), static_cast<int>(packet.size()), 0,
           reinterpret_cast<const sockaddr*>(&to), sizeof to);
  });
  closesocket(stranger);
  std::this_thread::sleep_for(50ms);

  for (std::size_t i = 1; i < 6; ++i) host.frame(clip[i]);
  EXPECT_TRUE(waitFor([&] { return presenter.presented().size() == 6; }));
  EXPECT_EQ(presenter.presented().back(), 6u);
  EXPECT_EQ(session->stats().framesDropped, 0u);
}

TEST_F(Fixture, ResolutionChange) {
  stream();
  for (std::size_t i = 0; i < 5; ++i) host.frame(clip[i]);
  host.send(proto::ConfigUpdate{77, 640, 360, 30, 6000});
  const auto big = loadClip("clip_640x360.h264");
  ASSERT_FALSE(big.empty());
  for (std::size_t i = 0; i < 10; ++i) host.frame(big[i]);
  EXPECT_TRUE(waitFor([&] { return session->stats().width == 640; }));
  EXPECT_EQ(session->stats().height, 360);
  EXPECT_EQ(session->stats().kbpsConfigured, 6000);
  EXPECT_TRUE(waitFor([&] { return presenter.presented().back() == 15u; }));
}

TEST_F(Fixture, DecoderChangeOnARunningStream) {
  stream();
  for (std::size_t i = 0; i < 5; ++i) host.frame(clip[i]);
  display::DecodeConfig decode;
  decode.decoder = codec::DecoderKind::Software;
  session->setDecodeConfig(decode);
  EXPECT_TRUE(waitFor([&] { return host.keyframeRequests() >= 1; }));
  const std::uint32_t keyframe = host.nextFrame();
  for (std::size_t i = 0; i < 5; ++i) host.frame(clip[i]);
  EXPECT_TRUE(waitFor([&] { return presenter.presented().back() == keyframe + 4; }));
}

TEST_F(Fixture, HostVanishesAndComesBack) {
  stream();
  for (std::size_t i = 0; i < 5; ++i) host.frame(clip[i]);
  host.drop();
  EXPECT_TRUE(waitFor([&] { return events.ends() == std::vector{EndReason::ConnectionLost}; }));
  EXPECT_EQ(session->stats().state, SessionState::Waiting);
  EXPECT_FALSE(session->stats().streaming);
  EXPECT_EQ(presenter.cleared, 1);

  FakeHost again(computer);
  ASSERT_EQ(again.connect(session->port()), HandshakeError::None);
  EXPECT_NE(again.startStream(), 0);
  again.send(proto::Bye{"done"});
  EXPECT_TRUE(waitFor([&] { return events.ends().size() == 2 && events.ends().back() == EndReason::HostLeft; }));
}

TEST_F(Fixture, SilenceEndsTheSession) {
  auto c = config();
  c.idleTimeoutMs = 700;
  open(c);
  host.answerPings = false;
  ASSERT_EQ(pair(host), HandshakeError::None);
  EXPECT_TRUE(waitFor([&] { return events.ends() == std::vector{EndReason::Timeout}; }));
  EXPECT_EQ(session->stats().state, SessionState::Waiting);
}

TEST_F(Fixture, SlowHostIsKeptAlive) {
  auto c = config();
  c.idleTimeoutMs = 1500;
  open(c);
  ASSERT_EQ(pair(host), HandshakeError::None);
  // Opening capture and encoder: nothing but the answers to Ping, for longer than the idle timeout.
  std::this_thread::sleep_for(3500ms);
  EXPECT_TRUE(events.ends().empty());
  EXPECT_GE(host.pings(), 3);
  EXPECT_LE(host.pings(), 5);  // one a second
  const int before = host.pings();
  ASSERT_NE(host.startStream(), 0);
  EXPECT_TRUE(waitFor([&] { return host.pings() >= before + 5; }, 900ms));  // the fast round
  for (std::size_t i = 0; i < 5; ++i) host.frame(clip[i]);
  EXPECT_TRUE(waitFor([&] { return presenter.presented().size() == 5; }));
  EXPECT_TRUE(session->stats().netMs);
}

TEST_F(Fixture, HostThatNeverStartsIsDisconnected) {
  auto c = config();
  c.startTimeoutMs = 1500;
  open(c);
  const auto begin = std::chrono::steady_clock::now();
  ASSERT_EQ(pair(host), HandshakeError::None);
  EXPECT_TRUE(host.await<proto::Bye>());
  EXPECT_GE(std::chrono::steady_clock::now() - begin, 1400ms);
  EXPECT_TRUE(waitFor([&] { return host.closed(); }));
  EXPECT_TRUE(waitFor([&] { return events.ends() == std::vector{EndReason::StartTimeout}; }));
  EXPECT_EQ(session->stats().state, SessionState::Waiting);
  FakeHost next(computer);
  ASSERT_EQ(next.connect(session->port()), HandshakeError::None);
  EXPECT_NE(next.startStream(), 0);
}

TEST_F(Fixture, StopWhileStreaming) {
  stream();
  for (std::size_t i = 0; i < 5; ++i) host.frame(clip[i], false, 1ms);
  const auto before = std::chrono::steady_clock::now();
  session->stop();
  EXPECT_LT(std::chrono::steady_clock::now() - before, 1000ms);
  EXPECT_TRUE(host.await<proto::Bye>());
  EXPECT_EQ(events.ends(), std::vector{EndReason::Stopped});
  EXPECT_EQ(session->stats().state, SessionState::NotListening);
  session->stop();  // idempotent
}

TEST_F(Fixture, TakenPortFallsBack) {
  net::ControlListener other;
  ASSERT_TRUE(other.listen(0));
  auto c = config();
  c.port = other.localPort();
  open(c);
  EXPECT_NE(session->port(), other.localPort());
}

// ------------------------------------------------------------------------------ disk and registry
TEST(Settings, AutoConnectIsOnByDefaultAndStored) {
  TempDir dir;
  {
    display::LiveDisplayViewModel vm(dir.path);
    EXPECT_TRUE(vm.settings().autoConnect);
    EXPECT_TRUE(vm.settings().fullscreen);
    auto s = vm.settings();
    s.autoConnect = false;
    s.deviceName = L"客厅电视";
    vm.setSettings(s);  // 开机自动启动 is not changed, so the registry is left alone
  }
  display::LiveDisplayViewModel vm(dir.path);
  EXPECT_FALSE(vm.settings().autoConnect);
  EXPECT_EQ(vm.settings().deviceName, L"客厅电视");
}

TEST(Settings, VsyncIsOnByDefaultAndStored) {
  TempDir dir;
  {
    display::LiveDisplayViewModel vm(dir.path);
    EXPECT_TRUE(vm.settings().vsync);
    auto s = vm.settings();
    s.vsync = false;
    vm.setSettings(s);
  }
  display::LiveDisplayViewModel vm(dir.path);
  EXPECT_FALSE(vm.settings().vsync);
}

TEST(Settings, VsyncIsOnForAFileWithoutIt) {
  TempDir dir;
  std::ofstream(dir.path / L"display.json") << R"({"deviceName":"old-tv","fullscreen":false,"autoConnect":false})";
  display::LiveDisplayViewModel vm(dir.path);
  EXPECT_TRUE(vm.settings().vsync);
  EXPECT_EQ(vm.settings().deviceName, L"old-tv");
  EXPECT_FALSE(vm.settings().fullscreen);
  EXPECT_FALSE(vm.settings().autoConnect);
}

TEST(Settings, AutostartValue) {
  const std::wstring key = L"Software\\ExtendedDisplayTest\\Run-" + std::to_wstring(GetCurrentProcessId());
  EXPECT_FALSE(display::autostartEnabled(key));
  EXPECT_TRUE(display::setAutostart(false, L"", key));  // nothing to remove
  ASSERT_TRUE(display::setAutostart(true, L"C:\\Program Files\\ed\\wifidisplay-display.exe", key));
  EXPECT_TRUE(display::autostartEnabled(key));
  wchar_t value[260] = {};
  DWORD size = sizeof value;
  ASSERT_EQ(RegGetValueW(HKEY_CURRENT_USER, key.c_str(), display::kAutostartValue, RRF_RT_REG_SZ, nullptr, value, &size),
            ERROR_SUCCESS);
  EXPECT_STREQ(value, L"\"C:\\Program Files\\ed\\wifidisplay-display.exe\" --autostart");
  EXPECT_TRUE(display::setAutostart(false, L"", key));
  EXPECT_FALSE(display::autostartEnabled(key));
  RegDeleteKeyW(HKEY_CURRENT_USER, key.c_str());
  RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\ExtendedDisplayTest");  // only when empty
}

// Manual aid, not part of the test run: pairs with a running wifidisplay-display and streams the 640x360 clip, e.g.
//   set ED_FAKE_HOST_TARGET=127.0.0.1:47800 & set ED_FAKE_HOST_CODE=123456 & set ED_FAKE_HOST_SECONDS=10
//   ed_display_tests --gtest_also_run_disabled_tests --gtest_filter=*StreamToDisplay
TEST(Manual, DISABLED_StreamToDisplay) {
  const auto env = [](const char* name) {
    char* text = nullptr;
    std::size_t length = 0;
    _dupenv_s(&text, &length, name);
    std::string out = text ? text : "";
    std::free(text);
    return out;
  };
  const std::string where = env("ED_FAKE_HOST_TARGET");
  const auto target = net::Endpoint::parse(where.empty() ? "127.0.0.1:47800" : where, net::kDefaultControlPort);
  const int seconds = env("ED_FAKE_HOST_SECONDS").empty() ? 10 : std::atoi(env("ED_FAKE_HOST_SECONDS").c_str());
  ASSERT_TRUE(target);

  const auto clip = loadClip("clip_640x360.h264");
  Computer computer;
  FakeHost host(computer);
  ASSERT_EQ(host.connect(target->port, env("ED_FAKE_HOST_CODE"), *target), HandshakeError::None);
  ASSERT_NE(host.startStream(), 0);
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  std::size_t next = 0;
  int requests = 0;
  while (std::chrono::steady_clock::now() < end && !host.closed()) {
    if (host.keyframeRequests() != requests) {
      requests = host.keyframeRequests();
      next = 0;
    }
    host.hostStats(7000);
    host.frame(clip[next], false, 25ms);
    next = (next + 1) % clip.size();
  }
  host.send(proto::Bye{"done"});
  std::this_thread::sleep_for(100ms);
}

}  // namespace
