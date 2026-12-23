// SPDX-License-Identifier: GPL-3.0-only
// The selection rule of localIpv4Addresses() (ed/net/local_addresses.h), the same on every platform.
#include <algorithm>

#include "ed/net/endpoint.h"
#include "ed/net/local_addresses.h"

namespace ed::net {

namespace detail {

std::vector<std::string> rankAddresses(std::vector<AdapterAddress> addresses) {
    const auto unusable = [](const AdapterAddress& a) {
        const bool loopback = a.loopback || (a.ip >> 24) == 127;
        const bool linkLocal = (a.ip >> 16) == 0xA9FE;  // 169.254/16
        return !a.up || loopback || linkLocal || a.ip == 0;
    };
    std::erase_if(addresses, unusable);
    const bool anyGateway = std::any_of(addresses.begin(), addresses.end(),
                                        [](const AdapterAddress& a) { return a.gateway; });
    if (anyGateway)
        std::erase_if(addresses, [](const AdapterAddress& a) {
            return a.virtualAdapter && !a.gateway;
        });
    // Gateway before none, then physical before virtual, then the system's interface metric.
    std::stable_sort(addresses.begin(), addresses.end(),
                     [](const AdapterAddress& x, const AdapterAddress& y) {
                         if (x.gateway != y.gateway) return x.gateway;
                         if (x.virtualAdapter != y.virtualAdapter) return y.virtualAdapter;
                         return x.metric < y.metric;
                     });
    std::vector<std::string> out;
    for (const auto& a : addresses) {
        std::string text = Endpoint{a.ip, 0}.toString();
        if (std::find(out.begin(), out.end(), text) == out.end()) out.push_back(std::move(text));
    }
    return out;
}

}  // namespace detail

}  // namespace ed::net
