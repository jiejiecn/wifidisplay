// SPDX-License-Identifier: GPL-3.0-only
// HostSession end to end against a fake display on 127.0.0.1. The frame source is synthetic, so nothing of
// the desktop is captured.
#include <gtest/gtest.h>

#ifdef _WIN32
#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <timeapi.h>
#else
#include <CoreVideo/CoreVideo.h>
#include <sys/event.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <tuple>
#include <vector>

#include "ed/crypto/handshake.h"
#include "ed/host/clock.h"
#include "ed/host/session.h"
#include "ed/net/aes_gcm.h"
#include "ed/net/clock.h"
#include "ed/net/control_channel.h"
#include "ed/net/random.h"
#include "ed/net/udp_socket.h"
#include "ed/proto/reassembler.h"

namespace {

using namespace std::chrono_literals;
using ed::codec::EncoderKind;
#ifdef _WIN32
using ed::host::ComPtr;
#endif
using ed::host::HostSession;
using ed::host::SessionError;
using ed::host::SessionState;
namespace proto = ed::proto;
namespace net = ed::net;
namespace crypto = ed::crypto;

const crypto::Identity& hostKey() {
    static const crypto::Identity key(crypto::Key32{1, 2, 3});
    return key;
}
const crypto::Identity& displayKey() {
    static const crypto::Identity key(crypto::Key32{4, 5, 6});
    return key;
}

// ---------------------------------------------------------------- synthetic source and fallback encoder
#ifdef _WIN32
ComPtr<ID3D11Device> makeDevice() {
    ComPtr<ID3D11Device> device;
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION,
                                 &device, nullptr, nullptr)))
        D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                          D3D11_SDK_VERSION, &device, nullptr, nullptr);
    return device;
}

// A 640x360 noise picture that changes 60 times a second.
class SyntheticSource final : public ed::host::IFrameSource {
public:
    static constexpr int kWidth = 640, kHeight = 360;
    bool start(const ed::host::OutputInfo&, std::string* err) override {
        device_ = makeDevice();
        if (!device_) {
            if (err) *err = "no D3D11 device";
            return false;
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = kWidth;
        desc.Height = kHeight;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        pixels_.resize(kWidth * kHeight);
        return SUCCEEDED(device_->CreateTexture2D(&desc, nullptr, &texture_));
    }
    std::optional<ed::host::CapturedFrame> acquire(int timeoutMs) override {
        const std::uint64_t now = ed::host::qpcNowUs();
        if (now < next_) {
            if (next_ - now > static_cast<std::uint64_t>(timeoutMs) * 1000) {
                Sleep(static_cast<DWORD>(timeoutMs));
                return ed::host::CapturedFrame{texture_, ed::host::qpcNowUs(), false};
            }
            Sleep(static_cast<DWORD>((next_ - now + 999) / 1000));
        }
        next_ = ed::host::qpcNowUs() + 16'000;
        std::uint32_t x = ++frame_ * 2654435761u;
        for (std::size_t i = 0; i < pixels_.size(); ++i) {
            if (i % 8 == 0) x = x * 1664525u + 1013904223u;
            pixels_[i] = 0xFF000000u | (x >> 8);
        }
        ComPtr<ID3D11DeviceContext> context;
        device_->GetImmediateContext(&context);
        context->UpdateSubresource(texture_.Get(), 0, nullptr, pixels_.data(), kWidth * 4, 0);
        return ed::host::CapturedFrame{texture_, ed::host::qpcNowUs(), true};
    }
    ID3D11Device* device() override { return device_.Get(); }

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11Texture2D> texture_;
    std::vector<std::uint32_t> pixels_;
    std::uint64_t next_ = 0;
    std::uint32_t frame_ = 0;
};

#else
// The few Windows calls of this file.
using DWORD = unsigned;
// As precise as Windows after timeBeginPeriod(1): the system defers ordinary timers by several milliseconds.
void Sleep(DWORD milliseconds) {
    const int queue = kqueue();
    struct kevent timer, fired;
    EV_SET(&timer, 1, EVFILT_TIMER, EV_ADD | EV_ONESHOT, NOTE_USECONDS | NOTE_CRITICAL, milliseconds * 1000, nullptr);
    if (milliseconds) kevent(queue, &timer, 1, &fired, 1, nullptr);
    close(queue);
}
void timeBeginPeriod(unsigned) {}
void timeEndPeriod(unsigned) {}

// A 640x360 noise picture (NV12, as the screen capture delivers) that changes 60 times a second.
class SyntheticSource final : public ed::host::IFrameSource {
public:
    static constexpr int kWidth = 640, kHeight = 360;
    bool start(const ed::host::OutputInfo&, std::string* err) override {
        const void* key = kCVPixelBufferIOSurfacePropertiesKey;
        CFDictionaryRef surface = CFDictionaryCreate(nullptr, nullptr, nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
                                                     &kCFTypeDictionaryValueCallBacks);
        const void* value = surface;
        CFDictionaryRef attributes = CFDictionaryCreate(nullptr, &key, &value, 1, &kCFTypeDictionaryKeyCallBacks,
                                                        &kCFTypeDictionaryValueCallBacks);
        CVPixelBufferRef buffer = nullptr;
        const CVReturn created = CVPixelBufferCreate(
            nullptr, kWidth, kHeight, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, attributes, &buffer);
        CFRelease(attributes);
        CFRelease(surface);
        if (created != kCVReturnSuccess) {
            if (err) *err = "no pixel buffer";
            return false;
        }
        texture_ = ed::host::FrameTexture(buffer);
        CVPixelBufferRelease(buffer);
        return true;
    }
    std::optional<ed::host::CapturedFrame> acquire(int timeoutMs) override {
        const std::uint64_t now = ed::host::qpcNowUs();
        if (now < next_) {
            if (next_ - now > static_cast<std::uint64_t>(timeoutMs) * 1000) {
                Sleep(static_cast<DWORD>(timeoutMs));
                return ed::host::CapturedFrame{texture_, ed::host::qpcNowUs(), false};
            }
            Sleep(static_cast<DWORD>((next_ - now + 999) / 1000));
        }
        next_ = ed::host::qpcNowUs() + 16'000;
        std::uint32_t x = ++frame_ * 2654435761u;
        CVPixelBufferLockBaseAddress(texture_.get(), 0);
        for (std::size_t plane = 0; plane < 2; ++plane) {
            auto* row = static_cast<std::uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(texture_.get(), plane));
            const std::size_t stride = CVPixelBufferGetBytesPerRowOfPlane(texture_.get(), plane);
            const std::size_t rows = CVPixelBufferGetHeightOfPlane(texture_.get(), plane);
            for (std::size_t y = 0; y < rows; ++y, row += stride)
                for (std::size_t i = 0; i < kWidth; ++i) {
                    if (i % 8 == 0) x = x * 1664525u + 1013904223u;
                    row[i] = static_cast<std::uint8_t>(x >> 8);  // runs of 8 equal bytes, as on Windows
                }
        }
        CVPixelBufferUnlockBaseAddress(texture_.get(), 0);
        return ed::host::CapturedFrame{texture_, ed::host::qpcNowUs(), true};
    }
    ed::host::FrameDevice* device() override { return nullptr; }

private:
    ed::host::FrameTexture texture_;
    std::uint64_t next_ = 0;
    std::uint32_t frame_ = 0;
};

#endif

std::unique_ptr<ed::host::IFrameSource> openSynthetic(const ed::host::StreamSettings&, std::string* err) {
    auto source = std::make_unique<SyntheticSource>();
    if (!source->start({}, err)) return nullptr;
    return source;
}

// For machines without a usable H.264 encoder (a CI runner without a GPU, on Windows): Annex-B shaped bytes.
class FakeEncoder : public ed::host::IEncoder {
public:
    bool configure(ed::host::FrameDevice*, const ed::host::EncodeConfig& config, std::string*) override {
        config_ = config;
        kbps_ = config.kbps;
        idr_ = true;
        return true;
    }
    bool encode(const ed::host::CapturedFrame& frame,
                const std::function<void(ed::host::EncodedFrame&&)>& sink) override {
        ed::host::EncodedFrame out;
        out.keyframe = idr_.exchange(false);
        if (out.keyframe) {
            const auto size = static_cast<std::uint8_t>(config_.width / 16);
            out.annexB = {0, 0, 0, 1, 0x67, 0x42, size, 0, 0, 0, 1, 0x68, 0xCE, 0, 0, 0, 1, 0x65};
        } else {
            out.annexB = {0, 0, 0, 1, 0x41};
        }
        out.annexB.resize(out.annexB.size() + static_cast<std::size_t>(kbps_ * 1000 / 8 / config_.fps), 0x55);
        out.captureUs = frame.captureUs;
        out.encodedUs = ed::host::qpcNowUs();
        sink(std::move(out));
        return true;
    }
    void requestIdr() override { idr_ = true; }
    bool setBitrate(int kbps) override {
        kbps_ = kbps;
        return true;
    }
    EncoderKind active() const override { return EncoderKind::Software; }

private:
    ed::host::EncodeConfig config_;
    std::atomic<int> kbps_{0};
    std::atomic<bool> idr_{true};
};

#ifdef _WIN32
bool realEncoderWorks() {
    static const bool works = [] {
        const auto device = makeDevice();
        auto encoder = ed::host::createMfEncoder();
        std::string error;
        const bool ok = device && encoder->configure(device.Get(), {EncoderKind::Software, {}, 640, 360, 30, 2000},
                                                     &error);
        if (!ok) std::printf("software encoder unavailable (%s): using a fake encoder\n", error.c_str());
        return ok;
    }();
    return works;
}
#else
bool realEncoderWorks() {
    static const bool works = [] {
        auto encoder = ed::host::createVideoToolboxEncoder();
        std::string error;
        const bool ok = encoder->configure(nullptr, {EncoderKind::Software, {}, 640, 360, 30, 2000}, &error);
        if (!ok) std::printf("software encoder unavailable (%s): using a fake encoder\n", error.c_str());
        return ok;
    }();
    return works;
}
#endif

// ---------------------------------------------------------------- NAL helpers
std::vector<std::vector<std::uint8_t>> nals(const std::vector<std::uint8_t>& data) {
    std::vector<std::size_t> starts;
    for (std::size_t i = 0; i + 2 < data.size(); ++i)
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
            starts.push_back(i + 3);
            i += 2;
        }
    std::vector<std::vector<std::uint8_t>> out;
    for (std::size_t k = 0; k < starts.size(); ++k) {
        std::size_t end = k + 1 < starts.size() ? starts[k + 1] - 3 : data.size();
        out.emplace_back(data.begin() + static_cast<std::ptrdiff_t>(starts[k]),
                         data.begin() + static_cast<std::ptrdiff_t>(end));
    }
    return out;
}
bool hasNal(const std::vector<std::uint8_t>& data, int type) {
    for (const auto& n : nals(data))
        if (!n.empty() && (n[0] & 0x1F) == type) return true;
    return false;
}
std::vector<std::uint8_t> spsOf(const std::vector<std::uint8_t>& data) {
    for (auto& n : nals(data))
        if (!n.empty() && (n[0] & 0x1F) == 7) return n;
    return {};
}

// ---------------------------------------------------------------- fake display
struct Received {
    proto::CompletedFrame frame;
    std::uint64_t atUs;
};

// Runs the real DisplayHandshake. Unless told otherwise it is already paired with hostKey().
class FakeDisplay {
public:
    struct Behaviour {
        std::uint32_t version = proto::kProtocolVersion;
        std::string refuse;  // StreamStarted.error
        int idleTimeoutMs = 5000;
        bool paired = true;              // the owner is hostKey()
        std::optional<crypto::Key32> owner;  // another owner
        bool busy = false;
        std::optional<std::string> code;  // pairing screen open with this code
        bool locked = false;
    };

    // Not a default argument: clang cannot use Behaviour's member initialisers there.
    FakeDisplay() : FakeDisplay(Behaviour{}) {}
    explicit FakeDisplay(Behaviour behaviour) : behaviour_(behaviour), gate_(behaviour) {
        if (behaviour_.owner)
            owner_ = behaviour_.owner;
        else if (behaviour_.paired)
            owner_ = hostKey().publicKey();
        EXPECT_TRUE(listener_.listen(0));
        EXPECT_TRUE(udp_.bind(0));
        accept_ = std::thread([this] {
            auto channel = listener_.accept(10'000, {.idleTimeoutMs = behaviour_.idleTimeoutMs});
            if (!channel) return;
            std::lock_guard lock(sendMutex_);
            channel_ = std::move(channel);
            channel_->start(
                [this](std::span<const std::uint8_t> body, const proto::ControlMessage& m) { onMessage(body, m); },
                [this](std::string) {
                    std::lock_guard l(mutex_);
                    closed_ = true;
                    changed_.notify_all();
                });
        });
    }
    ~FakeDisplay() {
        stop_ = true;
        listener_.close();
        accept_.join();
        if (pinger_.joinable()) pinger_.join();
        udp_.close();
        if (media_.joinable()) media_.join();
        channel_.reset();
    }

    net::Endpoint endpoint() const { return {0x7F000001, listener_.localPort()}; }

    bool send(const proto::ControlMessage& m) {
        std::lock_guard lock(sendMutex_);
        return channel_ && channel_->send(m);
    }
    void vanish() {
        std::lock_guard lock(sendMutex_);
        if (channel_) channel_->close();
    }

    template <class Predicate>
    bool wait(Predicate predicate, std::chrono::milliseconds timeout = 5000ms) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] { return predicate(); });
    }

    // Guarded by mutex_; read them inside wait() or through the copies below.
    std::vector<proto::ControlMessage> messages_;
    std::vector<Received> frames_;
    bool closed_ = false;
    // Datagrams of all streams as they arrived.
    std::vector<std::vector<std::uint8_t>> datagrams_;

    std::vector<Received> frames() {
        std::lock_guard lock(mutex_);
        return frames_;
    }
    std::vector<std::vector<std::uint8_t>> datagrams() {
        std::lock_guard lock(mutex_);
        return datagrams_;
    }
    crypto::MediaKey mediaKey(std::uint32_t sessionId) {
        std::lock_guard lock(mutex_);
        return keys_.mediaKey(sessionId);
    }
    std::optional<crypto::Key32> owner() {
        std::lock_guard lock(mutex_);
        return owner_;
    }
    template <class T>
    std::vector<T> all() {
        std::lock_guard lock(mutex_);
        return allLocked<T>();
    }
    template <class T>
    std::vector<T> allLocked() const {
        std::vector<T> out;
        for (const auto& m : messages_)
            if (auto* v = std::get_if<T>(&m)) out.push_back(*v);
        return out;
    }

private:
    class Gate final : public crypto::PairingGate {
    public:
        explicit Gate(const Behaviour& b) : code_(b.code), locked_(b.locked) {}
        Attempt takeAttempt() override {
            if (locked_) return {State::Locked, {}};
            if (!code_) return {State::Closed, {}};
            return {State::Open, *code_};
        }
        void succeeded() override {}

    private:
        std::optional<std::string> code_;
        bool locked_;
    };

    // The channel is set before its receive thread starts and outlives it.
    void onMessage(std::span<const std::uint8_t> body, const proto::ControlMessage& m) {
        {
            std::lock_guard lock(mutex_);
            messages_.push_back(m);
        }
        changed_.notify_all();
        if (!authenticated_) return handshake(body, m);
        if (auto* start = std::get_if<proto::StartStream>(&m)) {
            if (!behaviour_.refuse.empty()) {
                channel_->send(proto::StreamStarted{start->sessionId, 0, behaviour_.refuse});
                return;
            }
            started_ = true;
            {
                std::lock_guard lock(mutex_);
                sessionId_ = start->sessionId;
                encrypted_ = start->encrypted;
                ++generation_;
            }
            if (!media_.joinable()) media_ = std::thread([this] { receive(); });
            channel_->send(proto::StreamStarted{start->sessionId, udp_.localPort(), ""});
        }
    }

    void handshake(std::span<const std::uint8_t> body, const proto::ControlMessage& m) {
        if (!handshake_) {
            if (auto* hello = std::get_if<proto::Hello>(&m); hello && behaviour_.version != proto::kProtocolVersion) {
                channel_->send(proto::Hello{behaviour_.version, "display-id", "Fake display", "0"});
                return;
            }
            handshake_ = std::make_unique<crypto::DisplayHandshake>(crypto::DisplayHandshakeConfig{
                {"display-id", "Fake display", "0", displayKey()},
                net::randomBytes,
                behaviour_.paired || behaviour_.owner ? 2u : 1u,
                true,
                &gate_,
                [this] { return owner(); },
                [this](const crypto::Key32&) { return behaviour_.busy; },
                [this](const crypto::PeerInfo& peer) {
                    std::lock_guard lock(mutex_);
                    owner_ = peer.identityKey;
                    return true;
                }});
        }
        const crypto::HandshakeStep step = handshake_->receive(body, m);
        const auto& result = handshake_->result();
        if (step.done && result.ok()) {
            {
                std::lock_guard lock(mutex_);
                keys_ = result.keys;
            }
            authenticated_ = true;
            channel_->secureReceive(result.keys.controlRecv);
            channel_->sendBodyAndSecure(step.send.back(), result.keys.controlSend);
            // As the protocol has it: Ping from the end of the handshake on, once a second, until the stream
            // starts. (The fake sends nothing of its own after StreamStarted.)
            pinger_ = std::thread([this] { ping(); });
            return;
        }
        for (const auto& out : step.send) channel_->sendBody(out);
    }

    void ping() {
        while (!stop_ && !started_) {
            send(proto::Ping{net::nowUs()});
            for (int i = 0; i < 100 && !stop_ && !started_; ++i) std::this_thread::sleep_for(10ms);
        }
    }

    void receive() {
        std::unique_ptr<net::AesGcm> cipher;
        std::unique_ptr<proto::Reassembler> reassembler;
        int generation = 0;
        std::vector<std::uint8_t> buffer(2000);
        while (!stop_) {
            const int n = udp_.recv(buffer, 100);
            if (n == net::UdpSocket::kClosed) return;
            if (n <= 0) continue;
            std::lock_guard lock(mutex_);
            if (generation != generation_) {
                generation = generation_;
                proto::ReassemblerConfig config;
                config.sessionId = sessionId_;
                cipher.reset();
                if (encrypted_) {
                    cipher = net::AesGcm::create(keys_.mediaKey(sessionId_));
                    config.cipher = cipher.get();
                }
                reassembler = std::make_unique<proto::Reassembler>(config);
            }
            datagrams_.emplace_back(buffer.begin(), buffer.begin() + n);
            if (datagrams_.size() > 4000) datagrams_.erase(datagrams_.begin(), datagrams_.begin() + 2000);
            reassembler->push({buffer.data(), static_cast<std::size_t>(n)});
            while (auto frame = reassembler->pop()) {
                frames_.push_back({std::move(*frame), net::nowUs()});
                changed_.notify_all();
            }
        }
    }

    const Behaviour behaviour_;
    Gate gate_;
    net::ControlListener listener_;
    net::UdpSocket udp_;
    std::mutex sendMutex_;  // guards channel_ against the test thread
    std::unique_ptr<net::ControlChannel> channel_;
    std::unique_ptr<crypto::DisplayHandshake> handshake_;  // receive thread
    std::atomic<bool> authenticated_{false};
    std::mutex mutex_;
    std::condition_variable changed_;
    std::optional<crypto::Key32> owner_;
    crypto::SessionKeys keys_;
    std::uint32_t sessionId_ = 0;
    bool encrypted_ = false;
    int generation_ = 0;
    std::atomic<bool> stop_{false};
    std::atomic<bool> started_{false};
    std::thread accept_, media_, pinger_;
};

// ---------------------------------------------------------------- the host under test
ed::host::DeviceIdentity self() { return {"host-id", "Test PC", hostKey()}; }

struct Host {
    explicit Host(int idleTimeoutMs = 5000) : session(options(idleTimeoutMs)) {}

    ed::host::SessionOptions options(int idleTimeoutMs) {
        ed::host::SessionOptions o;
        o.openSource = openSynthetic;
        if (!realEncoderWorks()) o.createEncoder = [] { return std::make_unique<FakeEncoder>(); };
        o.knownDisplayKey = [this](const std::string&) {
            std::lock_guard lock(mutex);
            return known;
        };
        o.storeDisplay = [this](const crypto::PeerInfo& peer) {
            std::lock_guard lock(mutex);
            stored.push_back(peer);
            return true;
        };
        o.onStatus = [this](const ed::host::SessionStatus& s) {
            std::lock_guard lock(mutex);
            statuses.push_back(s);
            changed.notify_all();
        };
        o.onStats = [this](const ed::host::SessionStats& s) {
            std::lock_guard lock(mutex);
            stats.push_back(s);
        };
        o.appVersion = "test";
        o.idleTimeoutMs = idleTimeoutMs;
        o.connectTimeoutMs = 4000;
        return o;
    }

    static ed::host::StreamSettings settings() {
        ed::host::StreamSettings s;
        s.encoder = EncoderKind::Software;
        s.width = 640;
        s.height = 360;
        s.fps = 30;
        s.kbps = 2000;
        return s;
    }

    void start(const net::Endpoint& endpoint, const ed::host::SessionAuth& auth = {}) {
        session.start(endpoint, self(), settings(), auth);
    }

    std::optional<ed::host::SessionStatus> waitFor(SessionState state, std::chrono::milliseconds timeout = 8000ms) {
        std::unique_lock lock(mutex);
        std::optional<ed::host::SessionStatus> found;
        changed.wait_for(lock, timeout, [&] {
            for (const auto& s : statuses)
                if (s.state == state) {
                    found = s;
                    return true;
                }
            return false;
        });
        return found;
    }

    std::mutex mutex;
    std::condition_variable changed;
    std::vector<ed::host::SessionStatus> statuses;
    std::vector<ed::host::SessionStats> stats;
    std::optional<crypto::Key32> known = displayKey().publicKey();
    std::vector<crypto::PeerInfo> stored;
    HostSession session;  // last: destroyed first, while the members its callbacks use still exist
};

class Session : public ::testing::Test {
protected:
    void SetUp() override { timeBeginPeriod(1); }
    void TearDown() override { timeEndPeriod(1); }
};

TEST_F(Session, StreamsAfterTheHandshake) {
    FakeDisplay display;
    Host host;
    host.start(display.endpoint());
    ASSERT_TRUE(host.waitFor(SessionState::Connecting));
    const auto streaming = host.waitFor(SessionState::Streaming);
    ASSERT_TRUE(streaming);
    EXPECT_EQ(streaming->peerName, "Fake display");
    EXPECT_EQ(streaming->peerId, "display-id");

    const auto hello = display.all<proto::Hello>();
    ASSERT_EQ(hello.size(), 1u);
    EXPECT_EQ(hello[0].protocolVersion, proto::kProtocolVersion);
    EXPECT_EQ(hello[0].deviceId, "host-id");
    EXPECT_EQ(hello[0].deviceName, "Test PC");
    const auto start = display.all<proto::StartStream>();
    ASSERT_EQ(start.size(), 1u);
    EXPECT_NE(start[0].sessionId, 0u);
    EXPECT_EQ(start[0].width, 640u);
    EXPECT_EQ(start[0].height, 360u);
    EXPECT_EQ(start[0].fps, 30u);
    EXPECT_EQ(start[0].bitrateKbps, 2000u);
    EXPECT_FALSE(start[0].encrypted);

    const std::uint64_t t0 = net::nowUs();
    ASSERT_TRUE(display.send(proto::Ping{t0}));
    const auto answered = [&] {
        const auto pongs = display.allLocked<proto::Pong>();
        return std::any_of(pongs.begin(), pongs.end(), [&](const proto::Pong& p) { return p.t0Us == t0; });
    };
    ASSERT_TRUE(display.wait(answered, 1000ms));
    const auto pongs = display.all<proto::Pong>();
    const auto pong = *std::find_if(pongs.begin(), pongs.end(), [&](const proto::Pong& p) { return p.t0Us == t0; });
    EXPECT_GE(pong.hostUs, t0);
    EXPECT_LE(pong.hostUs, net::nowUs());

    ASSERT_TRUE(display.send(proto::StatsReport{start[0].sessionId, 100, 40, 1, 500, 30000, 2000, 3000, 1900}));
    ASSERT_TRUE(display.wait([&] { return display.frames_.size() >= 60; }));
    const auto frames = display.frames();
    EXPECT_TRUE(frames[0].frame.keyframe);
    EXPECT_TRUE(hasNal(frames[0].frame.data, 7));
    EXPECT_TRUE(hasNal(frames[0].frame.data, 8));
    EXPECT_TRUE(hasNal(frames[0].frame.data, 5));
    for (const auto& f : frames) {
        ASSERT_GE(f.frame.data.size(), 4u);
        EXPECT_EQ(f.frame.data[0], 0);
        EXPECT_EQ(f.frame.data[1], 0);
        EXPECT_TRUE(f.frame.data[2] == 1 || (f.frame.data[2] == 0 && f.frame.data[3] == 1));
    }
    // 30 frames per second, whatever the source delivers.
    const double seconds = static_cast<double>(frames[59].atUs - frames[29].atUs) / 1e6;
    EXPECT_NEAR(30.0 / seconds, 30.0, 4.0);

    ASSERT_TRUE(display.wait([&] { return display.allLocked<proto::HostStats>().size() >= 2; }, 2000ms));
    const auto hostStats = display.all<proto::HostStats>().back();
    EXPECT_EQ(hostStats.sessionId, start[0].sessionId);
    EXPECT_EQ(hostStats.encoder, "software");
    EXPECT_GT(hostStats.captureToSendUs, 0u);
    EXPECT_GT(hostStats.sentFpsX100, 1000u);
    {
        std::lock_guard lock(host.mutex);
        ASSERT_FALSE(host.stats.empty());
        ASSERT_TRUE(host.stats.back().report);
        EXPECT_EQ(host.stats.back().report->latencyUs, 30000u);
    }

    host.session.stop();
    EXPECT_TRUE(host.waitFor(SessionState::Idle, 0ms));
    ASSERT_TRUE(display.wait([&] { return display.closed_; }, 2000ms));
    const auto bye = display.all<proto::Bye>();
    ASSERT_EQ(bye.size(), 1u);
}

// 13.3 and 16.7 ms intervals: the slots hold the rate whatever the source delivers.
TEST_F(Session, PacesAtTheHigherFrameRates) {
    for (const int fps : {60, 75}) {
        FakeDisplay display;
        Host host;
        auto settings = Host::settings();
        settings.fps = fps;
        host.session.start(display.endpoint(), self(), settings, {});
        ASSERT_TRUE(display.wait([&] { return display.frames_.size() >= 150; }, 8000ms)) << fps;
        const auto frames = display.frames();
        const double seconds = static_cast<double>(frames[149].atUs - frames[29].atUs) / 1e6;
        EXPECT_NEAR(120.0 / seconds, fps, fps * 0.1) << fps;
        host.session.stop();
    }
}

TEST_F(Session, KeyframeRequestBitrateAndSizeChange) {
    FakeDisplay display;
    Host host;
    host.start(display.endpoint());
    ASSERT_TRUE(host.waitFor(SessionState::Streaming));
    ASSERT_TRUE(display.wait([&] { return display.frames_.size() >= 15; }));
    const auto sessionId = display.all<proto::StartStream>().front().sessionId;

    const auto keyframesAfter = [&](std::size_t from) {
        for (std::size_t i = from; i < display.frames_.size(); ++i)
            if (display.frames_[i].frame.keyframe) return true;
        return false;
    };
    std::size_t count = display.frames().size();
    const std::uint64_t asked = net::nowUs();
    ASSERT_TRUE(display.send(proto::KeyframeRequest{sessionId}));
    ASSERT_TRUE(display.wait([&] { return keyframesAfter(count); }, 1000ms));
    EXPECT_LT(net::nowUs() - asked, 300'000u);

    const auto firstSps = spsOf(display.frames().front().frame.data);
    auto settings = Host::settings();
    settings.kbps = 1000;
    host.session.update(settings);
    ASSERT_TRUE(display.wait([&] { return display.allLocked<proto::ConfigUpdate>().size() == 1; }, 2000ms));
    auto update = display.all<proto::ConfigUpdate>().back();
    EXPECT_EQ(update.sessionId, sessionId);
    EXPECT_EQ(update.bitrateKbps, 1000u);
    EXPECT_EQ(update.width, 640u);

    settings.width = 960;
    settings.height = 540;
    host.session.update(settings);
    ASSERT_TRUE(display.wait([&] { return display.allLocked<proto::ConfigUpdate>().size() == 2; }, 8000ms));
    update = display.all<proto::ConfigUpdate>().back();
    EXPECT_EQ(update.width, 960u);
    EXPECT_EQ(update.height, 540u);
    // The stream continues with an IDR of the new size.
    const auto newSize = [&] {
        for (const auto& f : display.frames_)
            if (f.frame.keyframe && spsOf(f.frame.data) != firstSps) return true;
        return false;
    };
    ASSERT_TRUE(display.wait(newSize, 3000ms));
    count = display.frames().size();
    ASSERT_TRUE(display.wait([&] { return display.frames_.size() >= count + 10; }, 2000ms));
}

// What the encoders of one session were told, across reopenings.
struct LowLatencyLog {
    std::mutex mutex;
    int encoders = 0;
    std::vector<bool> configuredWith;  // the mode in force at each configure()
    std::vector<bool> modes;           // of every setLowLatencyMode()
};

class LowLatencyEncoder final : public FakeEncoder {
public:
    explicit LowLatencyEncoder(std::shared_ptr<LowLatencyLog> log) : log_(std::move(log)) {
        std::lock_guard lock(log_->mutex);
        ++log_->encoders;
    }
    bool configure(ed::host::FrameDevice* device, const ed::host::EncodeConfig& config, std::string* err) override {
        {
            std::lock_guard lock(log_->mutex);
            log_->configuredWith.push_back(on_);
        }
        return FakeEncoder::configure(device, config, err);
    }
    bool encode(const ed::host::CapturedFrame& frame,
                const std::function<void(ed::host::EncodedFrame&&)>& sink) override {
        active_ = on_.load();
        return FakeEncoder::encode(frame, sink);
    }
    void setLowLatencyMode(bool on) override {
        on_ = on;
        std::lock_guard lock(log_->mutex);
        log_->modes.push_back(on);
    }
    bool lowLatencyActive() const override { return active_; }

private:
    std::shared_ptr<LowLatencyLog> log_;
    std::atomic<bool> on_{false}, active_{false};
};

TEST_F(Session, LowLatencyReachesTheEncoderWithoutRestartingAnything) {
    const auto log = std::make_shared<LowLatencyLog>();
    FakeDisplay display;
    Host host;
    auto options = host.options(5000);
    options.createEncoder = [log] { return std::make_unique<LowLatencyEncoder>(log); };
    HostSession session(options);
    session.start(display.endpoint(), self(), Host::settings());
    ASSERT_TRUE(host.waitFor(SessionState::Streaming));
    ASSERT_TRUE(display.wait([&] { return display.frames_.size() >= 5; }));

    const auto read = [&] {
        std::lock_guard lock(log->mutex);
        return std::tuple{log->encoders, log->configuredWith, log->modes};
    };
    // Until the next statistics line after `from` says `active`.
    const auto statsSay = [&](bool active, std::size_t from) {
        for (int i = 0; i < 300; ++i) {
            {
                std::lock_guard lock(host.mutex);
                for (std::size_t k = from; k < host.stats.size(); ++k)
                    if (host.stats[k].lowLatencyActive == active) return true;
            }
            std::this_thread::sleep_for(10ms);
        }
        return false;
    };
    const auto statsCount = [&] {
        std::lock_guard lock(host.mutex);
        return host.stats.size();
    };

    auto settings = Host::settings();
    for (const bool on : {true, false, true}) {
        settings.lowLatency = on;
        const std::size_t from = statsCount();
        session.update(settings);
        ASSERT_TRUE(statsSay(on, from)) << on;
        EXPECT_EQ(std::get<2>(read()).back(), on);
    }
    std::size_t count = display.frames().size();
    ASSERT_TRUE(display.wait([&] { return display.frames_.size() >= count + 10; }));
    EXPECT_EQ(std::get<0>(read()), 1);
    EXPECT_EQ(std::get<1>(read()), std::vector<bool>{false});  // configure() was not called again
    EXPECT_EQ(std::get<2>(read()), (std::vector<bool>{false, true, false, true}));
    EXPECT_TRUE(display.all<proto::ConfigUpdate>().empty());
    EXPECT_EQ(display.all<proto::StartStream>().size(), 1u);
    const auto frames = display.frames();
    for (std::size_t i = 1; i < frames.size(); ++i) EXPECT_FALSE(frames[i].frame.keyframe) << i;

    // Another size: the encoder is configured again and still told.
    settings.width = 960;
    settings.height = 540;
    session.update(settings);
    ASSERT_TRUE(display.wait([&] { return display.allLocked<proto::ConfigUpdate>().size() == 1; }, 3000ms));
    EXPECT_EQ(std::get<1>(read()), (std::vector<bool>{false, true}));

    // Another output: a new encoder, told before it is configured.
    session.retarget(L"OTHER");
    for (int i = 0; i < 300 && std::get<0>(read()) < 2; ++i) std::this_thread::sleep_for(10ms);
    EXPECT_EQ(std::get<0>(read()), 2);
    for (int i = 0; i < 300 && std::get<1>(read()).size() < 3; ++i) std::this_thread::sleep_for(10ms);
    EXPECT_EQ(std::get<1>(read()), (std::vector<bool>{false, true, true}));
    // Counted only now: a line written before the switch would pass as well.
    const std::size_t from = statsCount();
    EXPECT_TRUE(statsSay(true, from));
    session.stop();
}

TEST_F(Session, LowLatencyAppliesFromTheFirstOpening) {
    const auto log = std::make_shared<LowLatencyLog>();
    FakeDisplay display;
    Host host;
    auto options = host.options(5000);
    options.createEncoder = [log] { return std::make_unique<LowLatencyEncoder>(log); };
    HostSession session(options);
    auto settings = Host::settings();
    settings.lowLatency = true;
    session.start(display.endpoint(), self(), settings);
    ASSERT_TRUE(host.waitFor(SessionState::Streaming));
    ASSERT_TRUE(display.wait([&] { return display.frames_.size() >= 5; }));
    session.stop();
    std::lock_guard lock(log->mutex);
    EXPECT_EQ(log->configuredWith, std::vector<bool>{true});
    std::lock_guard stats(host.mutex);
    ASSERT_FALSE(host.stats.empty());
    EXPECT_TRUE(host.stats.back().lowLatencyActive);
}

TEST_F(Session, VersionMismatch) {
    FakeDisplay display({.version = 99});
    Host host;
    host.start(display.endpoint());
    const auto failed = host.waitFor(SessionState::Failed);
    ASSERT_TRUE(failed);
    EXPECT_EQ(failed->error, SessionError::VersionMismatch);
    ASSERT_TRUE(display.wait([&] { return !display.allLocked<proto::Bye>().empty(); }, 3000ms));
    EXPECT_TRUE(display.all<proto::StartStream>().empty());
}

TEST_F(Session, BusyDisplayRefuses) {
    FakeDisplay display({.version = proto::kProtocolVersion, .refuse = "busy"});
    Host host;
    host.start(display.endpoint());
    const auto failed = host.waitFor(SessionState::Failed);
    ASSERT_TRUE(failed);
    EXPECT_EQ(failed->error, SessionError::Busy);
    EXPECT_EQ(failed->peerName, "Fake display");
}

TEST_F(Session, PeerVanishing) {
    FakeDisplay display;
    Host host;
    host.start(display.endpoint());
    ASSERT_TRUE(host.waitFor(SessionState::Streaming));
    display.vanish();
    const auto failed = host.waitFor(SessionState::Failed, 2000ms);
    ASSERT_TRUE(failed);
    EXPECT_EQ(failed->error, SessionError::ConnectionLost);
}

// Capture and encoder that take longer to open than either side waits for a message.
TEST_F(Session, SlowSourceStillReachesStreaming) {
    FakeDisplay display({.version = proto::kProtocolVersion, .refuse = "", .idleTimeoutMs = 2000});
    Host host(2000);
    ed::host::SessionOptions options = host.options(2000);
    options.openSource = [](const ed::host::StreamSettings& settings, std::string* err) {
        std::this_thread::sleep_for(3500ms);
        return openSynthetic(settings, err);
    };
    HostSession session(options);
    session.start(display.endpoint(), self(), Host::settings());
    // Answered while the source is still opening.
    ASSERT_TRUE(display.wait([&] { return display.allLocked<proto::Pong>().size() >= 3; }, 3400ms));
    EXPECT_TRUE(display.all<proto::StartStream>().empty());
    ASSERT_TRUE(host.waitFor(SessionState::Streaming));
    ASSERT_TRUE(display.wait([&] { return display.frames_.size() >= 5; }));
    std::lock_guard lock(host.mutex);
    for (const auto& s : host.statuses) EXPECT_NE(s.state, SessionState::Failed) << s.detail;
}

TEST_F(Session, SilentPeerTimesOut) {
    FakeDisplay display;  // sends nothing after StreamStarted
    Host host(1500);
    host.start(display.endpoint());
    ASSERT_TRUE(host.waitFor(SessionState::Streaming));
    const auto failed = host.waitFor(SessionState::Failed, 4000ms);
    ASSERT_TRUE(failed);
    EXPECT_EQ(failed->error, SessionError::ConnectionLost);
}

TEST_F(Session, RefusedConnection) {
    std::uint16_t port = 0;
    {
        net::ControlListener listener;
        ASSERT_TRUE(listener.listen(0));
        port = listener.localPort();
    }
    Host host;
    host.start({0x7F000001, port});
    const auto failed = host.waitFor(SessionState::Failed);
    ASSERT_TRUE(failed);
    EXPECT_EQ(failed->error, SessionError::ConnectFailed);
}

// stop() must cancel a pending connect.
TEST_F(Session, StopDuringConnect) {
    std::mutex mutex;
    std::vector<ed::host::SessionStatus> statuses;
    ed::host::SessionOptions options;
    options.openSource = openSynthetic;
    // stop() also joins the media thread; a real encoder can take seconds to open on a loaded machine.
    options.createEncoder = [] { return std::make_unique<FakeEncoder>(); };
    options.onStatus = [&](const ed::host::SessionStatus& s) {
        std::lock_guard lock(mutex);
        statuses.push_back(s);
    };
    options.connectTimeoutMs = 20'000; // far above the limit below: an uncancelled connect cannot pass
    HostSession session(options);
    session.start({0x0AFFFF01, 47800}, self(), Host::settings()); // 10.255.255.1: nothing answers
    std::this_thread::sleep_for(200ms);
    const std::uint64_t before = net::nowUs();
    session.stop();
    EXPECT_LT(net::nowUs() - before, 3'000'000u);
    std::lock_guard lock(mutex);
    ASSERT_FALSE(statuses.empty());
    // Without a route the connect fails at once instead of waiting.
    EXPECT_TRUE(statuses.back().state == SessionState::Idle ||
                statuses.back().error == SessionError::ConnectFailed);
}

TEST_F(Session, CaptureFailureIsReported) {
    FakeDisplay display;
    std::mutex mutex;
    std::condition_variable changed;
    std::optional<ed::host::SessionStatus> failed;
    ed::host::SessionOptions options;
    options.knownDisplayKey = [](const std::string&) { return std::optional<crypto::Key32>(displayKey().publicKey()); };
    options.openSource = [](const ed::host::StreamSettings&, std::string* err) {
        *err = "no screen";
        return std::unique_ptr<ed::host::IFrameSource>();
    };
    options.onStatus = [&](const ed::host::SessionStatus& s) {
        std::lock_guard lock(mutex);
        if (s.state == SessionState::Failed) failed = s;
        changed.notify_all();
    };
    HostSession session(options);
    session.start(display.endpoint(), self(), Host::settings());
    std::unique_lock lock(mutex);
    ASSERT_TRUE(changed.wait_for(lock, 5s, [&] { return failed.has_value(); }));
    EXPECT_EQ(failed->error, SessionError::CaptureFailed);
    EXPECT_EQ(failed->detail, "no screen");
}

// ---------------------------------------------------------------- pairing and authentication
ed::host::SessionStatus failureOf(FakeDisplay& display, Host& host, const ed::host::SessionAuth& auth = {}) {
    host.start(display.endpoint(), auth);
    const auto failed = host.waitFor(SessionState::Failed);
    EXPECT_TRUE(failed);
    EXPECT_TRUE(display.all<proto::StartStream>().empty());
    return failed.value_or(ed::host::SessionStatus{});
}

TEST_F(Session, PairsWithTheCode) {
    FakeDisplay display({.paired = false, .code = "123456"});
    Host host;
    host.known.reset();
    host.start(display.endpoint(), {.code = "123456", .expectedPeerId = {}});
    const auto streaming = host.waitFor(SessionState::Streaming);
    ASSERT_TRUE(streaming);
    EXPECT_TRUE(streaming->authenticated);
    EXPECT_TRUE(streaming->newlyPaired);
    EXPECT_TRUE(streaming->peerAutoConnect);
    ASSERT_TRUE(display.wait([&] { return display.frames_.size() >= 3; }));
    EXPECT_EQ(display.owner(), hostKey().publicKey());
    std::lock_guard lock(host.mutex);
    ASSERT_EQ(host.stored.size(), 1u);
    EXPECT_EQ(host.stored[0].id, "display-id");
    EXPECT_EQ(host.stored[0].identityKey, displayKey().publicKey());
}

TEST_F(Session, WrongCode) {
    FakeDisplay display({.paired = false, .code = "123456"});
    Host host;
    host.known.reset();
    EXPECT_EQ(failureOf(display, host, {.code = "000000", .expectedPeerId = {}}).error, SessionError::WrongCode);
    EXPECT_FALSE(display.owner());
    std::lock_guard lock(host.mutex);
    EXPECT_TRUE(host.stored.empty());
}

TEST_F(Session, Locked) {
    FakeDisplay display({.paired = false, .code = "123456", .locked = true});
    Host host;
    host.known.reset();
    EXPECT_EQ(failureOf(display, host, {.code = "123456", .expectedPeerId = {}}).error, SessionError::Locked);
}

TEST_F(Session, UnpairedDisplayNeedsTheCode) {
    FakeDisplay display({.paired = false, .code = "123456"});
    Host host;
    EXPECT_EQ(failureOf(display, host).error, SessionError::NotPaired);
}

TEST_F(Session, AnUnknownDisplayIsNotAccepted) {
    FakeDisplay display;  // thinks it knows this host
    Host host;
    host.known.reset();
    EXPECT_EQ(failureOf(display, host).error, SessionError::NotPaired);
}

TEST_F(Session, NotTheOwner) {
    FakeDisplay display({.owner = crypto::Key32{9}});
    Host host;
    EXPECT_EQ(failureOf(display, host).error, SessionError::NotOwner);
}

TEST_F(Session, ChangedKeyNeedsPairingAgain) {
    FakeDisplay display;
    Host host;
    host.known = crypto::Key32{7};
    EXPECT_EQ(failureOf(display, host).error, SessionError::KeyChanged);
}

TEST_F(Session, AnotherDeviceAtTheAddress) {
    FakeDisplay display;
    Host host;
    const auto status = failureOf(display, host, {.code = {}, .expectedPeerId = "someone-else"});
    EXPECT_EQ(status.error, SessionError::OtherDevice);
    EXPECT_EQ(status.peerId, "display-id");
}

// ---------------------------------------------------------------- encryption
// True when the payload of an encrypted packet shows nothing of the H.264 stream.
bool looksSealed(const std::vector<std::uint8_t>& packet) {
    const auto parsed = proto::parse(packet);
    if (!parsed.ok() || !parsed.header.encrypted() || parsed.header.headerLen != proto::kEncryptedHeaderSize)
        return false;
    const std::vector<std::uint8_t> payload(parsed.payload.begin(), parsed.payload.end());
    const std::vector<std::uint8_t> startCode{0, 0, 0, 1};
    return std::search(payload.begin(), payload.end(), startCode.begin(), startCode.end()) == payload.end();
}

TEST_F(Session, EncryptedMediaOpensOnlyWithTheSessionKey) {
    FakeDisplay display;
    Host host;
    auto settings = Host::settings();
    settings.encrypt = true;
    host.session.start(display.endpoint(), self(), settings);
    ASSERT_TRUE(host.waitFor(SessionState::Streaming));
    ASSERT_TRUE(display.wait([&] { return display.frames_.size() >= 10; }));
    const auto start = display.all<proto::StartStream>();
    ASSERT_EQ(start.size(), 1u);
    EXPECT_TRUE(start[0].encrypted);
    const auto frames = display.frames();  // reassembled with the display's key
    EXPECT_TRUE(frames[0].frame.keyframe);
    EXPECT_TRUE(hasNal(frames[0].frame.data, 7));
    const auto packets = display.datagrams();
    ASSERT_FALSE(packets.empty());
    for (const auto& p : packets) EXPECT_TRUE(looksSealed(p));
    // Another key opens nothing.
    auto wrong = display.mediaKey(start[0].sessionId + 1);
    auto cipher = net::AesGcm::create(wrong);
    proto::Reassembler other({.sessionId = start[0].sessionId, .cipher = cipher.get()});
    for (const auto& p : packets) other.push(p);
    EXPECT_EQ(other.stats().framesCompleted, 0u);
    EXPECT_GT(other.stats().authFailures, 0u);
}

TEST_F(Session, SwitchingEncryptionStartsANewStream) {
    FakeDisplay display;
    Host host;
    host.start(display.endpoint());
    ASSERT_TRUE(host.waitFor(SessionState::Streaming));
    ASSERT_TRUE(display.wait([&] { return display.frames_.size() >= 5; }));
    auto settings = Host::settings();
    for (const bool encrypt : {true, false}) {
        settings.encrypt = encrypt;
        const std::size_t starts = display.all<proto::StartStream>().size();
        const std::size_t count = display.frames().size();
        host.session.update(settings);
        ASSERT_TRUE(display.wait([&] { return display.allLocked<proto::StartStream>().size() > starts; }, 3000ms));
        const auto all = display.all<proto::StartStream>();
        EXPECT_EQ(all.back().encrypted, encrypt);
        for (std::size_t i = 0; i + 1 < all.size(); ++i) EXPECT_NE(all[i].sessionId, all.back().sessionId);
        ASSERT_TRUE(display.wait([&] { return display.frames_.size() >= count + 10; }, 4000ms));
    }
    std::lock_guard lock(host.mutex);
    for (const auto& s : host.statuses) EXPECT_NE(s.state, SessionState::Failed) << s.detail;
}

TEST_F(Session, TwoSessionsAtOnce) {
    FakeDisplay first, second;
    Host a, b;
    auto encrypted = Host::settings();
    encrypted.encrypt = true;
    a.start(first.endpoint());
    b.session.start(second.endpoint(), self(), encrypted);
    ASSERT_TRUE(a.waitFor(SessionState::Streaming));
    ASSERT_TRUE(b.waitFor(SessionState::Streaming));
    ASSERT_TRUE(first.wait([&] { return first.frames_.size() >= 30; }));
    ASSERT_TRUE(second.wait([&] { return second.frames_.size() >= 30; }));
    a.session.stop();
    const std::size_t count = second.frames().size();
    ASSERT_TRUE(second.wait([&] { return second.frames_.size() >= count + 10; }));
}

// The virtual screen came back under another name; meanwhile the capture was reported lost.
TEST_F(Session, RetargetsAndReportsALostOutput) {
    struct Losable final : ed::host::IFrameSource {
        SyntheticSource inner;
        std::shared_ptr<std::atomic<bool>> gone;
        bool start(const ed::host::OutputInfo& o, std::string* err) override { return inner.start(o, err); }
        std::optional<ed::host::CapturedFrame> acquire(int timeoutMs) override { return inner.acquire(timeoutMs); }
        ed::host::FrameDevice* device() override { return inner.device(); }
        bool lost() const override { return *gone; }
    };
    auto gone = std::make_shared<std::atomic<bool>>(false);
    std::mutex mutex;
    std::vector<std::wstring> opened;
    std::atomic<bool> there{false};  // whether the new output opens
    std::atomic<int> reports{0};
    FakeDisplay display;
    Host host;
    auto options = host.options(5000);
    options.prepareOutput = [] { return std::wstring(L"FIRST"); };
    options.onCaptureLost = [&] { ++reports; };
    options.openSource = [&](const ed::host::StreamSettings& s, std::string* err) {
        std::unique_ptr<ed::host::IFrameSource> result;
        if (s.output == L"SECOND" && !there) {
            *err = "not yet";
            return result;
        }
        auto source = std::make_unique<Losable>();
        source->gone = s.output == L"FIRST" ? gone : std::make_shared<std::atomic<bool>>(false);
        if (!source->start({}, err)) return result;
        std::lock_guard lock(mutex);
        opened.push_back(s.output);
        result = std::move(source);
        return result;
    };
    HostSession session(options);
    session.start(display.endpoint(), self(), Host::settings());
    ASSERT_TRUE(host.waitFor(SessionState::Streaming));
    ASSERT_TRUE(display.wait([&] { return display.frames_.size() >= 10; }));
    EXPECT_EQ(reports, 0);
    *gone = true;
    std::this_thread::sleep_for(700ms);
    EXPECT_EQ(reports, 0);
    std::this_thread::sleep_for(800ms);
    EXPECT_EQ(reports, 1);

    session.retarget(L"SECOND");
    std::size_t count = display.frames().size();
    ASSERT_TRUE(display.wait([&] { return display.frames_.size() >= count + 10; }));  // the old picture goes on
    there = true;
    count = display.frames().size();
    const auto keyframe = [&] {
        for (std::size_t i = count; i < display.frames_.size(); ++i)
            if (display.frames_[i].frame.keyframe) return true;
        return false;
    };
    ASSERT_TRUE(display.wait(keyframe, 3000ms));
    std::unique_lock lock(host.mutex);
    ASSERT_TRUE(host.changed.wait_for(lock, 2s, [&] { return host.statuses.back().output == L"SECOND"; }));
    EXPECT_EQ(host.statuses.back().state, SessionState::Streaming);
    lock.unlock();
    // The same output again: nothing is reopened, the stream goes on with an IDR.
    count = display.frames().size();
    session.retarget(L"SECOND");
    ASSERT_TRUE(display.wait(keyframe, 1000ms));
    std::lock_guard open(mutex);
    EXPECT_EQ(opened, (std::vector<std::wstring>{L"FIRST", L"SECOND"}));
}

TEST_F(Session, PreparedOutputThatDoesNotOpenFallsBackToThePrimaryOne) {
    FakeDisplay display;
    Host host;
    auto options = host.options(5000);
    options.prepareOutput = [] { return std::wstring(L"\\\\.\\DISPLAY99"); };
    options.openSource = [](const ed::host::StreamSettings& s, std::string* err) {
        if (!s.output.empty()) {
            *err = "not there";
            return std::unique_ptr<ed::host::IFrameSource>();
        }
        return openSynthetic(s, err);
    };
    HostSession session(options);
    session.start(display.endpoint(), self(), Host::settings());
    const auto streaming = host.waitFor(SessionState::Streaming);
    ASSERT_TRUE(streaming);
    EXPECT_TRUE(streaming->outputFallback);
    EXPECT_TRUE(streaming->output.empty());
}

}  // namespace
