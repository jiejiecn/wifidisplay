// SPDX-License-Identifier: GPL-3.0-only
// Endpoint, clock and local address selection.
#include <gtest/gtest.h>

#include "ed/net/clock.h"
#include "ed/net/endpoint.h"
#include "ed/net/local_addresses.h"

using namespace ed::net;

TEST(Endpoint, ParseAndFormat) {
    const auto e = Endpoint::parse("192.168.1.20:47800");
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(e->ip, 0xC0A80114u);
    EXPECT_EQ(e->port, 47800);
    EXPECT_EQ(e->toString(), "192.168.1.20:47800");
    EXPECT_EQ(Endpoint::parse("10.0.0.1")->port, 0);
    EXPECT_EQ(Endpoint::parse("10.0.0.1")->toString(), "10.0.0.1");
    EXPECT_EQ(Endpoint::parse("10.0.0.1", 47800)->port, 47800);
    EXPECT_EQ(Endpoint::parse("10.0.0.1:5", 47800)->port, 5);
}

TEST(Endpoint, RejectsBadText) {
    for (const char* bad : {"", "1.2.3", "1.2.3.4.5", "256.1.1.1", "1.2.3.4:", "1.2.3.4:0",
                            "1.2.3.4:65536", "01.2.3.4", " 1.2.3.4", "1.2.3.4 ", "host:80", "-1.2.3.4",
                            "1..2.3", "99999999999.1.1.1"})
        EXPECT_FALSE(Endpoint::parse(bad).has_value()) << bad;
}

TEST(Clock, Monotonic) {
    const auto a = nowUs();
    const auto b = nowUs();
    EXPECT_GE(b, a);
}

TEST(LocalAddresses, RankingRule) {
    using A = detail::AdapterAddress;
    const auto ip = [](const char* s) { return Endpoint::parse(s)->ip; };
    //            ip                 up    loopback gateway virtual metric
    const A lan{ip("192.168.1.5"), true, false, true, false, 25};
    const A wifi{ip("192.168.1.6"), true, false, true, false, 50};
    const A vpn{ip("10.8.0.2"), true, false, true, true, 5};
    const A hyperv{ip("172.20.0.1"), true, false, false, true, 1};
    const A isolated{ip("192.168.100.1"), true, false, false, false, 1};
    const A down{ip("192.168.2.2"), false, false, true, false, 1};
    const A loop{ip("127.0.0.1"), true, true, false, false, 1};
    const A linkLocal{ip("169.254.3.4"), true, false, false, false, 1};

    EXPECT_EQ(detail::rankAddresses({hyperv, loop, vpn, down, wifi, linkLocal, isolated, lan}),
              (std::vector<std::string>{"192.168.1.5", "192.168.1.6", "10.8.0.2", "192.168.100.1"}));
    // Without any gateway interface the virtual ones stay, after the physical ones.
    EXPECT_EQ(detail::rankAddresses({hyperv, isolated, loop}),
              (std::vector<std::string>{"192.168.100.1", "172.20.0.1"}));
}

TEST(LocalAddresses, SystemQueryReturnsUsableAddresses) {
    for (const auto& a : localIpv4Addresses()) {
        const auto e = Endpoint::parse(a);
        ASSERT_TRUE(e.has_value()) << a;
        EXPECT_NE(e->ip >> 24, 127u);
    }
}
