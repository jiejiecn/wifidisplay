// SPDX-License-Identifier: GPL-3.0-only
// Collects the records of mDNS responses into the list of devices (docs/03-protocol.md section 1),
// without sockets or clocks. ed::net::MdnsBrowser drives it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ed/discovery/service.h"

namespace ed::discovery {

inline constexpr std::uint64_t kDeviceExpiryUs = 15'000'000;

struct Subnet {
    std::uint32_t address = 0;  // one of our addresses, host byte order
    int prefixLength = 24;

    bool contains(std::uint32_t ip) const {
        if (prefixLength <= 0 || prefixLength > 32) return false;
        const std::uint32_t mask = ~std::uint32_t{0} << (32 - prefixLength);
        return (ip & mask) == (address & mask);
    }
    bool operator==(const Subnet&) const = default;
};

struct FoundDevice {
    ServiceInfo info;
    std::uint32_t address = 0;  // host byte order

    bool operator==(const FoundDevice&) const = default;
};

class DeviceCache {
 public:
    static constexpr std::size_t kMaxInstances = 64;  // bound against hostile senders

    // Takes in one response received from `source`. Records with TTL 0 remove their instance.
    void add(const Message& response, std::uint32_t source, std::uint64_t nowUs);
    void expire(std::uint64_t nowUs);
    // One entry per device id, sorted by id. An address in one of `local` is preferred, then one
    // that is not link-local; the address handed out last is kept while it stays as good.
    std::vector<FoundDevice> devices(const std::vector<Subnet>& local);
    // Questions for records that are still missing.
    std::vector<Question> missing() const;

 private:
    struct Address {
        std::uint32_t ip = 0;
        std::uint64_t seenUs = 0;
    };
    struct Instance {
        std::string label;
        ServiceInfo info;
        bool hasTxt = false;
        Name host;  // empty until SRV arrived
        std::vector<Address> addresses;
        std::uint64_t seenUs = 0;
        std::uint32_t chosen = 0;
    };

    Instance* find(const std::string& label);

    std::vector<Instance> instances_;
};

}  // namespace ed::discovery
