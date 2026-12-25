// SPDX-License-Identifier: GPL-3.0-only
// One streaming session of the Host: TCP control channel, capture, encode, UDP media
// (docs/02-architecture.md section 3.2, docs/03-protocol.md sections 3.2 and 4).
//
// Threading. start(), update(), requestStop(), stop() and the destructor belong to one owner thread.
// The session runs three threads of its own:
//   control  connect, handshake, timers, HostStats, both callbacks; owns the channel and the media thread
//   receive  (of ControlChannel) answers Ping, flags keyframe requests, queues everything else
//   media    owns the frame source, the encoder and the UDP socket: capture -> encode -> send
// The callbacks run on the control thread, one at a time. They must not call into the session (post to
// another thread instead). None of them runs after stop() returned.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "ed/codec/codec_options.h"
#include "ed/crypto/handshake.h"
#include "ed/host/encoder.h"
#include "ed/host/frame_source.h"
#include "ed/host/platform_types.h"
#include "ed/net/endpoint.h"
#include "ed/proto/control_messages.h"

namespace ed::host {

struct StreamSettings {
    codec::EncoderKind encoder = codec::EncoderKind::Auto;
    std::optional<LUID> gpu;  // empty = automatic
    int width = 1920;
    int height = 1080;
    int fps = codec::kDefaultFps;
    int kbps = codec::kDefaultKbps;
    std::wstring output;  // OutputInfo::deviceName to capture; empty = the primary output
    // Media packets sealed with AES-128-GCM (docs/03-protocol.md section 4.1). Changing it starts a new
    // stream (StartStream with a new session id) on the same connection.
    bool encrypt = false;
    bool lowLatency = false;  // section 3.5; changing only this sends no ConfigUpdate
};

struct DeviceIdentity {
    std::string id;    // persistent UUID of this computer
    std::string name;  // UTF-8
    std::optional<crypto::Identity> key;  // permanent Ed25519 identity; required
};

// How one connection proves itself and whom it expects.
struct SessionAuth {
    std::optional<std::string> code;  // the 6 digits the display shows: pair with it
    // Not empty: the device that has to answer at the address (another one: OtherDevice).
    std::string expectedPeerId;
    // An automatic connection: give up (ManualOnly) when the display only takes manual ones.
    bool requireAutoConnect = false;
};

enum class SessionState { Idle, Connecting, Streaming, Failed };

enum class SessionError {
    None,
    ConnectFailed,    // no TCP connection, or it ended before the handshake
    VersionMismatch,  // different protocol versions
    Busy,             // the display is used by another computer
    Refused,          // StreamStarted with another error
    ConnectionLost,   // the established connection broke or was silent for 5 s
    PeerClosed,       // the display said Bye
    CaptureFailed,
    EncoderFailed,
    NetworkFailed,  // no UDP socket to the display
    // Handshake outcomes (docs/03-protocol.md section 2).
    NotPaired,        // the display has no owner, or is not known to this computer
    NotOwner,         // the display belongs to another computer
    WrongCode,
    Locked,           // too many attempts
    KeyChanged,       // another key than the stored one: pair again
    HandshakeFailed,  // protocol violation, bad signature, no randomness
    StorageFailed,    // the pairing could not be stored
    OtherDevice,      // SessionAuth::expectedPeerId did not answer
    ManualOnly,       // SessionAuth::requireAutoConnect and the display does not allow it
};

const char* toString(SessionState state);
const char* toString(SessionError error);

struct SessionStatus {
    SessionState state = SessionState::Idle;
    SessionError error = SessionError::None;  // set with Failed
    std::string detail;                       // technical, English, for the log
    std::string peerId;                       // from the display's Hello, empty before it
    std::string peerName;
    bool authenticated = false;  // the handshake succeeded
    bool newlyPaired = false;    // ... and it paired
    bool peerAutoConnect = false;  // from the display's Hello
    std::string byeReason;         // the display's Bye, if that ended the session
    std::wstring output;           // captured output; empty = the primary one. Set with Streaming
    bool outputFallback = false;   // the wanted output could not be opened: the primary one is shown
};

// One line of the host log, every 500 ms while the handshake is done, plus once at the end.
struct SessionStats {
    std::uint64_t timeUs = 0;  // ed::net::nowUs()
    SessionState state = SessionState::Idle;
    std::string encoder;  // id of the running encoder; empty while none is open
    double sentFps = 0;
    // captureUs to the last packet sent, over the last 5 s; empty before the first frame.
    std::optional<std::uint32_t> captureToSendMedianUs, captureToSendP95Us;
    std::optional<std::uint32_t> encodeUs;  // median over 5 s, colour conversion included
    double kbps = 0;                        // UDP payload and headers, last second
    std::uint32_t packets = 0;              // since the previous line
    std::uint32_t frames = 0;               // since the previous line
    std::uint32_t keyframes = 0;            // since the previous line
    // Largest keyframe since the previous line and how long sending it took.
    std::uint32_t keyframeBytes = 0, keyframeSendUs = 0;
    bool crossAdapter = false;
    bool lowLatencyActive = false;  // the low latency task was submitted before the last frame
    std::optional<proto::StatsReport> report;  // the display's latest
    std::optional<double> processCpuPercent;   // of the whole machine, since the previous line
};

struct SessionOptions {
    // Test seams; empty = DXGI Desktop Duplication and the Media Foundation encoder. Both are called on the
    // media thread; openSource returns a started source or nullptr with a description.
    std::function<std::unique_ptr<IFrameSource>(const StreamSettings&, std::string* err)> openSource;
    std::function<std::unique_ptr<IEncoder>()> createEncoder;

    // Pairing (docs/03-protocol.md section 2). Called on the receive thread. Without knownDisplayKey no
    // display is trusted, without storeDisplay none can be paired.
    std::function<std::optional<crypto::Key32>(const std::string& displayId)> knownDisplayKey;
    std::function<bool(const crypto::PeerInfo&)> storeDisplay;
    // Called once on the media thread, after the handshake and before the source is opened: returns the
    // output to capture ("" = primary), which then replaces StreamSettings::output. May block.
    std::function<std::wstring()> prepareOutput;
    // Called on the media thread while the captured output has been gone for more than a second, and every
    // 2 s after that.
    std::function<void()> onCaptureLost;

    std::function<void(const SessionStatus&)> onStatus;
    std::function<void(const SessionStats&)> onStats;

    std::string appVersion;
    int connectTimeoutMs = 5000;
    int idleTimeoutMs = 5000;  // silence of the display that ends the session
};

// What ed::host::ScreenManager needs of a session; HostSession in the application, a fake in tests.
class ISession {
 public:
    virtual ~ISession() = default;
    virtual void start(const net::Endpoint& display, const DeviceIdentity& self, const StreamSettings& settings,
                       const SessionAuth& auth) = 0;
    virtual void update(const StreamSettings& settings) = 0;
    // Captures another output from now on ("" = primary), also the same one anew, continuing with an IDR.
    // The last picture is repeated until it has opened; onStatus then reports Streaming again with it.
    virtual void retarget(const std::wstring& output) = 0;
    virtual void requestStop() = 0;
    virtual void stop() = 0;
};

class HostSession final : public ISession {
 public:
    explicit HostSession(SessionOptions options);
    ~HostSession() override;  // stop()
    HostSession(const HostSession&) = delete;
    HostSession& operator=(const HostSession&) = delete;

    // Ends a running session and starts a new one. The outcome arrives through onStatus.
    void start(const net::Endpoint& display, const DeviceIdentity& self, const StreamSettings& settings,
               const SessionAuth& auth = {}) override;
    // New settings for the running session: the bit rate changes on the fly, anything else reopens the
    // encoder (and the source for another output) and continues with an IDR. No effect when idle.
    void update(const StreamSettings& settings) override;
    void retarget(const std::wstring& output) override;
    // Says Bye and ends the session without waiting; onStatus reports Idle when it has ended.
    void requestStop() override;
    // requestStop() and waits for the threads.
    void stop() override;

 private:
    struct Impl;
    SessionOptions options_;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ed::host
