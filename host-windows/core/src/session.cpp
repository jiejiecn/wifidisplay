// SPDX-License-Identifier: GPL-3.0-only
// HostSession: see ed/host/session.h for the threads.
#include <windows.h>

#include <avrt.h>
#include <mmsystem.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <random>
#include <thread>
#include <variant>

#include "ed/host/clock.h"
#include "ed/host/session.h"
#include "ed/log/log.h"
#include "ed/net/aes_gcm.h"
#include "ed/net/clock.h"
#include "ed/net/control_channel.h"
#include "ed/net/random.h"
#include "ed/net/udp_socket.h"
#include "ed/proto/fragmenter.h"
#include "ed/stats/stats.h"
#include "win_util.h"

namespace ed::host {
namespace {

constexpr std::uint32_t kProtocol = proto::kProtocolVersion;
constexpr std::uint64_t kStatsUs = 500'000;
constexpr std::uint64_t kSlotToleranceUs = 2'000;  // docs/02-architecture.md section 3.2, 发送节拍
// Frames up to this many packets (about 45 KB) leave at once; larger ones are sent in bursts of
// kBurstPackets, spread at kPaceFactor times the bit rate (at least kMinPaceKbps) but over no more than
// half a frame interval, so that a keyframe cannot overrun the receiving side.
constexpr std::size_t kUnpacedPackets = 32;
constexpr std::size_t kBurstPackets = 16;
constexpr std::uint64_t kPaceFactor = 6;
constexpr std::uint64_t kMinPaceKbps = 48'000;
constexpr int kMaxEncodeFailures = 3;
// A freshly added output may take a moment before it can be duplicated.
constexpr std::uint64_t kOutputWaitUs = 2'000'000;
constexpr std::uint64_t kLostReportUs = 1'000'000;  // capture gone this long: onCaptureLost
constexpr std::uint64_t kLostRepeatUs = 2'000'000;
constexpr std::uint64_t kReopenUs = 200'000;

// Sleeps with sub-millisecond accuracy and can be woken.
class Sleeper {
 public:
    Sleeper()
        : timer_(CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*HIGH_RESOLUTION*/, TIMER_ALL_ACCESS)),
          wake_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~Sleeper() {
        if (timer_) CloseHandle(timer_);
        if (wake_) CloseHandle(wake_);
    }
    Sleeper(const Sleeper&) = delete;
    Sleeper& operator=(const Sleeper&) = delete;

    // Manual reset: once woken for good (stop), every later wait returns at once.
    void wakeForever() { SetEvent(wake_); }

    void until(std::uint64_t us) const {
        const std::uint64_t now = qpcNowUs();
        if (us <= now) return;
        LARGE_INTEGER due{};
        due.QuadPart = -static_cast<LONGLONG>((us - now) * 10);
        if (timer_ && SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) {
            const HANDLE handles[2] = {wake_, timer_};
            WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        } else {
            WaitForSingleObject(wake_, static_cast<DWORD>((us - now) / 1000));
        }
    }

 private:
    HANDLE timer_;
    HANDLE wake_;
};

// Raised priority, millisecond timers (AcquireNextFrame) and per-monitor DPI awareness for one thread.
class MediaThreadSetup {
 public:
    MediaThreadSetup() {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        DWORD index = 0;
        mmcss_ = AvSetMmThreadCharacteristicsW(L"Capture", &index);
        if (!mmcss_) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        timeBeginPeriod(1);
    }
    ~MediaThreadSetup() {
        timeEndPeriod(1);
        if (mmcss_) AvRevertMmThreadCharacteristics(mmcss_);
    }
    MediaThreadSetup(const MediaThreadSetup&) = delete;
    MediaThreadSetup& operator=(const MediaThreadSetup&) = delete;

 private:
    HANDLE mmcss_ = nullptr;
};

std::unique_ptr<IFrameSource> openDxgiSource(const StreamSettings& settings, std::string* err) {
    for (const OutputInfo& output : enumerateOutputs()) {
        if (settings.output.empty() ? !output.primary : output.deviceName != settings.output) continue;
        auto source = createDxgiFrameSource();
        if (!source->start(output, err)) return nullptr;
        return source;
    }
    fail(err, "the display to capture was not found");
    return nullptr;
}

// The computer does not go to sleep while this thread lives (the display may still turn off here).
class KeepAwake {
 public:
    KeepAwake() { SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED); }
    ~KeepAwake() { SetThreadExecutionState(ES_CONTINUOUS); }
    KeepAwake(const KeepAwake&) = delete;
    KeepAwake& operator=(const KeepAwake&) = delete;
};

// Process CPU time in percent of all processors.
class CpuMeter {
 public:
    std::optional<double> sample() {
        FILETIME creation, exit, kernel, user;
        if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user)) return std::nullopt;
        const auto value = [](const FILETIME& t) {
            return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
        };
        const std::uint64_t cpu = (value(kernel) + value(user)) / 10;  // us
        const std::uint64_t now = qpcNowUs();
        std::optional<double> result;
        const DWORD processors = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        if (lastUs_ != 0 && now > lastUs_ && processors != 0)
            result = 100.0 * static_cast<double>(cpu - lastCpu_) / static_cast<double>(now - lastUs_) / processors;
        lastUs_ = now;
        lastCpu_ = cpu;
        return result;
    }

 private:
    std::uint64_t lastUs_ = 0, lastCpu_ = 0;
};

bool sameGpu(const std::optional<LUID>& a, const std::optional<LUID>& b) {
    return a.has_value() == b.has_value() && (!a || sameLuid(*a, *b));
}

struct MessageEvent {
    proto::ControlMessage message;
};
struct ClosedEvent {
    std::string reason;
};
struct MediaReady {
    StreamSettings applied;
    std::wstring output;
    bool fallback = false;
};
struct Retargeted {
    std::wstring output;
};
struct RestartStream {  // another StartStream is needed (encryption was switched)
    StreamSettings applied;
};
struct HandshakeDone {
    crypto::HandshakeResult result;
    SessionError refused = SessionError::None;  // OtherDevice or ManualOnly: ended before the handshake
};
struct MediaFailed {
    SessionError error;
    std::string detail;
};
using Event = std::variant<MessageEvent, ClosedEvent, MediaReady, MediaFailed, RestartStream, HandshakeDone, Retargeted>;

SessionError errorOf(const crypto::HandshakeResult& result) {
    using crypto::HandshakeError;
    switch (result.error) {
        case HandshakeError::NotPaired: return SessionError::NotPaired;
        case HandshakeError::NotOwner: return SessionError::NotOwner;
        case HandshakeError::Busy: return SessionError::Busy;
        case HandshakeError::WrongCode: return SessionError::WrongCode;
        case HandshakeError::Locked: return SessionError::Locked;
        case HandshakeError::KeyChanged: return SessionError::KeyChanged;
        case HandshakeError::Version: return SessionError::VersionMismatch;
        case HandshakeError::Storage: return SessionError::StorageFailed;
        case HandshakeError::PeerClosed:
            if (result.detail.find("version") != std::string::npos) return SessionError::VersionMismatch;
            return result.detail.find("busy") != std::string::npos ? SessionError::Busy : SessionError::PeerClosed;
        default: return SessionError::HandshakeFailed;
    }
}

}  // namespace

const char* toString(SessionState state) {
    switch (state) {
        case SessionState::Idle: return "idle";
        case SessionState::Connecting: return "connecting";
        case SessionState::Streaming: return "streaming";
        case SessionState::Failed: return "failed";
    }
    return "?";
}

const char* toString(SessionError error) {
    switch (error) {
        case SessionError::None: return "none";
        case SessionError::ConnectFailed: return "connect_failed";
        case SessionError::VersionMismatch: return "version_mismatch";
        case SessionError::Busy: return "busy";
        case SessionError::Refused: return "refused";
        case SessionError::ConnectionLost: return "connection_lost";
        case SessionError::PeerClosed: return "peer_closed";
        case SessionError::CaptureFailed: return "capture_failed";
        case SessionError::EncoderFailed: return "encoder_failed";
        case SessionError::NetworkFailed: return "network_failed";
        case SessionError::NotPaired: return "not_paired";
        case SessionError::NotOwner: return "not_owner";
        case SessionError::WrongCode: return "wrong_code";
        case SessionError::Locked: return "locked";
        case SessionError::KeyChanged: return "key_changed";
        case SessionError::HandshakeFailed: return "handshake_failed";
        case SessionError::StorageFailed: return "storage_failed";
        case SessionError::OtherDevice: return "other_device";
        case SessionError::ManualOnly: return "manual_only";
    }
    return "?";
}

struct HostSession::Impl {
    Impl(const SessionOptions& o, const net::Endpoint& d, const DeviceIdentity& s, const StreamSettings& st,
         const SessionAuth& a)
        : options(o), display(d), self(s), auth(a), settings(st) {
        std::random_device random;
        sessionId = random();
        nextSessionId();
    }

    // ------------------------------------------------------------------ shared state
    const SessionOptions& options;
    const net::Endpoint display;
    const DeviceIdentity self;
    const SessionAuth auth;
    // Of the stream in progress; never the same twice on one connection.
    std::atomic<std::uint32_t> sessionId{0};

    void nextSessionId() {
        std::uint32_t next = sessionId + 1;
        if (next == 0) next = 1;
        sessionId = next;
    }

    std::mutex mutex;  // guards events, settings, settingsChanged, go, mediaTarget, authenticated, keys
    std::condition_variable eventsReady;
    std::condition_variable goReady;
    std::deque<Event> events;
    StreamSettings settings;  // the latest wanted
    bool settingsChanged = false;
    std::optional<std::wstring> wantedOutput;  // retarget(), not opened yet
    bool go = false;
    net::Endpoint mediaTarget;
    bool authenticated = false;
    crypto::SessionKeys keys;  // written once, before `authenticated`

    // Receive thread only (created before it starts).
    std::unique_ptr<crypto::HostHandshake> handshake;
    bool handshakeOver = false;
    std::atomic<bool> pingAllowed{false};

    std::atomic<bool> stopRequested{false};  // by the owner; also cancels connect
    std::atomic<bool> mediaStop{false};
    std::atomic<bool> idrWanted{false};
    Sleeper sleeper;  // of the media thread

    std::unique_ptr<net::ControlChannel> channel;  // set before the media thread sends through it
    std::atomic<net::ControlChannel*> sender{nullptr};

    std::mutex statsMutex;  // guards everything down to `crossAdapter`
    stats::FpsMeter fps;
    stats::BitrateMeter bitrate;
    stats::LatencyWindow captureToSend;
    stats::LatencyWindow encodeTime;
    std::uint64_t latencySumUs = 0;  // since the previous HostStats, for its average
    std::uint32_t latencyCount = 0;
    std::uint32_t periodPackets = 0, periodFrames = 0, periodKeyframes = 0;
    std::uint32_t periodKeyframeBytes = 0, periodKeyframeSendUs = 0;
    std::string encoderId;
    bool crossAdapter = false;

    std::thread control, media;

    void push(Event event) {
        {
            std::lock_guard lock(mutex);
            events.push_back(std::move(event));
        }
        eventsReady.notify_one();
    }

    void requestStop() {
        {
            std::lock_guard lock(mutex);
            stopRequested = true;
        }
        eventsReady.notify_one();
    }

    void update(const StreamSettings& next) {
        std::lock_guard lock(mutex);
        settings = next;
        settingsChanged = true;
    }

    void retarget(const std::wstring& output) {
        std::lock_guard lock(mutex);
        wantedOutput = output;
    }

    // ------------------------------------------------------------------ control thread
    SessionStatus status;
    std::optional<proto::StatsReport> report;
    CpuMeter cpu;

    void setStatus(SessionState state, SessionError error = SessionError::None, std::string detail = {}) {
        status.state = state;
        status.error = error;
        status.detail = std::move(detail);
        if (state == SessionState::Failed)
            log::warn("session: {} ({})", toString(error), status.detail);
        else
            log::info("session: {} {}", toString(state), status.detail);
        if (options.onStatus) options.onStatus(status);
    }

    void runControl() {
        try {
            controlLoop();
        } catch (const std::exception& e) {
            shutDown(nullptr);
            try {
                setStatus(SessionState::Failed, SessionError::ConnectionLost, e.what());
            } catch (...) {
            }
        }
    }

    // Stops the media thread, says Bye (if wanted) and closes the channel.
    void shutDown(const char* bye) {
        mediaStop = true;
        sleeper.wakeForever();
        { std::lock_guard lock(mutex); }
        goReady.notify_all();
        if (media.joinable()) media.join();
        sender = nullptr;
        if (channel) {
            if (bye) channel->send(proto::Bye{bye});
            channel->close();
            channel.reset();  // joins the receive thread
        }
    }

    // Reports the end of the session and releases everything. The status goes out before the media thread is
    // joined, so that a connect error is not delayed by an encoder that is still opening.
    void end(SessionState state, SessionError error, std::string detail, const char* bye) {
        const bool handshaken = status.authenticated;
        mediaStop = true;
        sleeper.wakeForever();
        setStatus(state, error, std::move(detail));
        if (handshaken) emitStats();
        if (!status.authenticated) bye = nullptr;  // nothing may follow an AuthRequest in the clear
        shutDown(bye);
    }

    void controlLoop() {
        setStatus(SessionState::Connecting);
        if (stopRequested) return end(SessionState::Idle, SessionError::None, "stopped", nullptr);
        if (!self.key)
            return end(SessionState::Failed, SessionError::HandshakeFailed, "no identity key", nullptr);
        // Waits for the handshake before it touches the screen or the encoder.
        media = std::thread([this] { runMedia(); });

        net::ChannelOptions channelOptions;
        channelOptions.idleTimeoutMs = options.idleTimeoutMs;
        channelOptions.cancelConnect = &stopRequested;
        std::string error;
        channel = net::ControlChannel::connect(display, options.connectTimeoutMs, &error, channelOptions);
        if (stopRequested) return end(SessionState::Idle, SessionError::None, "stopped", nullptr);
        if (!channel) return end(SessionState::Failed, SessionError::ConnectFailed, error, nullptr);
        sender = channel.get();

        handshake = std::make_unique<crypto::HostHandshake>(crypto::HostHandshakeConfig{
            {self.id, self.name, options.appVersion, *self.key},
            net::randomBytes,
            auth.code,
            options.knownDisplayKey,
            options.storeDisplay});
        const crypto::HandshakeStep hello = handshake->start();
        if (hello.done) {
            const auto& result = handshake->result();
            return end(SessionState::Failed, errorOf(result), result.detail, nullptr);
        }
        channel->start(
            [this](std::span<const std::uint8_t> body, const proto::ControlMessage& message) {
                onMessage(body, message);
            },
            [this](std::string reason) { push(ClosedEvent{std::move(reason)}); });
        for (const auto& body : hello.send) channel->sendBody(body);

        const std::uint64_t handshakeDeadline = qpcNowUs() + crypto::kHandshakeTimeoutMs * 1000ull;
        bool startSent = false, streaming = false, waiting = false;  // waiting for StreamStarted
        std::optional<StreamSettings> ready;
        std::uint64_t nextStats = 0;
        const auto sendStart = [&](const StreamSettings& with) {
            waiting = true;
            channel->send(proto::StartStream{sessionId, static_cast<std::uint32_t>(with.width),
                                             static_cast<std::uint32_t>(with.height),
                                             static_cast<std::uint32_t>(with.fps),
                                             static_cast<std::uint32_t>(with.kbps), with.encrypt});
        };
        for (;;) {
            std::deque<Event> batch;
            {
                std::unique_lock lock(mutex);
                const auto woken = [this] { return stopRequested.load() || !events.empty(); };
                const std::uint64_t until = !status.authenticated ? handshakeDeadline : streaming ? nextStats : 0;
                if (until == 0) {
                    eventsReady.wait(lock, woken);
                } else {
                    const std::uint64_t now = qpcNowUs();
                    if (until > now) eventsReady.wait_for(lock, std::chrono::microseconds(until - now), woken);
                }
                if (stopRequested) break;
                batch.swap(events);
            }
            for (Event& event : batch) {
                if (auto* closed = std::get_if<ClosedEvent>(&event)) {
                    return end(SessionState::Failed,
                               status.authenticated ? SessionError::ConnectionLost : SessionError::ConnectFailed,
                               closed->reason, nullptr);
                }
                if (auto* failed = std::get_if<MediaFailed>(&event))
                    return end(SessionState::Failed, failed->error, failed->detail, "error");
                if (auto* done = std::get_if<HandshakeDone>(&event)) {
                    const crypto::HandshakeResult& result = done->result;
                    status.peerId = result.peer.id;
                    status.peerName = result.peer.name;
                    status.peerAutoConnect = result.autoConnect;
                    if (done->refused != SessionError::None)
                        return end(SessionState::Failed, done->refused,
                                   done->refused == SessionError::OtherDevice
                                       ? "another device answers at this address"
                                       : "the display only takes manual connections",
                                   nullptr);
                    if (!result.ok())
                        return end(SessionState::Failed, errorOf(result), result.detail, nullptr);
                    status.authenticated = true;
                    status.newlyPaired = result.newlyPaired;
                    setStatus(SessionState::Connecting, SessionError::None, "authenticated");
                    {
                        std::lock_guard lock(mutex);
                        keys = result.keys;
                        authenticated = true;
                    }
                    goReady.notify_all();
                } else if (auto* mediaReady = std::get_if<MediaReady>(&event)) {
                    ready = mediaReady->applied;
                    status.output = mediaReady->output;
                    status.outputFallback = mediaReady->fallback;
                } else if (auto* moved = std::get_if<Retargeted>(&event)) {
                    status.output = moved->output;
                    status.outputFallback = false;
                    if (streaming) setStatus(SessionState::Streaming, SessionError::None, "another output");
                } else if (auto* restart = std::get_if<RestartStream>(&event)) {
                    nextSessionId();
                    idrWanted = true;
                    sendStart(restart->applied);
                } else if (auto* m = std::get_if<MessageEvent>(&event)) {
                    if (auto* bye = std::get_if<proto::Bye>(&m->message)) {
                        SessionError why = SessionError::PeerClosed;
                        if (bye->reason.find("version") != std::string::npos) why = SessionError::VersionMismatch;
                        if (bye->reason.find("busy") != std::string::npos) why = SessionError::Busy;
                        status.byeReason = bye->reason;
                        return end(SessionState::Failed, why, "Bye: " + bye->reason, nullptr);
                    } else if (auto* started = std::get_if<proto::StreamStarted>(&m->message)) {
                        if (!started->error.empty())
                            return end(SessionState::Failed,
                                       started->error == "busy" ? SessionError::Busy : SessionError::Refused,
                                       started->error, "refused");
                        if (!waiting || started->sessionId != sessionId) continue;
                        if (started->udpPort == 0 || started->udpPort > 65535)
                            return end(SessionState::Failed, SessionError::Refused, "invalid UDP port", "error");
                        waiting = false;
                        {
                            std::lock_guard lock(mutex);
                            mediaTarget = {channel->peer().ip, static_cast<std::uint16_t>(started->udpPort)};
                            go = true;
                        }
                        goReady.notify_all();
                        if (!streaming) {
                            streaming = true;
                            cpu.sample();
                            nextStats = qpcNowUs() + kStatsUs;
                            setStatus(SessionState::Streaming);
                        }
                    } else if (auto* stats = std::get_if<proto::StatsReport>(&m->message)) {
                        if (stats->sessionId != sessionId) continue;
                        report = *stats;
                        log::debug("display: {} frames, {} dropped, latency {} us, {} kbps", stats->framesCompleted,
                                   stats->framesDropped, stats->latencyUs, stats->recvKbps);
                    }
                }
            }
            if (!status.authenticated && qpcNowUs() >= handshakeDeadline)
                return end(SessionState::Failed, SessionError::ConnectFailed, "handshake timed out", nullptr);
            if (status.authenticated && ready && !startSent) {
                startSent = true;
                sendStart(*ready);
            }
            if (streaming && qpcNowUs() >= nextStats) {
                const SessionStats line = emitStats();
                std::uint32_t average = 0;
                {
                    std::lock_guard lock(statsMutex);
                    if (latencyCount) average = static_cast<std::uint32_t>(latencySumUs / latencyCount);
                    latencySumUs = 0;
                    latencyCount = 0;
                }
                channel->send(proto::HostStats{sessionId, average,
                                               static_cast<std::uint32_t>(line.sentFps * 100 + 0.5), line.encoder});
                nextStats += kStatsUs;
                if (nextStats <= qpcNowUs()) nextStats = qpcNowUs() + kStatsUs;
            }
        }
        end(SessionState::Idle, SessionError::None, "stopped", "user");
    }

    SessionStats emitStats() {
        SessionStats line;
        line.timeUs = net::nowUs();
        line.state = status.state;
        {
            std::lock_guard lock(statsMutex);
            const auto now = static_cast<std::int64_t>(qpcNowUs());
            line.encoder = encoderId;
            line.crossAdapter = crossAdapter;
            line.sentFps = fps.fps(now);
            line.kbps = bitrate.bitsPerSecond(now) / 1000.0;
            if (captureToSend.count(now)) {
                line.captureToSendMedianUs = static_cast<std::uint32_t>(captureToSend.medianUs(now));
                line.captureToSendP95Us = static_cast<std::uint32_t>(captureToSend.p95Us(now));
            }
            if (encodeTime.count(now)) line.encodeUs = static_cast<std::uint32_t>(encodeTime.medianUs(now));
            line.packets = periodPackets;
            line.frames = periodFrames;
            line.keyframes = periodKeyframes;
            line.keyframeBytes = periodKeyframeBytes;
            line.keyframeSendUs = periodKeyframeSendUs;
            periodPackets = periodFrames = periodKeyframes = periodKeyframeBytes = periodKeyframeSendUs = 0;
        }
        line.report = report;
        line.processCpuPercent = cpu.sample();
        if (options.onStats) options.onStats(line);
        return line;
    }

    // ------------------------------------------------------------------ receive thread
    void onMessage(std::span<const std::uint8_t> body, const proto::ControlMessage& message) {
        if (!pingAllowed) return handshakeMessage(body, message);
        if (auto* ping = std::get_if<proto::Ping>(&message)) {
            if (net::ControlChannel* c = sender) c->send(proto::Pong{ping->t0Us, net::nowUs()});
        } else if (auto* request = std::get_if<proto::KeyframeRequest>(&message)) {
            if (request->sessionId == sessionId) idrWanted = true;
        } else {
            push(MessageEvent{message});
        }
    }

    // Runs here, not on the control thread: the keys have to be in place before the next frame is read.
    void handshakeMessage(std::span<const std::uint8_t> body, const proto::ControlMessage& message) {
        if (handshakeOver) return;
        net::ControlChannel* c = sender;
        if (!c) return;
        if (const auto* hello = std::get_if<proto::Hello>(&message)) {
            SessionError refused = SessionError::None;
            if (!auth.expectedPeerId.empty() && hello->deviceId != auth.expectedPeerId)
                refused = SessionError::OtherDevice;
            else if (auth.requireAutoConnect && !hello->autoConnect)
                refused = SessionError::ManualOnly;
            if (refused != SessionError::None) {
                handshakeOver = true;
                HandshakeDone done;
                done.refused = refused;
                done.result.peer.id = hello->deviceId;
                done.result.peer.name = hello->deviceName;
                push(std::move(done));
                return;
            }
        }
        const crypto::HandshakeStep step = handshake->receive(body, message);
        for (const auto& out : step.send) c->sendBody(out);
        if (!step.done) return;
        handshakeOver = true;
        const crypto::HandshakeResult& result = handshake->result();
        if (result.ok()) {
            c->secureReceive(result.keys.controlRecv);
            c->secureSend(result.keys.controlSend);
            pingAllowed = true;
        }
        push(HandshakeDone{result});
    }

    // ------------------------------------------------------------------ media thread
    std::unique_ptr<IFrameSource> source;
    std::unique_ptr<IEncoder> encoder;
    StreamSettings applied;

    void runMedia() {
        try {
            const MediaThreadSetup setup;
            mediaLoop();
        } catch (const std::exception& e) {
            push(MediaFailed{SessionError::EncoderFailed, e.what()});
        }
        encoder.reset();
        source.reset();
    }

    bool failMedia(SessionError error, std::string detail) {
        if (!mediaStop) push(MediaFailed{error, std::move(detail)});
        return false;
    }

    // Opens or reopens what `next` needs; `reopenSource` for the first time or another output.
    bool apply(const StreamSettings& next, bool reopenSource) {
        std::string error;
        if (reopenSource) {
            encoder.reset();
            source = options.openSource ? options.openSource(next, &error) : openDxgiSource(next, &error);
            if (!source) return failMedia(SessionError::CaptureFailed, error);
        }
        if (!encoder) encoder = options.createEncoder ? options.createEncoder() : createMfEncoder();
        const EncodeConfig config{next.encoder, next.gpu, next.width, next.height, next.fps, next.kbps};
        if (!encoder || !encoder->configure(source->device(), config, &error))
            return failMedia(SessionError::EncoderFailed, error);
        applied = next;
        noteEncoder();
        return true;
    }

    void noteEncoder() {
        std::lock_guard lock(statsMutex);
        const codec::EncoderKind kind = encoder->active();
        encoderId = kind == codec::EncoderKind::Auto ? std::string() : std::string(codec::toId(kind));
        crossAdapter = encoder->crossAdapter();
    }

    // Picks up update(); false when the session cannot continue.
    bool applyPending() {
        StreamSettings next;
        {
            std::lock_guard lock(mutex);
            if (!settingsChanged) return true;
            settingsChanged = false;
            next = settings;
        }
        if (options.prepareOutput) next.output = applied.output;
        const StreamSettings before = applied;
        const bool otherSource = next.output != before.output;
        const bool otherEncoder = otherSource || next.encoder != before.encoder || !sameGpu(next.gpu, before.gpu) ||
                                  next.width != before.width || next.height != before.height || next.fps != before.fps;
        if (otherEncoder) {
            if (!apply(next, otherSource)) return false;
        } else if (next.kbps != before.kbps) {
            if (!encoder->setBitrate(next.kbps))
                log::warn("session: {} kbps refused", next.kbps);
            else
                applied.kbps = next.kbps;
        }
        applied.encrypt = next.encrypt;
        // A stream that is about to be restarted gets the new values with its StartStream.
        if (applied.encrypt != before.encrypt) return true;
        if (applied.width != before.width || applied.height != before.height || applied.fps != before.fps ||
            applied.kbps != before.kbps) {
            if (net::ControlChannel* c = sender)
                c->send(proto::ConfigUpdate{sessionId, static_cast<std::uint32_t>(applied.width),
                                            static_cast<std::uint32_t>(applied.height),
                                            static_cast<std::uint32_t>(applied.fps),
                                            static_cast<std::uint32_t>(applied.kbps)});
        }
        return true;
    }

    std::uint64_t reopenAtUs = 0, lostSinceUs = 0, lostReportedUs = 0, retargetSinceUs = 0;

    // False when another output has been asked for meanwhile.
    bool takeRetarget(const std::wstring& output) {
        std::lock_guard lock(mutex);
        if (wantedOutput != output) return false;
        wantedOutput.reset();
        retargetSinceUs = 0;
        return true;
    }

    // Picks up retarget(): the new source replaces the old one only once it has opened.
    bool applyRetarget() {
        std::wstring output;
        {
            std::lock_guard lock(mutex);
            if (!wantedOutput || qpcNowUs() < reopenAtUs) return true;
            output = *wantedOutput;
        }
        // The same name again: the source finds that output by itself, and reopening encoder and all would
        // only interrupt the picture for seconds. Only when it stays lost is it opened anew.
        if (output == applied.output) {
            if (!retargetSinceUs) retargetSinceUs = qpcNowUs();
            if (!source->lost()) {
                if (!takeRetarget(output)) return true;
                idrWanted = true;
                push(Retargeted{output});
                return true;
            }
            if (qpcNowUs() - retargetSinceUs < kLostReportUs) return true;
        }
        StreamSettings next = applied;
        next.output = output;
        std::string error;
        auto opened = options.openSource ? options.openSource(next, &error) : openDxgiSource(next, &error);
        if (!opened) {
            log::debug("session: the output does not open yet: {}", error);
            reopenAtUs = qpcNowUs() + kReopenUs;
            return true;
        }
        if (!takeRetarget(output)) return true;
        encoder.reset();
        source = std::move(opened);
        if (!apply(next, false)) return false;
        lostSinceUs = 0;
        push(Retargeted{output});
        return true;
    }

    void watchCapture() {
        const std::uint64_t now = qpcNowUs();
        if (!source->lost()) {
            lostSinceUs = 0;
            return;
        }
        if (!lostSinceUs) {
            lostSinceUs = now;
            lostReportedUs = 0;
        }
        if (now - lostSinceUs < kLostReportUs || (lostReportedUs && now - lostReportedUs < kLostRepeatUs)) return;
        lostReportedUs = now;
        if (options.onCaptureLost) options.onCaptureLost();
    }

    // The source and encoder for `first`. An output from prepareOutput that does not open falls back to
    // the primary one.
    bool openFirst(StreamSettings first, bool* fallback) {
        if (!options.prepareOutput || first.output.empty()) return apply(first, true);
        const std::uint64_t deadline = qpcNowUs() + kOutputWaitUs;
        std::string error;
        while (!mediaStop) {
            source = options.openSource ? options.openSource(first, &error) : openDxgiSource(first, &error);
            if (source) {
                applied = first;
                return apply(first, false);
            }
            if (qpcNowUs() >= deadline) break;
            Sleep(100);
        }
        log::warn("session: the screen's own output did not open ({}), showing the primary one", error);
        *fallback = true;
        first.output.clear();
        return apply(first, true);
    }

    void mediaLoop() {
        {
            std::unique_lock lock(mutex);
            goReady.wait(lock, [this] { return authenticated || mediaStop.load(); });
        }
        if (mediaStop) return;
        const std::wstring prepared = options.prepareOutput ? options.prepareOutput() : std::wstring();
        StreamSettings first;
        {
            std::lock_guard lock(mutex);
            first = settings;
            settingsChanged = false;
        }
        if (options.prepareOutput) first.output = prepared;
        bool fallback = false;
        if (mediaStop || !openFirst(first, &fallback)) return;
        push(MediaReady{applied, applied.output, fallback});

        const KeepAwake awake;
        std::uint32_t frameId = 0;
        while (!mediaStop) {
            const bool encrypted = applied.encrypt;
            net::Endpoint target;
            {
                std::unique_lock lock(mutex);
                goReady.wait(lock, [this] { return go || mediaStop.load(); });
                go = false;
                target = mediaTarget;
            }
            if (mediaStop) return;
            if (!stream(target, encrypted, frameId)) return;
        }
    }

    // Sends one stream (one session id). True when another one has to be started.
    bool stream(const net::Endpoint& target, bool encrypted, std::uint32_t& frameId) {
        net::UdpSocket socket;
        if (!socket.connect(target))
            return failMedia(SessionError::NetworkFailed, "cannot open a UDP socket to " + target.toString());
        std::unique_ptr<net::AesGcm> cipher;
        proto::PacketEncryption encryption;
        if (encrypted) {
            cipher = net::AesGcm::create(keys.mediaKey(sessionId));
            if (!cipher) return failMedia(SessionError::NetworkFailed, "cannot set up encryption");
            encryption.cipher = cipher.get();
        }
        const std::uint32_t id = sessionId;
        encoder->requestIdr();

        std::uint64_t slot = 0;  // of the last encoded frame; 0 before the first one
        int failures = 0;
        while (!mediaStop) {
            if (!applyRetarget() || !applyPending()) return false;
            watchCapture();
            if (applied.encrypt != encrypted) {
                push(RestartStream{applied});
                return true;
            }
            const auto interval = static_cast<std::uint64_t>(1'000'000 / std::max(applied.fps, 1));
            // Not before a frame interval (minus the tolerance) has passed ...
            if (slot) sleeper.until(slot + interval - kSlotToleranceUs);
            if (mediaStop) break;
            // ... then a new picture at once, and the previous one when the interval passed without.
            const std::uint64_t due = slot + interval;
            std::optional<CapturedFrame> frame;
            const std::uint64_t giveUp = qpcNowUs() + kReopenUs;
            for (;;) {
                const std::uint64_t now = qpcNowUs();
                const int timeoutMs = slot == 0 ? 50 : now < due ? static_cast<int>((due - now + 500) / 1000) : 0;
                frame = source->acquire(timeoutMs);
                if (mediaStop || (frame && (slot == 0 || frame->changed || qpcNowUs() + 1'000 >= due))) break;
                if (!frame && slot != 0) break;
                if (!frame && qpcNowUs() >= giveUp) break;  // look for retarget() and a lost output
                if (!frame) Sleep(5);  // nothing captured yet
            }
            if (mediaStop) break;
            if (!frame) continue;

            const std::uint64_t now = qpcNowUs();
            // Slots advance by whole intervals, so early or late wake-ups do not change the frame rate.
            slot = slot != 0 && now < due + interval / 4 ? due : now;
            if (idrWanted.exchange(false)) encoder->requestIdr();
            const bool encoded = encoder->encode(*frame, [&](EncodedFrame&& out) {
                send(socket, out, id, encrypted ? &encryption : nullptr, ++frameId, now, interval);
            });
            noteEncoder();
            failures = encoded ? 0 : failures + 1;
            if (failures >= kMaxEncodeFailures)
                return failMedia(SessionError::EncoderFailed, "the encoder stopped working");
        }
        return false;
    }

    void send(net::UdpSocket& socket, const EncodedFrame& frame, std::uint32_t id, proto::PacketEncryption* encryption,
              std::uint32_t frameId, std::uint64_t encodeStart, std::uint64_t interval) {
        const std::uint64_t started = qpcNowUs();
        const std::size_t chunks = proto::chunkCountFor(frame.annexB.size());
        // Time between two bursts.
        std::uint64_t gapUs = 0;
        if (chunks > kUnpacedPackets) {
            const std::uint64_t rateKbps =
                std::max<std::uint64_t>(kPaceFactor * static_cast<std::uint64_t>(applied.kbps), kMinPaceKbps);
            const std::uint64_t spreadUs =
                std::min<std::uint64_t>(frame.annexB.size() * 8'000 / rateKbps, interval / 2);
            gapUs = spreadUs / ((chunks - 1) / kBurstPackets);
        }
        proto::FragmentParams params;
        params.sessionId = id;
        params.encryption = encryption;
        params.frameId = frameId;
        params.keyframe = frame.keyframe;
        params.sendTimestampUs = static_cast<std::uint32_t>(net::nowUs());
        std::size_t index = 0, bytes = 0;
        proto::fragment(frame.annexB, params, [&](std::span<const std::uint8_t> packet) {
            if (gapUs && index && index % kBurstPackets == 0) sleeper.until(started + index / kBurstPackets * gapUs);
            ++index;
            if (!mediaStop && socket.send(packet)) bytes += packet.size();
        });
        const std::uint64_t done = qpcNowUs();

        std::lock_guard lock(statsMutex);
        const auto now = static_cast<std::int64_t>(done);
        fps.tick(now);
        bitrate.addBytes(now, bytes);
        const std::uint64_t latency = done > frame.captureUs ? done - frame.captureUs : 0;
        captureToSend.add(now, static_cast<double>(latency));
        encodeTime.add(now, static_cast<double>(frame.encodedUs > encodeStart ? frame.encodedUs - encodeStart : 0));
        latencySumUs += latency;
        ++latencyCount;
        periodPackets += static_cast<std::uint32_t>(index);
        ++periodFrames;
        if (frame.keyframe) {
            ++periodKeyframes;
            if (frame.annexB.size() >= periodKeyframeBytes) {
                periodKeyframeBytes = static_cast<std::uint32_t>(frame.annexB.size());
                periodKeyframeSendUs = static_cast<std::uint32_t>(done - started);
            }
        }
    }
};

HostSession::HostSession(SessionOptions options) : options_(std::move(options)) {}

HostSession::~HostSession() { stop(); }

void HostSession::start(const net::Endpoint& display, const DeviceIdentity& self, const StreamSettings& settings,
                        const SessionAuth& auth) {
    stop();
    impl_ = std::make_unique<Impl>(options_, display, self, settings, auth);
    impl_->control = std::thread([impl = impl_.get()] { impl->runControl(); });
}

void HostSession::update(const StreamSettings& settings) {
    if (impl_) impl_->update(settings);
}

void HostSession::retarget(const std::wstring& output) {
    if (impl_) impl_->retarget(output);
}

void HostSession::requestStop() {
    if (impl_) impl_->requestStop();
}

void HostSession::stop() {
    if (!impl_) return;
    impl_->requestStop();
    if (impl_->control.joinable()) impl_->control.join();
    impl_.reset();
}

}  // namespace ed::host
