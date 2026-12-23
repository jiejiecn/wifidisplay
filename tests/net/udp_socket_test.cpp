// SPDX-License-Identifier: GPL-3.0-only
#include "ed/net/udp_socket.h"

#include <gtest/gtest.h>

#include <chrono>
#include <thread>
#include <vector>

using namespace ed::net;

namespace {
constexpr std::uint32_t kLoopback = 0x7F000001;
}

TEST(UdpSocket, RoundTrip) {
    UdpSocket rx, tx;
    ASSERT_TRUE(rx.bind(0));
    ASSERT_NE(rx.localPort(), 0);
    ASSERT_TRUE(tx.connect({kLoopback, rx.localPort()}));
    const std::vector<std::uint8_t> sent = {1, 2, 3, 4, 5};
    ASSERT_TRUE(tx.send(sent));
    std::vector<std::uint8_t> buffer(2048);
    Endpoint from;
    const int n = rx.recv(buffer, 2000, &from);
    ASSERT_EQ(n, 5);
    buffer.resize(5);
    EXPECT_EQ(buffer, sent);
    EXPECT_EQ(from.ip, kLoopback);
    EXPECT_EQ(from.port, tx.localPort());
}

TEST(UdpSocket, TimeoutAndOversizeDrop) {
    UdpSocket rx, tx;
    ASSERT_TRUE(rx.bind(0));
    std::vector<std::uint8_t> small(16);
    EXPECT_EQ(rx.recv(small, 30), UdpSocket::kTimeout);
    ASSERT_TRUE(tx.connect({kLoopback, rx.localPort()}));
    ASSERT_TRUE(tx.send(std::vector<std::uint8_t>(100, 7)));  // does not fit: dropped
    ASSERT_TRUE(tx.send(std::vector<std::uint8_t>(3, 9)));
    EXPECT_EQ(rx.recv(small, 2000), 3);
}

TEST(UdpSocket, PortUnreachableDoesNotBreakTheSocket) {
    UdpSocket tx, gone;
    ASSERT_TRUE(gone.bind(0));
    const auto port = gone.localPort();
    gone.close();
    ASSERT_TRUE(tx.connect({kLoopback, port}));
    const std::vector<std::uint8_t> data(10);
    EXPECT_TRUE(tx.send(data));
    std::vector<std::uint8_t> buffer(64);
    EXPECT_EQ(tx.recv(buffer, 50), UdpSocket::kTimeout);
    EXPECT_TRUE(tx.send(data));
}

TEST(UdpSocket, CloseUnblocksRecv) {
    UdpSocket rx;
    ASSERT_TRUE(rx.bind(0));
    int result = 0;
    std::thread reader([&] {
        std::vector<std::uint8_t> buffer(64);
        result = rx.recv(buffer, -1);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    rx.close();
    reader.join();
    EXPECT_EQ(result, UdpSocket::kClosed);
    std::vector<std::uint8_t> buffer(64);
    EXPECT_EQ(rx.recv(buffer, 0), UdpSocket::kClosed);
    EXPECT_EQ(rx.localPort(), 0);
    rx.close();  // idempotent
}
