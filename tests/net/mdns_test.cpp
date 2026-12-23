// SPDX-License-Identifier: GPL-3.0-only
// Responder and browser on this machine, over the real network interfaces and UDP 5353.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <random>
#include <string>
#include <thread>

#include "ed/net/local_addresses.h"
#include "ed/net/mdns.h"

namespace {

using namespace ed;
using Clock = std::chrono::steady_clock;

// The entry of our own device; others on the LAN are ignored.
class Watcher {
 public:
    explicit Watcher(std::string id) : id_(std::move(id)) {}

    void operator()(const std::vector<net::DiscoveredDevice>& devices) {
        std::lock_guard lock(mutex_);
        found_.reset();
        for (const auto& d : devices)
            if (d.info.id == id_) found_ = d;
        changed_.notify_all();
    }
    template <class Predicate>
    bool wait(std::chrono::milliseconds timeout, Predicate predicate) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] { return predicate(found_); });
    }
    std::optional<net::DiscoveredDevice> found() {
        std::lock_guard lock(mutex_);
        return found_;
    }

 private:
    std::string id_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::optional<net::DiscoveredDevice> found_;
};

long long msSince(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

TEST(Mdns, FindUpdateRemove) {
    if (net::localIpv4Addresses().empty()) GTEST_SKIP() << "no usable IPv4 interface";
    std::random_device random;
    char id[40];
    std::snprintf(id, sizeof id, "%08x-test-%08x", random(), random());
    discovery::ServiceInfo info;
    info.id = id;
    info.name = std::string("ed test ") + id;
    info.version = "test";
    info.protocol = 2;
    info.state = discovery::DeviceState::Pairing;
    info.port = 47801;

    net::MdnsResponder responder;
    net::MdnsBrowser browser;
    Watcher watcher(info.id);
    const auto start = Clock::now();
    responder.start(info);
    browser.start([&watcher](const std::vector<net::DiscoveredDevice>& d) { watcher(d); });
    browser.setActive(true);

    ASSERT_TRUE(watcher.wait(std::chrono::seconds(3), [](const auto& d) { return d.has_value(); }))
        << "responder: " << responder.lastError() << ", browser: " << browser.lastError();
    std::printf("found after %lld ms at %s\n", msSince(start),
                watcher.found()->endpoint.toString().c_str());
    EXPECT_TRUE(responder.announced());
    EXPECT_EQ(watcher.found()->info.name, info.name);
    EXPECT_EQ(watcher.found()->endpoint.port, info.port);
    const std::string address = net::Endpoint{watcher.found()->endpoint.ip, 0}.toString();
    EXPECT_NE(watcher.found()->endpoint.ip >> 24, 127u) << address;

    auto at = Clock::now();
    info.state = discovery::DeviceState::Busy;
    responder.update(info);
    ASSERT_TRUE(watcher.wait(std::chrono::seconds(7), [](const auto& d) {
        return d && d->info.state == discovery::DeviceState::Busy;
    }));
    std::printf("state change seen after %lld ms\n", msSince(at));

    at = Clock::now();
    responder.stop();
    ASSERT_TRUE(watcher.wait(std::chrono::seconds(17), [](const auto& d) { return !d; }));
    std::printf("removed after %lld ms\n", msSince(at));
    browser.stop();
}

TEST(Mdns, SameNameGetsANumber) {
    if (net::localIpv4Addresses().empty()) GTEST_SKIP() << "no usable IPv4 interface";
    std::random_device random;
    discovery::ServiceInfo first;
    first.name = "ed conflict " + std::to_string(random());
    first.id = std::to_string(random()) + "-a";
    first.port = 47802;
    discovery::ServiceInfo second = first;
    second.id = std::to_string(random()) + "-b";

    net::MdnsResponder a, b;
    a.start(first);
    for (int i = 0; i < 300 && !a.announced(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    ASSERT_TRUE(a.announced()) << a.lastError();
    b.start(second);
    for (int i = 0; i < 500 && !(b.announced() && b.instanceName() != first.name); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_EQ(b.instanceName(), first.name + " (2)");
    EXPECT_EQ(a.instanceName(), first.name);
}

TEST(Mdns, StartStopWithoutHang) {
    net::MdnsResponder responder;
    net::MdnsBrowser browser;
    responder.update({});
    responder.stop();
    browser.stop();
    discovery::ServiceInfo info;
    info.id = "quick";
    info.name = "quick";
    info.port = 1;
    const auto start = Clock::now();
    responder.start(info);
    browser.start(nullptr);
    browser.setActive(true);
    browser.setActive(false);
    responder.stop();
    browser.stop();
    EXPECT_LT(msSince(start), 2000);
}

}  // namespace
