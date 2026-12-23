// SPDX-License-Identifier: GPL-3.0-only
// UDP socket for the media channel (4 MB socket buffers, ICMP port unreachable ignored).
#pragma once

#include <cstdint>
#include <memory>
#include <span>

#include "ed/net/endpoint.h"

namespace ed::net {

class UdpSocket {
 public:
    static constexpr int kTimeout = -1;  // recv: nothing arrived in time
    static constexpr int kClosed = -2;   // recv: closed, not open, or a socket error

    UdpSocket();
    ~UdpSocket();
    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;

    // Opens the socket if needed and binds to all interfaces; 0 picks an ephemeral port.
    bool bind(std::uint16_t port);
    // Opens the socket if needed and sets the destination of send().
    bool connect(Endpoint remote);
    // Sends one datagram to the connected endpoint. May be used while another thread is in recv().
    bool send(std::span<const std::uint8_t> datagram);
    // Waits up to timeoutMs (< 0: forever) for one datagram and returns its size, kTimeout or
    // kClosed. Datagrams larger than `buffer` are dropped.
    int recv(std::span<std::uint8_t> buffer, int timeoutMs, Endpoint* from = nullptr);
    // Safe from any thread; makes a blocked recv() return kClosed.
    void close();
    // Bound port, 0 when not open.
    std::uint16_t localPort() const;

 private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ed::net
