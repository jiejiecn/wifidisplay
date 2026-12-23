// SPDX-License-Identifier: GPL-3.0-only
#include "winsock.h"

#include <algorithm>

#include "ed/net/clock.h"

namespace ed::net::detail {

bool ensureWinsock() {
    struct Startup {
        bool ok = false;
        Startup() {
            WSADATA data{};
            ok = WSAStartup(MAKEWORD(2, 2), &data) == 0;
        }
        ~Startup() {
            if (ok) WSACleanup();
        }
    };
    static const Startup startup;
    return startup.ok;
}

sockaddr_in toSockaddr(const Endpoint& e) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(e.ip);
    a.sin_port = htons(e.port);
    return a;
}

Endpoint fromSockaddr(const sockaddr_in& a) {
    return {ntohl(a.sin_addr.s_addr), ntohs(a.sin_port)};
}

std::uint16_t localPortOf(SOCKET s) {
    sockaddr_in a{};
    int len = sizeof a;
    if (getsockname(s, reinterpret_cast<sockaddr*>(&a), &len) != 0) return 0;
    return ntohs(a.sin_port);
}

std::string errorText(const char* what, int code) {
    return std::string(what) + " failed (Winsock error " + std::to_string(code) + ")";
}

void waitEither(const Event& wake, const Event& ready, long long timeoutMs) {
    const HANDLE handles[2] = {wake.get(), ready.get()};
    const DWORD t = timeoutMs < 0 ? INFINITE
                                  : static_cast<DWORD>(std::min<long long>(timeoutMs, 0x7FFFFFFF));
    WaitForMultipleObjects(2, handles, FALSE, t);
}

bool waitWritable(SOCKET s, std::uint64_t deadlineUs, const std::atomic<bool>& cancel) {
    while (!cancel.load()) {
        const std::uint64_t now = nowUs();
        if (now >= deadlineUs) return false;
        fd_set writable, failed;
        FD_ZERO(&writable);
        FD_ZERO(&failed);
        FD_SET(s, &writable);
        FD_SET(s, &failed);
        // Short slices so that `cancel` is noticed promptly.
        timeval tv{0, static_cast<long>(std::min<std::uint64_t>(deadlineUs - now, 10'000))};
        const int n = select(0, nullptr, &writable, &failed, &tv);
        if (n == SOCKET_ERROR || FD_ISSET(s, &failed)) return false;
        if (n > 0) return true;
    }
    return false;
}

}  // namespace ed::net::detail
