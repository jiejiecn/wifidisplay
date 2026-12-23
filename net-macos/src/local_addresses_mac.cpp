// SPDX-License-Identifier: GPL-3.0-only
#include <ifaddrs.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/in.h>
#include <sys/sysctl.h>
#include <sys/types.h>

#include <algorithm>
#include <cstring>
#include <string_view>
#include <vector>

#include "ed/net/local_addresses.h"

namespace ed::net {
namespace {

// Indexes of the interfaces with an IPv4 default route, the primary one first.
std::vector<unsigned> gatewayInterfaces() {
    int name[6] = {CTL_NET, PF_ROUTE, 0, AF_INET, NET_RT_FLAGS, RTF_GATEWAY};
    std::size_t size = 0;
    std::vector<char> buffer;
    std::vector<unsigned> out;
    if (sysctl(name, 6, nullptr, &size, nullptr, 0) != 0 || size == 0) return out;
    buffer.resize(size + 4096);  // routes may be added between the calls
    size = buffer.size();
    if (sysctl(name, 6, buffer.data(), &size, nullptr, 0) != 0) return out;
    for (std::size_t at = 0; at + sizeof(rt_msghdr) <= size;) {
        rt_msghdr header;
        std::memcpy(&header, buffer.data() + at, sizeof header);
        if (header.rtm_msglen == 0) break;
        // The destination follows the header; a default route's is 0.0.0.0.
        if ((header.rtm_addrs & RTA_DST) && at + sizeof header + sizeof(sockaddr_in) <= size) {
            sockaddr_in destination;
            std::memcpy(&destination, buffer.data() + at + sizeof header, sizeof destination);
            if (destination.sin_family == AF_INET && destination.sin_addr.s_addr == 0) {
                // Unscoped routes are the primary ones.
                if (header.rtm_flags & RTF_IFSCOPE)
                    out.push_back(header.rtm_index);
                else
                    out.insert(out.begin(), header.rtm_index);
            }
        }
        at += header.rtm_msglen;
    }
    return out;
}

}  // namespace

std::vector<std::string> localIpv4Addresses() {
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return {};
    const std::vector<unsigned> gateways = gatewayInterfaces();
    std::vector<detail::AdapterAddress> found;
    for (const ifaddrs* a = list; a; a = a->ifa_next) {
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
        const unsigned index = if_nametoindex(a->ifa_name);
        const auto gateway = std::find(gateways.begin(), gateways.end(), index);
        detail::AdapterAddress e;
        e.ip = ntohl(reinterpret_cast<const sockaddr_in*>(a->ifa_addr)->sin_addr.s_addr);
        e.up = (a->ifa_flags & IFF_UP) && (a->ifa_flags & IFF_RUNNING);
        e.loopback = (a->ifa_flags & IFF_LOOPBACK) != 0;
        e.gateway = gateway != gateways.end();
        // Ethernet and Wi-Fi are en*; utun, bridge, vmnet, feth and the like are not.
        e.virtualAdapter = !std::string_view(a->ifa_name).starts_with("en");
        e.metric = static_cast<std::uint32_t>(e.gateway ? gateway - gateways.begin() : 1000 + index);
        found.push_back(e);
    }
    freeifaddrs(list);
    return detail::rankAddresses(std::move(found));
}

}  // namespace ed::net
