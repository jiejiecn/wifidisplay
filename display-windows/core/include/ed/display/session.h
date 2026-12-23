// SPDX-License-Identifier: GPL-3.0-only
// The receiving side of one Display: discovery, pairing and authentication, TCP control channel +
// UDP media -> reassemble -> decode -> present (docs/02-architecture.md §3.2 and §3.3,
// docs/03-protocol.md).
//
// Threads (all owned by DisplaySession):
//   accept   blocks in ControlListener::accept and hands connections to the control thread.
//   control  owns the connections, the session state machine and all timers (Ping, StatsReport,
//            keyframe requests); it starts and joins the two stream threads.
//   channel  one per connection (ControlChannel); runs that connection's handshake, then only
//            queues events for the control thread.
//   receive  per stream, raised priority: UDP socket, reassembler, jitter.
//   decode   per stream: the decoder and the presenter's present()/clear().
// The public methods are thread safe. Callbacks run on the control thread and must not call stop().
//
// The presenter may need the window thread to pump messages while presenting: a window thread must
// therefore not call stop() directly but from a helper thread while it keeps pumping.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "ed/crypto/handshake.h"
#include "ed/display/decoder.h"
#include "ed/display/presenter.h"

namespace ed::display {

struct SessionConfig {
  std::uint16_t port = 47800;  // falls back to an ephemeral port when taken; 0 = always ephemeral
  std::filesystem::path dataDir;  // identity.json (device id and key) and trust.json (the owner)
  std::string deviceName;  // UTF-8, sent in Hello
  std::string appVersion;
  DecodeConfig decode;  // decoder choice and GPU
  int idleTimeoutMs = 5000;  // no control message for this long = the Host is gone
  int startTimeoutMs = 30000;  // an authenticated Host must send StartStream within this
  int handshakeTimeoutMs = crypto::kHandshakeTimeoutMs;
  bool autoConnect = true;  // sent in Hello and announced
  bool announce = true;     // answer discovery (mDNS)
};

// Connections that have not finished the handshake; one more drops the oldest of them.
inline constexpr std::size_t kMaxPendingConnections = 4;

enum class SessionState { NotListening, Waiting, Connected };

enum class EndReason {
  HostLeft,         // Bye from the Host
  ConnectionLost,   // the connection closed or failed
  Timeout,          // nothing heard from the Host for idleTimeoutMs
  VersionMismatch,  // Hello with another protocol version
  ProtocolError,    // messages out of order or a request this Display cannot serve
  DecoderFailed,    // no decoder could be opened
  MediaFailed,      // the UDP port could not be opened
  StartTimeout,     // no StartStream within startTimeoutMs of the handshake
  Stopped,          // stop()
  Replaced,         // a new connection of the same computer took over
  Unpaired,         // unpair()
};

// What the pairing part of the screen shows.
struct PairingStatus {
  bool paired = false;
  std::string ownerName;      // UTF-8, paired only
  std::int64_t lastSeen = 0;  // Unix seconds, paired only; 0 = unknown
  // Unpaired only. `code` is empty while locked: no code can be used then.
  std::string code;
  int secondsLeft = 0;  // lifetime of the code
  int attempts = 0;     // taken from this code
  int lockSeconds = 0;  // > 0: too many attempts
};

// A value that is not known (yet) is empty; nothing is estimated or filled in.
struct LinkStats {
  SessionState state = SessionState::NotListening;
  bool streaming = false;
  std::string hostName;     // UTF-8
  std::string hostAddress;  // a.b.c.d
  int width = 0;            // of the last decoded picture, else as announced by the Host
  int height = 0;
  int fpsConfigured = 0;
  int kbpsConfigured = 0;

  // docs/03-protocol.md §3.2, medians over the last 2 s: pc = HostStats.capture_to_send_us,
  // net = frame complete (on the Host clock) - send timestamp, display = frame complete -> Present
  // returned. latency* are the median / p95 of the per-frame sum of the three.
  std::optional<double> pcMs, netMs, displayMs;
  std::optional<double> latencyMs, latencyP95Ms;

  std::optional<double> jitterMs;
  std::optional<double> kbps;     // received, last second
  std::optional<double> fps;      // presented, last second
  std::optional<double> lossPct;  // frames lost or unusable, last second
  codec::DecoderKind decoder = codec::DecoderKind::Auto;  // in use; Auto = none

  // Totals of the current stream.
  std::uint64_t framesDecoded = 0;
  std::uint64_t framesPresented = 0;
  std::uint64_t framesDropped = 0;
  std::uint64_t keyframeRequests = 0;
};

struct SessionCallbacks {
  // A computer has just paired (before onStarted).
  std::function<void(const std::string& hostName)> onPaired;
  // The stream was accepted (StreamStarted sent).
  std::function<void(const std::string& hostName)> onStarted;
  // An authenticated connection ended; also VersionMismatch of a computer that could not connect
  // while none is connected.
  std::function<void(EndReason reason, const std::string& detail)> onEnded;
};

class DisplaySession {
 public:
  // The presenter must outlive the session and already be attached to its window.
  DisplaySession(IPresenter& presenter, SessionConfig config, SessionCallbacks callbacks = {});
  ~DisplaySession();
  DisplaySession(const DisplaySession&) = delete;
  DisplaySession& operator=(const DisplaySession&) = delete;

  // Starts listening. False when no port could be opened yet (it keeps trying), or when the device
  // identity cannot be read or created (nothing is started then).
  bool start();
  void stop();
  std::uint16_t port() const;  // 0 while not listening
  std::string deviceId() const;  // empty without an identity

  PairingStatus pairing() const;
  void newCode();
  // Removes the owner, ends its connection and shows a new code. False if it cannot be stored.
  bool unpair();
  void setAutoConnect(bool on);  // sent from the next Hello on, announced at once

  LinkStats stats() const;
  std::uint64_t framesPresentedTotal() const;  // over all streams of this session object
  void setDeviceName(std::string name);  // used from the next Hello on
  // Applies to a running stream too: the decoder is reconfigured and a keyframe requested.
  void setDecodeConfig(const DecodeConfig& config);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ed::display
