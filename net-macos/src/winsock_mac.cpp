// SPDX-License-Identifier: GPL-3.0-only
// The Winsock subset of winsock.h and the helpers of net-win32/src/winsock.h on POSIX.
#include <poll.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>

#include "../../net-win32/src/winsock.h"
#include "ed/net/clock.h"

struct EdEvent {
    int readEnd = -1;
    int writeEnd = -1;
    bool manualReset = false;
    std::atomic<int> socket{-1};  // WSAEventSelect
};

namespace {

// Every live event, so that closesocket() can take the socket out of it: a closed descriptor would make
// poll() return at once for ever (and could be a new one's).
struct Registry {
    std::mutex mutex;
    std::vector<EdEvent*> events;
};

Registry& registry() {
    static Registry* const instance = new Registry;  // never destroyed: sockets may close during exit
    return *instance;
}

bool makeNonBlocking(int fd) {
    const int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

void drain(const EdEvent& event) {
    char sink[64];
    while (read(event.readEnd, sink, sizeof sink) > 0) {
    }
}

}  // namespace

int WSAGetLastError() {
    switch (errno) {
        case EAGAIN:       // EWOULDBLOCK
        case EINPROGRESS:  // a non-blocking connect
        case EINTR:
        case ENOBUFS:  // a full UDP send queue
            return WSAEWOULDBLOCK;
        case ECONNABORTED:  // accept() of a connection that is gone already
            return WSAECONNRESET;
        default: return errno;
    }
}

int closesocket(SOCKET s) {
    {
        Registry& r = registry();
        std::lock_guard lock(r.mutex);
        for (EdEvent* event : r.events) {
            int expected = s;
            event->socket.compare_exchange_strong(expected, -1);
        }
    }
    return close(s);
}

int ioctlsocket(SOCKET s, long command, u_long* argument) {
    if (command != static_cast<long>(FIONBIO)) {
        errno = EINVAL;
        return SOCKET_ERROR;
    }
    const int flags = fcntl(s, F_GETFL);
    if (flags < 0) return SOCKET_ERROR;
    return fcntl(s, F_SETFL, *argument ? flags | O_NONBLOCK : flags & ~O_NONBLOCK) == 0 ? 0 : SOCKET_ERROR;
}

int getsockname(SOCKET s, sockaddr* address, int* length) {
    auto n = static_cast<socklen_t>(*length);
    const int result = ::getsockname(s, address, &n);
    *length = static_cast<int>(n);
    return result;
}

int getpeername(SOCKET s, sockaddr* address, int* length) {
    auto n = static_cast<socklen_t>(*length);
    const int result = ::getpeername(s, address, &n);
    *length = static_cast<int>(n);
    return result;
}

int getsockopt(SOCKET s, int level, int option, char* value, int* length) {
    auto n = static_cast<socklen_t>(*length);
    const int result = ::getsockopt(s, level, option, static_cast<void*>(value), &n);
    *length = static_cast<int>(n);
    return result;
}

int recvfrom(SOCKET s, char* data, int size, int flags, sockaddr* from, int* fromLength) {
    iovec buffer{data, static_cast<std::size_t>(size)};
    msghdr message{};
    message.msg_name = from;
    message.msg_namelen = fromLength ? static_cast<socklen_t>(*fromLength) : 0;
    message.msg_iov = &buffer;
    message.msg_iovlen = 1;
    const ssize_t n = recvmsg(s, &message, flags);
    if (n < 0) {
        if (errno == ECONNREFUSED) errno = ECONNRESET;
        return SOCKET_ERROR;
    }
    if (message.msg_flags & MSG_TRUNC) {
        errno = EMSGSIZE;
        return SOCKET_ERROR;
    }
    if (fromLength) *fromLength = static_cast<int>(message.msg_namelen);
    return static_cast<int>(n);
}

int send(SOCKET s, const char* data, int size, int flags) {
    const auto once = [&] {
        return static_cast<int>(::send(s, static_cast<const void*>(data), static_cast<std::size_t>(size), flags));
    };
    const int n = once();
    return n < 0 && errno == ECONNREFUSED ? once() : n;
}

HANDLE CreateEventW(std::nullptr_t, BOOL manualReset, BOOL initialState, std::nullptr_t) {
    int ends[2];
    if (pipe(ends) != 0) return nullptr;
    for (const int fd : ends) {
        makeNonBlocking(fd);
        fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    auto* event = new EdEvent;
    event->readEnd = ends[0];
    event->writeEnd = ends[1];
    event->manualReset = manualReset != FALSE;
    Registry& r = registry();
    {
        std::lock_guard lock(r.mutex);
        r.events.push_back(event);
    }
    if (initialState) SetEvent(event);
    return event;
}

BOOL SetEvent(HANDLE event) {
    if (!event) return FALSE;
    const char byte = 1;
    // A full pipe is signalled already.
    return write(event->writeEnd, &byte, 1) == 1 || errno == EAGAIN;
}

BOOL ResetEvent(HANDLE event) {
    if (!event) return FALSE;
    drain(*event);
    return TRUE;
}

BOOL CloseHandle(HANDLE event) {
    if (!event) return FALSE;
    {
        Registry& r = registry();
        std::lock_guard lock(r.mutex);
        std::erase(r.events, event);
    }
    close(event->readEnd);
    close(event->writeEnd);
    delete event;
    return TRUE;
}

int WSAEventSelect(SOCKET s, HANDLE event, long) {
    const int on = 1;
    if (!event || !makeNonBlocking(s) || setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on) != 0)
        return SOCKET_ERROR;
    event->socket = s;
    return 0;
}

namespace ed::net::detail {

bool ensureWinsock() { return true; }

sockaddr_in toSockaddr(const Endpoint& e) {
    sockaddr_in a{};
    a.sin_len = sizeof a;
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
    return std::string(what) + " failed (error " + std::to_string(code) + ": " + std::strerror(code) + ")";
}

void waitEither(const Event& wake, const Event& ready, long long timeoutMs) {
    pollfd fds[3];
    nfds_t count = 0;
    for (const Event* event : {&wake, &ready}) {
        const HANDLE h = event->get();
        if (!h) continue;
        fds[count++] = {h->readEnd, POLLIN, 0};
        if (const int s = h->socket; s >= 0) fds[count++] = {s, POLLIN, 0};
    }
    const int t = timeoutMs < 0 ? -1 : static_cast<int>(std::min<long long>(timeoutMs, 0x7FFFFFFF));
    if (poll(fds, count, t) <= 0) return;
    // An auto reset event is consumed by the wait it ends. Its state is read by the caller after this, so
    // a signal that is drained here is not lost.
    for (const Event* event : {&wake, &ready}) {
        const HANDLE h = event->get();
        if (h && !h->manualReset) drain(*h);
    }
}

bool waitWritable(SOCKET s, std::uint64_t deadlineUs, const std::atomic<bool>& cancel) {
    // A full send queue of a UDP socket still polls as writable.
    if (errno == ENOBUFS) usleep(1'000);
    while (!cancel.load()) {
        const std::uint64_t now = nowUs();
        if (now >= deadlineUs) return false;
        pollfd fd{s, POLLOUT, 0};
        // Short slices so that `cancel` is noticed promptly.
        const auto slice = static_cast<int>(std::min<std::uint64_t>((deadlineUs - now + 999) / 1000, 10));
        const int n = poll(&fd, 1, slice);
        if (n < 0 && errno != EINTR) return false;
        if (n <= 0) continue;
        // A failed connect polls as writable as well, but has no peer. SO_ERROR is left for the caller.
        sockaddr_in peer{};
        socklen_t length = sizeof peer;
        return ::getpeername(s, reinterpret_cast<sockaddr*>(&peer), &length) == 0;
    }
    return false;
}

}  // namespace ed::net::detail
