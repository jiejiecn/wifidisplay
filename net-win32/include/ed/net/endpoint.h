// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ed::net {

// IPv4 address and port, both in host byte order.
struct Endpoint {
    std::uint32_t ip = 0;
    std::uint16_t port = 0;

    // "a.b.c.d" or "a.b.c.d:port" (port 1..65535). Without a port, `defaultPort` is used. Host names,
    // spaces and numbers with leading zeros such as "01.2.3.4" are rejected.
    static std::optional<Endpoint> parse(std::string_view text, std::uint16_t defaultPort = 0);
    // "a.b.c.d:port"; the port is left out when 0.
    std::string toString() const;

    bool operator==(const Endpoint&) const = default;
};

}  // namespace ed::net
