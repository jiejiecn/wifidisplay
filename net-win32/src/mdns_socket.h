// SPDX-License-Identifier: GPL-3.0-only
// The socket and the interface list under mdns.cpp. open(), receive() and interfaces() are per platform:
// mdns_socket_win.cpp and net-macos/src/mdns_socket_mac.cpp.
#pragma once

#include "winsock.h"
#ifdef _WIN32
// winsock2.h must come first.
#include <mswsock.h>
#endif

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "ed/discovery/device_cache.h"
#include "ed/discovery/responder.h"

namespace ed::net::detail {

constexpr std::uint32_t kGroup = 0xE00000FB;  // 224.0.0.251

struct Interface {
    std::uint32_t address = 0;
    int prefixLength = 24;
    std::uint32_t index = 0;

    discovery::Subnet subnet() const { return {address, prefixLength}; }
    bool operator==(const Interface&) const = default;
};

// Every up, non-loopback IPv4 address.
std::vector<Interface> interfaces();

struct Datagram {
    std::size_t size = 0;
    Endpoint from;
    std::uint32_t interfaceIndex = 0;  // 0 if unknown
};

// Non-blocking UDP socket with multicast TTL 255; `ready` is signalled when data arrives.
class Socket {
 public:
    detail::Event ready{false};

    bool open(std::uint16_t port, std::string& error);
    void close() { s_.reset(); }
    bool valid() const { return s_.valid(); }

    bool join(std::uint32_t interfaceAddress) {
        ip_mreq request{};
        request.imr_multiaddr.s_addr = htonl(kGroup);
        request.imr_interface.s_addr = htonl(interfaceAddress);
        return set(IPPROTO_IP, IP_ADD_MEMBERSHIP, request);
    }
    bool send(const discovery::Message& message, Endpoint to) {
        const std::vector<std::uint8_t> data = discovery::encode(message);
        if (data.empty() || !s_.valid()) return false;
        const sockaddr_in address = detail::toSockaddr(to);
        return sendto(s_.get(), reinterpret_cast<const char*>(data.data()),
                      static_cast<int>(data.size()), 0, reinterpret_cast<const sockaddr*>(&address),
                      sizeof address) == static_cast<int>(data.size());
    }
    bool multicast(const discovery::Message& message, std::uint32_t interfaceAddress) {
        const DWORD value = htonl(interfaceAddress);
        return set(IPPROTO_IP, IP_MULTICAST_IF, value) && send(message, {kGroup, 5353});
    }
    // False when nothing (more) is waiting.
    bool receive(std::span<std::uint8_t> buffer, Datagram& out);

 private:
    template <class T>
    bool set(int level, int option, const T& value) {
        return setsockopt(s_.get(), level, option, reinterpret_cast<const char*>(&value),
                          sizeof value) == 0;
    }
    bool fail(std::string& error, const char* what) {
        error = errorText(what, WSAGetLastError());
        close();
        return false;
    }

    detail::SocketHandle s_;
#ifdef _WIN32
    LPFN_WSARECVMSG receive_ = nullptr;
#endif
};

}  // namespace ed::net::detail
