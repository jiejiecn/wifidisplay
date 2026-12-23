// SPDX-License-Identifier: GPL-3.0-only
// Handshake and sealed traffic over real ControlChannels on 127.0.0.1.
#ifdef _WIN32
#include <winsock2.h>
#else
#include "winsock.h"  // net-macos
#endif

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "ed/crypto/handshake.h"
#include "ed/crypto/sealer.h"
#include "ed/net/control_channel.h"
#include "ed/net/random.h"
#include "ed/proto/control_framing.h"

using namespace ed::net;
using namespace ed::proto;
using namespace ed::crypto;
using namespace std::chrono_literals;

namespace {

constexpr std::uint32_t kLoopback = 0x7F000001;

struct Side {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<ControlMessage> messages;
    std::string closed;
    bool ready = false;
    bool isClosed = false;

    void add(const ControlMessage& m) {
        std::lock_guard lock(mutex);
        messages.push_back(m);
        changed.notify_all();
    }
    void setReady() {
        std::lock_guard lock(mutex);
        ready = true;
        changed.notify_all();
    }
    ControlChannel::ClosedHandler onClosed() {
        return [this](std::string why) {
            std::lock_guard lock(mutex);
            closed = std::move(why);
            isClosed = true;
            changed.notify_all();
        };
    }
    template <class P>
    bool wait(P predicate) {
        std::unique_lock lock(mutex);
        return changed.wait_for(lock, 10s, predicate);
    }
};

Identity identityOf(std::uint8_t fill) {
    Key32 seed;
    seed.fill(fill);
    return Identity(seed);
}

struct Gate : PairingGate {
    Attempt takeAttempt() override { return {State::Open, "424242"}; }
    void succeeded() override {}
};

struct Link {
    ControlListener listener;
    std::unique_ptr<ControlChannel> host, display;
    Link() {
        EXPECT_TRUE(listener.listen(0));
        std::string error;
        host = ControlChannel::connect({kLoopback, listener.localPort()}, 2000, &error);
        EXPECT_TRUE(host) << error;
        display = listener.accept(2000);
        EXPECT_TRUE(display);
    }
};

}  // namespace

TEST(SecureChannel, PairAuthenticateAndSealedTrafficBothWays) {
    std::optional<Key32> owner, stored;
    Gate gate;
    Side h, d;
    HostHandshakeConfig hostConfig{{"host-id", "pc", "1", identityOf(1)}, randomBytes, "424242",
                                   [&](const std::string&) { return stored; },
                                   [&](const PeerInfo& p) {
                                       stored = p.identityKey;
                                       return true;
                                   }};
    DisplayHandshakeConfig displayConfig{{"display-id", "tv", "1", identityOf(2)}, randomBytes};
    displayConfig.gate = &gate;
    displayConfig.ownerKey = [&] { return owner; };
    displayConfig.storeOwner = [&](const PeerInfo& p) {
        owner = p.identityKey;
        return true;
    };
    HostHandshake hostShake(std::move(hostConfig));
    DisplayHandshake displayShake(std::move(displayConfig));
    Link link;
    ASSERT_TRUE(link.host && link.display);

    bool displayDone = false, hostDone = false;  // each used on one receive thread only
    link.display->start(
        ControlChannel::RawMessageHandler(
            [&](std::span<const std::uint8_t> body, const ControlMessage& m) {
                if (displayDone) return d.add(m);
                const auto step = displayShake.receive(body, m);
                const bool ok = step.done && displayShake.result().ok();
                if (ok) {
                    link.display->secureReceive(displayShake.result().keys.controlRecv);
                    EXPECT_TRUE(link.display->sendBodyAndSecure(
                        step.send.at(0), displayShake.result().keys.controlSend));
                    // Sealed, and possibly in the same segment as AuthResult.
                    EXPECT_TRUE(link.display->send(Ping{1}));
                    displayDone = true;
                    d.setReady();
                } else {
                    for (const auto& b : step.send) link.display->sendBody(b);
                }
            }),
        d.onClosed());
    link.host->start(ControlChannel::RawMessageHandler(
                         [&](std::span<const std::uint8_t> body, const ControlMessage& m) {
                             if (hostDone) return h.add(m);
                             const auto step = hostShake.receive(body, m);
                             for (const auto& b : step.send) link.host->sendBody(b);
                             if (step.done && hostShake.result().ok()) {
                                 link.host->secureReceive(hostShake.result().keys.controlRecv);
                                 link.host->secureSend(hostShake.result().keys.controlSend);
                                 hostDone = true;
                                 h.setReady();
                             }
                         }),
                     h.onClosed());
    for (const auto& body : hostShake.start().send) ASSERT_TRUE(link.host->sendBody(body));
    ASSERT_TRUE(h.wait([&] { return h.ready; })) << h.closed << " " << hostShake.result().detail;
    ASSERT_TRUE(d.wait([&] { return d.ready; }));

    constexpr int kPerThread = 500;
    std::vector<std::thread> threads;
    for (ControlChannel* channel : {link.host.get(), link.display.get()})
        for (std::uint32_t t = 0; t < 2; ++t)
            threads.emplace_back([channel, t] {
                for (int i = 0; i < kPerThread; ++i)
                    ASSERT_TRUE(channel->send(KeyframeRequest{t * 1000 + i}));
            });
    for (auto& t : threads) t.join();
    ASSERT_TRUE(d.wait([&] { return d.messages.size() >= 2 * kPerThread; })) << d.closed;
    ASSERT_TRUE(h.wait([&] { return h.messages.size() >= 2 * kPerThread + 1; })) << h.closed;
    EXPECT_TRUE(h.messages[0] == ControlMessage{Ping{1}});
    // Each thread's messages arrive complete and in order.
    for (Side* side : {&h, &d}) {
        std::uint32_t next[2] = {0, 1000};
        for (const auto& m : side->messages) {
            const auto* k = std::get_if<KeyframeRequest>(&m);
            if (!k) continue;
            const int t = k->sessionId >= 1000 ? 1 : 0;
            ASSERT_EQ(k->sessionId, next[t]++);
        }
        EXPECT_EQ(next[0], static_cast<std::uint32_t>(kPerThread));
        EXPECT_EQ(next[1], 1000u + kPerThread);
    }
    link.host->close();
    link.display->close();
}

namespace {

// A plain socket, to control exactly which bytes arrive together.
struct RawPeer {
    ControlListener listener;
    std::unique_ptr<ControlChannel> server;
    SOCKET s = INVALID_SOCKET;
    RawPeer() {
        EXPECT_TRUE(listener.listen(0));
        s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(kLoopback);
        a.sin_port = htons(listener.localPort());
        EXPECT_EQ(connect(s, reinterpret_cast<const sockaddr*>(&a), sizeof a), 0);
        server = listener.accept(2000);
        EXPECT_TRUE(server);
    }
    ~RawPeer() { closesocket(s); }
    void write(const std::vector<std::uint8_t>& data) {
        EXPECT_EQ(::send(s, reinterpret_cast<const char*>(data.data()),
                         static_cast<int>(data.size()), 0),
                  static_cast<int>(data.size()));
    }
};

void append(std::vector<std::uint8_t>& out, std::span<const std::uint8_t> body) {
    const auto frame = *encodeFrame(body);
    out.insert(out.end(), frame.begin(), frame.end());
}

}  // namespace

TEST(SecureChannel, KeySwitchesAtTheFrameBoundaryAndBadFramesClose) {
    Key32 key;
    key.fill(5);
    RawPeer raw;
    ASSERT_TRUE(raw.server);
    Side side;
    raw.server->start(
        [&](const ControlMessage& m) {
            if (m == ControlMessage{Ping{1}}) raw.server->secureReceive(key);
            side.add(m);
        },
        side.onClosed());
    Sealer sealer(key);
    std::vector<std::uint8_t> wire;
    append(wire, encodeMessage(Ping{1}));
    append(wire, sealer.seal(encodeMessage(Ping{2})));
    append(wire, sealer.seal(encodeMessage(Ping{3})));
    raw.write(wire);  // one segment
    ASSERT_TRUE(side.wait([&] { return side.messages.size() >= 3; })) << side.closed;
    EXPECT_TRUE(side.messages[2] == ControlMessage{Ping{3}});

    std::vector<std::uint8_t> plain;
    append(plain, encodeMessage(Ping{4}));  // no longer acceptable
    raw.write(plain);
    ASSERT_TRUE(side.wait([&] { return side.isClosed; }));
    EXPECT_EQ(side.closed, "protocol error: decryption failed");
    EXPECT_EQ(side.messages.size(), 3u);
}

TEST(SecureChannel, TagCountsAgainstTheFrameLimit) {
    Key32 key;
    key.fill(6);
    Link link;
    ASSERT_TRUE(link.host);
    const std::vector<std::uint8_t> big(65536 - 15, 0);
    EXPECT_TRUE(link.host->sendBody(std::vector<std::uint8_t>(65536 - 15, 0)));
    link.host->secureSend(key);
    EXPECT_FALSE(link.host->sendBody(big));
    EXPECT_TRUE(link.host->send(Ping{1}));
}
