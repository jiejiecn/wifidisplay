// SPDX-License-Identifier: GPL-3.0-only
#include "ed/host/screen_protocol.h"

namespace ed::screens {
namespace {

void put(Message& m, std::size_t at, std::uint32_t value, std::size_t bytes) {
    for (std::size_t i = 0; i < bytes; ++i) m[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
}

std::uint32_t get(std::span<const std::uint8_t> m, std::size_t at, std::size_t bytes) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < bytes; ++i) value |= static_cast<std::uint32_t>(m[at + i]) << (8 * i);
    return value;
}

bool ours(std::span<const std::uint8_t> m) { return m.size() == kMessageSize && get(m, 0, 4) == kMagic; }

} // namespace

// magic u32, version u16, command u16, slot u32, reserved u32 (0)
Message encode(const Request& request) {
    Message m{};
    put(m, 0, kMagic, 4);
    put(m, 4, request.version, 2);
    put(m, 6, static_cast<std::uint16_t>(request.command), 2);
    put(m, 8, request.slot, 4);
    return m;
}

// magic u32, version u16, status u16, detail u32, slots u32
Message encode(const Reply& reply) {
    Message m{};
    put(m, 0, kMagic, 4);
    put(m, 4, kProtocolVersion, 2);
    put(m, 6, static_cast<std::uint16_t>(reply.status), 2);
    put(m, 8, reply.detail, 4);
    put(m, 12, reply.slots, 4);
    return m;
}

std::optional<Request> decodeRequest(std::span<const std::uint8_t> bytes) {
    if (!ours(bytes)) return std::nullopt;
    Request r;
    r.version = static_cast<std::uint16_t>(get(bytes, 4, 2));
    if (r.version != kProtocolVersion) return r;
    const auto command = get(bytes, 6, 2);
    r.slot = get(bytes, 8, 4);
    if (command < 1 || command > 3 || get(bytes, 12, 4) != 0) return std::nullopt;
    r.command = static_cast<Command>(command);
    if (r.command == Command::Query ? r.slot != 0 : r.slot >= kSlotCount) return std::nullopt;
    return r;
}

std::optional<Reply> decodeReply(std::span<const std::uint8_t> bytes) {
    if (!ours(bytes)) return std::nullopt;
    const auto status = get(bytes, 6, 2);
    if (status > 3) return std::nullopt;
    Reply r;
    r.status = static_cast<Status>(status);
    r.detail = get(bytes, 8, 4);
    r.slots = get(bytes, 12, 4);
    return r;
}

} // namespace ed::screens
