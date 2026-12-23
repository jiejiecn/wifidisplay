// SPDX-License-Identifier: GPL-3.0-only
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/uio.h>

#include <bit>
#include <cstring>

#include "../../net-win32/src/mdns_socket.h"

namespace ed::net::detail {

std::vector<Interface> interfaces() {
    std::vector<Interface> out;
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return out;
    for (const ifaddrs* a = list; a; a = a->ifa_next) {
        // Without IFF_MULTICAST (some tunnels) the group cannot be joined.
        constexpr unsigned kWanted = IFF_UP | IFF_RUNNING | IFF_MULTICAST;
        if ((a->ifa_flags & kWanted) != kWanted || (a->ifa_flags & IFF_LOOPBACK)) continue;
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || !a->ifa_netmask) continue;
        const std::uint32_t ip = ntohl(reinterpret_cast<const sockaddr_in*>(a->ifa_addr)->sin_addr.s_addr);
        if (ip == 0 || (ip >> 24) == 127) continue;
        const std::uint32_t mask =
            ntohl(reinterpret_cast<const sockaddr_in*>(a->ifa_netmask)->sin_addr.s_addr);
        out.push_back({ip, std::popcount(mask), if_nametoindex(a->ifa_name)});
    }
    freeifaddrs(list);
    return out;
}

bool Socket::open(std::uint16_t port, std::string& error) {
    close();
    s_.reset(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
    if (!s_.valid()) return fail(error, "socket");
    const int on = 1, ttl = 255;
    // mDNSResponder is bound to 5353 too.
    if (port != 0 && (!set(SOL_SOCKET, SO_REUSEADDR, on) || !set(SOL_SOCKET, SO_REUSEPORT, on)))
        return fail(error, "SO_REUSEPORT");
    const sockaddr_in local = toSockaddr({0, port});
    if (bind(s_.get(), reinterpret_cast<const sockaddr*>(&local), sizeof local) != 0)
        return fail(error, port ? "bind to UDP 5353" : "bind");
    if (!set(IPPROTO_IP, IP_MULTICAST_TTL, ttl) || !set(IPPROTO_IP, IP_TTL, ttl) ||
        !set(IPPROTO_IP, IP_MULTICAST_LOOP, on) || !set(IPPROTO_IP, IP_PKTINFO, on))
        return fail(error, "setsockopt");
    if (WSAEventSelect(s_.get(), ready.get(), FD_READ) != 0) return fail(error, "WSAEventSelect");
    return true;
}

bool Socket::receive(std::span<std::uint8_t> buffer, Datagram& out) {
    if (!s_.valid()) return false;
    sockaddr_in from{};
    iovec data{buffer.data(), buffer.size()};
    alignas(cmsghdr) char control[256];
    msghdr message{};
    message.msg_name = &from;
    message.msg_namelen = sizeof from;
    message.msg_iov = &data;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof control;
    out = {};
    const ssize_t received = recvmsg(s_.get(), &message, 0);
    if (received < 0) return false;
    // An oversized datagram is consumed and reported as empty.
    if (message.msg_flags & MSG_TRUNC) return true;
    out.size = static_cast<std::size_t>(received);
    out.from = fromSockaddr(from);
    for (cmsghdr* c = CMSG_FIRSTHDR(&message); c; c = CMSG_NXTHDR(&message, c)) {
        if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO) {
            in_pktinfo info{};
            std::memcpy(&info, CMSG_DATA(c), sizeof info);
            out.interfaceIndex = info.ipi_ifindex;
        }
    }
    return true;
}

}  // namespace ed::net::detail
