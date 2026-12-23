// SPDX-License-Identifier: GPL-3.0-only
#include "ed/net/endpoint.h"

namespace ed::net {
namespace {

// Consumes a decimal number without sign or leading zeros, at most `max`.
std::optional<std::uint32_t> number(std::string_view& s, std::uint32_t max) {
    std::uint32_t v = 0;
    std::size_t n = 0;
    while (n < s.size() && s[n] >= '0' && s[n] <= '9') {
        v = v * 10 + static_cast<std::uint32_t>(s[n] - '0');
        if (v > max) return std::nullopt;
        ++n;
    }
    if (n == 0 || (n > 1 && s[0] == '0')) return std::nullopt;
    s.remove_prefix(n);
    return v;
}

bool consume(std::string_view& s, char c) {
    if (s.empty() || s.front() != c) return false;
    s.remove_prefix(1);
    return true;
}

}  // namespace

std::optional<Endpoint> Endpoint::parse(std::string_view text, std::uint16_t defaultPort) {
    Endpoint e;
    for (int i = 0; i < 4; ++i) {
        if (i > 0 && !consume(text, '.')) return std::nullopt;
        const auto octet = number(text, 255);
        if (!octet) return std::nullopt;
        e.ip = (e.ip << 8) | *octet;
    }
    e.port = defaultPort;
    if (consume(text, ':')) {
        const auto port = number(text, 65535);
        if (!port || *port == 0) return std::nullopt;
        e.port = static_cast<std::uint16_t>(*port);
    }
    if (!text.empty()) return std::nullopt;
    return e;
}

std::string Endpoint::toString() const {
    std::string s;
    for (int shift = 24; shift >= 0; shift -= 8) {
        s += std::to_string((ip >> shift) & 0xFF);
        if (shift > 0) s += '.';
    }
    if (port != 0) s += ':' + std::to_string(port);
    return s;
}

}  // namespace ed::net
