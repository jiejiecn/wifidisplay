// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ed::net {

// IPv4 addresses a peer on the LAN can use, best first: interfaces with a default gateway come
// first; loopback, link-local and down interfaces are left out, and so are virtual ones without a
// gateway whenever some interface has a gateway.
std::vector<std::string> localIpv4Addresses();

namespace detail {

struct AdapterAddress {
    std::uint32_t ip = 0;  // host byte order
    bool up = false;
    bool loopback = false;
    bool gateway = false;  // the interface has an IPv4 default gateway
    bool virtualAdapter = false;
    std::uint32_t metric = 0;
};

// The selection rule of localIpv4Addresses(), separated from the system query for testing.
std::vector<std::string> rankAddresses(std::vector<AdapterAddress> addresses);

}  // namespace detail
}  // namespace ed::net
