// SPDX-License-Identifier: GPL-3.0-only
#include "mdns_socket.h"
// winsock2.h must come first.
#include <iphlpapi.h>

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

namespace ed::net::detail {

// Every up, non-loopback IPv4 address.
std::vector<Interface> interfaces() {
    constexpr ULONG flags =
        GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    std::vector<std::uint64_t> buffer;  // 8 byte aligned storage
    ULONG size = 16 * 1024;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 4 && result == ERROR_BUFFER_OVERFLOW; ++i) {
        buffer.resize((size + 7) / 8);
        auto* first = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        result = GetAdaptersAddresses(AF_INET, flags, nullptr, first, &size);
    }
    std::vector<Interface> out;
    if (result != NO_ERROR) return out;
    for (auto* a = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(buffer.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            const sockaddr* sa = u->Address.lpSockaddr;
            if (!sa || sa->sa_family != AF_INET || u->DadState != IpDadStatePreferred) continue;
            const std::uint32_t ip =
                ntohl(reinterpret_cast<const sockaddr_in*>(sa)->sin_addr.s_addr);
            if (ip == 0 || (ip >> 24) == 127) continue;
            out.push_back({ip, u->OnLinkPrefixLength, a->IfIndex});
        }
    }
    return out;
}

bool Socket::open(std::uint16_t port, std::string& error) {
    close();
    s_.reset(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
    if (!s_.valid()) return fail(error, "socket");
    const DWORD on = 1, ttl = 255;
    // Windows' own dnscache is bound to 5353 too.
    if (port != 0 && !set(SOL_SOCKET, SO_REUSEADDR, on)) return fail(error, "SO_REUSEADDR");
    sockaddr_in local = detail::toSockaddr({0, port});
    if (bind(s_.get(), reinterpret_cast<const sockaddr*>(&local), sizeof local) != 0)
        return fail(error, port ? "bind to UDP 5353" : "bind");
    if (!set(IPPROTO_IP, IP_MULTICAST_TTL, ttl) || !set(IPPROTO_IP, IP_TTL, ttl) ||
        !set(IPPROTO_IP, IP_MULTICAST_LOOP, on) || !set(IPPROTO_IP, IP_PKTINFO, on))
        return fail(error, "setsockopt");
    BOOL reset = FALSE;
    DWORD bytes = 0;
    WSAIoctl(s_.get(), SIO_UDP_CONNRESET, &reset, sizeof reset, nullptr, 0, &bytes, nullptr,
             nullptr);
    GUID id = WSAID_WSARECVMSG;
    if (WSAIoctl(s_.get(), SIO_GET_EXTENSION_FUNCTION_POINTER, &id, sizeof id, &receive_,
                 sizeof receive_, &bytes, nullptr, nullptr) != 0)
        return fail(error, "WSARecvMsg lookup");
    if (WSAEventSelect(s_.get(), ready.get(), FD_READ) != 0)
        return fail(error, "WSAEventSelect");
    return true;
}

// False when nothing (more) is waiting.
bool Socket::receive(std::span<std::uint8_t> buffer, Datagram& out) {
    if (!s_.valid()) return false;
    sockaddr_in from{};
    WSABUF data{static_cast<ULONG>(buffer.size()), reinterpret_cast<char*>(buffer.data())};
    alignas(WSACMSGHDR) char control[256];
    WSAMSG msg{};
    msg.name = reinterpret_cast<sockaddr*>(&from);
    msg.namelen = sizeof from;
    msg.lpBuffers = &data;
    msg.dwBufferCount = 1;
    msg.Control = {sizeof control, control};
    DWORD received = 0;
    out = {};
    if (receive_(s_.get(), &msg, &received, nullptr, nullptr) != 0) {
        // An oversized datagram is consumed and reported as empty.
        return WSAGetLastError() == WSAEMSGSIZE;
    }
    out.size = received;
    out.from = detail::fromSockaddr(from);
    for (WSACMSGHDR* c = WSA_CMSG_FIRSTHDR(&msg); c; c = WSA_CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO)
            out.interfaceIndex =
                reinterpret_cast<const IN_PKTINFO*>(WSA_CMSG_DATA(c))->ipi_ifindex;
    }
    return true;
}

}  // namespace ed::net::detail
