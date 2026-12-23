// SPDX-License-Identifier: GPL-3.0-only
// What the Host and the service ExtendedDisplayScreens say to each other (docs/adr/0001-virtual-display-driver.md).
// One named pipe in message mode; every request and every reply is exactly 16 bytes, little endian. There are
// no strings and no lengths: the service takes nothing from a client but a command and a slot number.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace ed::screens {

inline constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\ExtendedDisplay.Screens";
inline constexpr wchar_t kServiceName[] = L"ExtendedDisplayScreens";
inline constexpr std::uint32_t kMagic = 0x53534445; // "EDSS"
inline constexpr std::uint16_t kProtocolVersion = 1;
inline constexpr std::uint32_t kSlotCount = 2;
inline constexpr std::size_t kMessageSize = 16;

// The client's access to the pipe: read and write, but not FILE_APPEND_DATA, which on a pipe is the right to
// create further instances of it (and is therefore not granted to users).
inline constexpr std::uint32_t kPipeClientAccess = 0x0012019b;
// SYSTEM and administrators: everything. Interactive users: kPipeClientAccess.
inline constexpr wchar_t kPipeSddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x12019b;;;IU)";

enum class Command : std::uint16_t { Create = 1, Remove = 2, Query = 3 };
enum class Status : std::uint16_t {
    Ok = 0,
    InUse = 1,      // another client owns the screens
    BadVersion = 2, // another protocol version
    Failed = 3      // the device could not be created; `detail` is an HRESULT
};

struct Request {
    Command command = Command::Query;
    std::uint32_t slot = 0; // 0 for Query
    std::uint16_t version = kProtocolVersion;
};

struct Reply {
    Status status = Status::Ok;
    std::uint32_t detail = 0;
    std::uint32_t slots = 0; // bit n: the screen of slot n exists
};

using Message = std::array<std::uint8_t, kMessageSize>;

Message encode(const Request& request);
Message encode(const Reply& reply);
// Empty: not a message of this protocol. A request of another version decodes with only `version` set, so
// that it can be answered.
std::optional<Request> decodeRequest(std::span<const std::uint8_t> bytes);
std::optional<Reply> decodeReply(std::span<const std::uint8_t> bytes);

} // namespace ed::screens
