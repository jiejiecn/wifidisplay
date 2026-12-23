// SPDX-License-Identifier: GPL-3.0-only
#include "ed/net/control_channel.h"

#ifdef _WIN32
#include <winsock2.h>
#else
#include "winsock.h"  // net-macos
#endif

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "ed/proto/control_framing.h"

using namespace ed::net;
using namespace ed::proto;
using namespace std::chrono_literals;

namespace {

constexpr std::uint32_t kLoopback = 0x7F000001;

// Collects what the channel's receive thread reports.
struct Recorder {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<ControlMessage> messages;
    std::vector<std::string> closes;

    void start(ControlChannel& c) {
        c.start(
            [this](const ControlMessage& m) {
                std::lock_guard lock(mutex);
                messages.push_back(m);
                changed.notify_all();
            },
            [this](std::string why) {
                std::lock_guard lock(mutex);
                closes.push_back(std::move(why));
                changed.notify_all();
            });
    }
    bool waitMessages(std::size_t n) {
        std::unique_lock lock(mutex);
        return changed.wait_for(lock, 3s, [&] { return messages.size() >= n; });
    }
    std::string waitClosed() {
        std::unique_lock lock(mutex);
        if (!changed.wait_for(lock, 3s, [&] { return !closes.empty(); })) return "(still open)";
        return closes.front();
    }
};

struct Pair {
    ControlListener listener;
    std::unique_ptr<ControlChannel> client, server;

    explicit Pair(ChannelOptions options = {}) {
        EXPECT_TRUE(listener.listen(0));
        std::string error;
        client = ControlChannel::connect({kLoopback, listener.localPort()}, 2000, &error, options);
        EXPECT_TRUE(client) << error;
        server = listener.accept(2000, options);
        EXPECT_TRUE(server);
    }
};

// A plain blocking socket, to control exactly how the bytes are split into segments.
struct RawClient {
    ControlListener listener;
    std::unique_ptr<ControlChannel> server;
    SOCKET s = INVALID_SOCKET;

    explicit RawClient(ChannelOptions options = {}) {
        EXPECT_TRUE(listener.listen(0));  // also initialises Winsock
        s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(kLoopback);
        a.sin_port = htons(listener.localPort());
        EXPECT_EQ(connect(s, reinterpret_cast<const sockaddr*>(&a), sizeof a), 0);
        server = listener.accept(2000, options);
        EXPECT_TRUE(server);
    }
    ~RawClient() { closesocket(s); }
    void write(const std::uint8_t* data, std::size_t n) {
        EXPECT_EQ(::send(s, reinterpret_cast<const char*>(data), static_cast<int>(n), 0),
                  static_cast<int>(n));
    }
};

std::vector<std::uint8_t> frameOf(const ControlMessage& m) { return *encodeFrame(encodeMessage(m)); }

}  // namespace

TEST(ControlChannel, MessagesBothWays) {
    Pair p;
    ASSERT_TRUE(p.client && p.server);
    EXPECT_EQ(p.client->peer().port, p.listener.localPort());
    EXPECT_EQ(p.server->peer().ip, kLoopback);
    Recorder c, s;
    c.start(*p.client);
    s.start(*p.server);
    ASSERT_TRUE(p.client->send(Hello{1, "id", "name", "1.0"}));
    ASSERT_TRUE(p.server->send(Pong{1, 2}));
    ASSERT_TRUE(s.waitMessages(1));
    ASSERT_TRUE(c.waitMessages(1));
    EXPECT_TRUE(s.messages[0] == (ControlMessage{Hello{1, "id", "name", "1.0"}}));
    EXPECT_TRUE(c.messages[0] == (ControlMessage{Pong{1, 2}}));
}

TEST(ControlChannel, ConcurrentSendsStayFramed) {
    Pair p;
    ASSERT_TRUE(p.client && p.server);
    Recorder s;
    s.start(*p.server);
    constexpr int kPerThread = 200;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&] {
            for (int i = 0; i < kPerThread; ++i)
                EXPECT_TRUE(p.client->send(Bye{std::string(1000, 'x')}));
        });
    for (auto& t : threads) t.join();
    ASSERT_TRUE(s.waitMessages(4 * kPerThread));
    for (const auto& m : s.messages)
        ASSERT_TRUE(m == ControlMessage{Bye{std::string(1000, 'x')}});
}

TEST(ControlChannel, FragmentedAndCombinedFrames) {
    RawClient raw;
    ASSERT_TRUE(raw.server);
    Recorder s;
    s.start(*raw.server);
    const auto one = frameOf(KeyframeRequest{1});
    for (const auto byte : one) {
        raw.write(&byte, 1);
        std::this_thread::sleep_for(2ms);
    }
    ASSERT_TRUE(s.waitMessages(1));
    // Three frames in one write, the middle one holding no known message.
    auto many = frameOf(Ping{2});
    const std::vector<std::uint8_t> unknown = {2, 0, 0, 0, 0x52, 0x00};  // field 10, reserved
    many.insert(many.end(), unknown.begin(), unknown.end());
    const auto last = frameOf(Ping{3});
    many.insert(many.end(), last.begin(), last.end());
    raw.write(many.data(), many.size());
    ASSERT_TRUE(s.waitMessages(3));
    EXPECT_TRUE(s.messages[1] == ControlMessage{Ping{2}});
    EXPECT_TRUE(s.messages[2] == ControlMessage{Ping{3}});
}

TEST(ControlChannel, OversizeFrameCloses) {
    RawClient raw;
    ASSERT_TRUE(raw.server);
    Recorder s;
    s.start(*raw.server);
    const std::uint8_t header[4] = {0x01, 0x00, 0x01, 0x00};  // 65537
    raw.write(header, sizeof header);
    EXPECT_EQ(s.waitClosed(), "protocol error: bad frame length");
    EXPECT_FALSE(raw.server->send(Ping{1}));
}

TEST(ControlChannel, TooLargeMessageIsNotSent) {
    Pair p;
    ASSERT_TRUE(p.client);
    EXPECT_FALSE(p.client->send(Bye{std::string(70000, 'x')}));
    EXPECT_TRUE(p.client->send(Bye{"ok"}));
}

TEST(ControlChannel, CloseNotifiesBothSidesOnce) {
    Pair p;
    ASSERT_TRUE(p.client && p.server);
    Recorder c, s;
    c.start(*p.client);
    s.start(*p.server);
    ASSERT_TRUE(p.client->send(Bye{"last words"}));
    p.client->close();
    p.client->close();
    EXPECT_FALSE(p.client->send(Ping{1}));
    EXPECT_EQ(c.waitClosed(), "closed locally");
    EXPECT_EQ(s.waitClosed(), "closed by peer");
    EXPECT_EQ(s.messages.size(), 1u);
    p.client.reset();
    p.server.reset();
    EXPECT_EQ(c.closes.size(), 1u);
    EXPECT_EQ(s.closes.size(), 1u);
}

TEST(ControlChannel, CloseBeforeStartStillReportsOnce) {
    Pair p;
    ASSERT_TRUE(p.client);
    p.client->close();
    Recorder c;
    c.start(*p.client);
    EXPECT_EQ(c.waitClosed(), "closed locally");
    p.client.reset();
    EXPECT_EQ(c.closes.size(), 1u);
}

TEST(ControlChannel, CloseFromCallback) {
    Pair p;
    ASSERT_TRUE(p.client && p.server);
    Recorder c;
    c.start(*p.client);
    std::atomic<int> messages{0}, closes{0};
    ControlChannel* server = p.server.get();
    server->start(
        [&](const ControlMessage&) {
            ++messages;
            server->close();
            server->close();
        },
        [&](std::string) {
            ++closes;
            server->close();
        });
    ASSERT_TRUE(p.client->send(Ping{1}));
    ASSERT_TRUE(p.client->send(Ping{2}));
    EXPECT_EQ(c.waitClosed(), "closed by peer");
    p.server.reset();
    EXPECT_EQ(messages.load(), 1);
    EXPECT_EQ(closes.load(), 1);
}

TEST(ControlChannel, DestroyFromCallback) {
    Pair p;
    ASSERT_TRUE(p.client && p.server);
    std::mutex mutex;
    std::condition_variable changed;
    bool closed = false;
    p.server->start([&](const ControlMessage&) { p.server.reset(); },
                    [&](std::string) {
                        std::lock_guard lock(mutex);
                        closed = true;
                        changed.notify_all();
                    });
    ASSERT_TRUE(p.client->send(Ping{1}));
    std::unique_lock lock(mutex);
    EXPECT_TRUE(changed.wait_for(lock, 3s, [&] { return closed; }));
}

TEST(ControlChannel, ThrowingHandlerClosesTheChannel) {
    Pair p;
    ASSERT_TRUE(p.client && p.server);
    Recorder c;
    c.start(*p.client);
    p.server->start([](const ControlMessage&) { throw 1; }, [](std::string) { throw 2; });
    ASSERT_TRUE(p.client->send(Ping{1}));
    EXPECT_EQ(c.waitClosed(), "closed by peer");
}

TEST(ControlChannel, IdleTimeout) {
    ChannelOptions options;
    options.idleTimeoutMs = 300;
    Pair p(options);
    ASSERT_TRUE(p.client && p.server);
    Recorder s;
    s.start(*p.server);
    // Traffic keeps it open beyond the timeout ...
    for (int i = 0; i < 6; ++i) {
        ASSERT_TRUE(p.client->send(Ping{1}));
        std::this_thread::sleep_for(100ms);
    }
    {
        std::lock_guard lock(s.mutex);
        EXPECT_TRUE(s.closes.empty());
    }
    // ... and silence closes it.
    EXPECT_EQ(s.waitClosed(), "idle timeout");
}

TEST(ControlChannel, ConnectRefused) {
    std::uint16_t port = 0;
    {
        ControlListener l;
        ASSERT_TRUE(l.listen(0));
        port = l.localPort();
    }
    std::string error;
    EXPECT_FALSE(ControlChannel::connect({kLoopback, port}, 300, &error));
    EXPECT_FALSE(error.empty());
}

TEST(ControlChannel, ConnectTimeout) {
    ControlListener init;
    ASSERT_TRUE(init.listen(0));
    std::string error;
    const auto begin = std::chrono::steady_clock::now();
    // TEST-NET-1 (RFC 5737) is never routed to a real host: times out or is unreachable.
    EXPECT_FALSE(ControlChannel::connect({0xC0000201, 9}, 300, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_LT(std::chrono::steady_clock::now() - begin, 2s);
}

TEST(ControlListener, AcceptTimeoutAndCloseUnblocks) {
    ControlListener l;
    ASSERT_TRUE(l.listen(0));
    EXPECT_FALSE(l.accept(30));
    std::thread closer([&] {
        std::this_thread::sleep_for(50ms);
        l.close();
    });
    EXPECT_FALSE(l.accept(-1));
    closer.join();
    EXPECT_EQ(l.localPort(), 0);
    l.close();
}

TEST(ControlListener, PortIsExclusive) {
    ControlListener a, b;
    ASSERT_TRUE(a.listen(0));
    EXPECT_FALSE(b.listen(a.localPort()));
}
