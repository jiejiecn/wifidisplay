// SPDX-License-Identifier: GPL-3.0-only
// The part of Winsock that net-win32's portable sources use, on POSIX (ADR-008). Not a general emulation:
// only what those sources call, with the behaviour they rely on. They reach it through
// net-win32/src/winsock.h, which includes this file instead of <winsock2.h>.
#pragma once

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>

using SOCKET = int;
using BOOL = int;
using DWORD = std::uint32_t;
using u_long = unsigned long;

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

inline constexpr SOCKET INVALID_SOCKET = -1;
inline constexpr int SOCKET_ERROR = -1;
inline constexpr int SD_SEND = SHUT_WR;

inline constexpr int WSAEWOULDBLOCK = EWOULDBLOCK;
inline constexpr int WSAECONNRESET = ECONNRESET;
inline constexpr int WSAEMSGSIZE = EMSGSIZE;

// A BSD bind is exclusive unless SO_REUSEADDR or SO_REUSEPORT is set, so there is nothing to ask for. No
// option has the number 0: the call fails, and its callers ignore the result.
#define SO_EXCLUSIVEADDRUSE 0

// errno with the codes of a non-blocking operation folded into the Winsock ones.
int WSAGetLastError();

int closesocket(SOCKET s);
int ioctlsocket(SOCKET s, long command, u_long* argument);  // FIONBIO only

// int* lengths, as Winsock declares them.
int getsockname(SOCKET s, sockaddr* address, int* length);
int getpeername(SOCKET s, sockaddr* address, int* length);
int getsockopt(SOCKET s, int level, int option, char* value, int* length);
// A datagram larger than the buffer is consumed and fails with WSAEMSGSIZE (POSIX would truncate it), and a
// pending ICMP port unreachable reads as WSAECONNRESET.
int recvfrom(SOCKET s, char* data, int size, int flags, sockaddr* from, int* fromLength);
// A pending ICMP port unreachable does not cost the datagram.
int send(SOCKET s, const char* data, int size, int flags);

// ---- events ------------------------------------------------------------------------------------
// An event is a pipe that is readable while signalled, plus at most one socket whose readability signals it
// too (WSAEventSelect). ed::net::detail::waitEither polls them.
struct EdEvent;
using HANDLE = EdEvent*;

inline constexpr long FD_READ = 0x01;
inline constexpr long FD_ACCEPT = 0x08;
inline constexpr long FD_CLOSE = 0x20;

HANDLE CreateEventW(std::nullptr_t security, BOOL manualReset, BOOL initialState, std::nullptr_t name);
BOOL SetEvent(HANDLE event);
BOOL ResetEvent(HANDLE event);
BOOL CloseHandle(HANDLE event);
// Makes the socket non-blocking, keeps it from raising SIGPIPE, and signals `event` while it is readable
// (data, a pending connection or the end of the stream). The only network events used all mean that.
int WSAEventSelect(SOCKET s, HANDLE event, long networkEvents);
