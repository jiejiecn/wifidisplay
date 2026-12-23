// SPDX-License-Identifier: GPL-3.0-only
// Internal Winsock helpers of ed_net.
#pragma once

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
// By path: a plain "winsock.h" would find this file again.
#include "../../net-macos/src/winsock.h"
#endif

#include <atomic>
#include <cstdint>
#include <string>

#include "ed/net/endpoint.h"

namespace ed::net::detail {

// WSAStartup once per process (WSACleanup at exit). False if Winsock 2.2 is unavailable.
bool ensureWinsock();

sockaddr_in toSockaddr(const Endpoint& e);
Endpoint fromSockaddr(const sockaddr_in& a);
std::uint16_t localPortOf(SOCKET s);
std::string errorText(const char* what, int code);

class SocketHandle {
 public:
    SocketHandle() = default;
    explicit SocketHandle(SOCKET s) : s_(s) {}
    SocketHandle(const SocketHandle&) = delete;
    SocketHandle& operator=(const SocketHandle&) = delete;
    ~SocketHandle() { reset(); }

    void reset(SOCKET s = INVALID_SOCKET) {
        if (s_ != INVALID_SOCKET) closesocket(s_);
        s_ = s;
    }
    SOCKET release() {
        const SOCKET s = s_;
        s_ = INVALID_SOCKET;
        return s;
    }
    SOCKET get() const { return s_; }
    bool valid() const { return s_ != INVALID_SOCKET; }

 private:
    SOCKET s_ = INVALID_SOCKET;
};

// Manual or auto reset Win32 event, usable with WSAEventSelect.
class Event {
 public:
    explicit Event(bool manualReset) : h_(CreateEventW(nullptr, manualReset, FALSE, nullptr)) {}
    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;
    ~Event() {
        if (h_) CloseHandle(h_);
    }
    HANDLE get() const { return h_; }
    void set() { SetEvent(h_); }
    void reset() { ResetEvent(h_); }

 private:
    HANDLE h_;
};

// Blocks until `ready` is signalled, `wake` is signalled or `timeoutMs` passed (< 0: no limit).
void waitEither(const Event& wake, const Event& ready, long long timeoutMs);

// Waits until the socket is writable. False on timeout, error, or once `cancel` becomes true.
bool waitWritable(SOCKET s, std::uint64_t deadlineUs, const std::atomic<bool>& cancel);

}  // namespace ed::net::detail
