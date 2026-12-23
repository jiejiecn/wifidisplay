// SPDX-License-Identifier: GPL-3.0-only
#include "ed/proto/control_messages.h"

#include <cstddef>
#include <type_traits>

namespace ed::proto {
namespace {

enum Wire : std::uint32_t {
    kVarint = 0,
    kFixed64 = 1,
    kLength = 2,
    kGroupStart = 3,
    kGroupEnd = 4,
    kFixed32 = 5,
};

constexpr int kMaxGroupDepth = 32;

// ----------------------------------------------------------------------------- field tables
// The single description of every message, shared by the encoder and the decoder. `M` is const when
// encoding.
template <class M, class V>
void fields(M& m, V&& f) {
    using T = std::remove_const_t<M>;
    if constexpr (std::is_same_v<T, Hello>) {
        f(1, m.protocolVersion);
        f(2, m.deviceId);
        f(3, m.deviceName);
        f(4, m.appVersion);
        f(5, m.identityKey);
        f(6, m.ephemeralKey);
        f(7, m.pairState);
        f(8, m.autoConnect);
    } else if constexpr (std::is_same_v<T, PairStart>) {
        f(1, m.ya);
    } else if constexpr (std::is_same_v<T, PairReply>) {
        f(1, m.yb);
        f(2, m.error);
    } else if constexpr (std::is_same_v<T, PairConfirm>) {
        f(1, m.tag);
    } else if constexpr (std::is_same_v<T, PairResult>) {
        f(1, m.tag);
        f(2, m.error);
    } else if constexpr (std::is_same_v<T, AuthRequest>) {
        f(1, m.signature);
    } else if constexpr (std::is_same_v<T, AuthResult>) {
        f(1, m.signature);
        f(2, m.error);
    } else if constexpr (std::is_same_v<T, StartStream>) {
        f(1, m.sessionId);
        f(2, m.width);
        f(3, m.height);
        f(4, m.fps);
        f(5, m.bitrateKbps);
        f(6, m.encrypted);
    } else if constexpr (std::is_same_v<T, StreamStarted>) {
        f(1, m.sessionId);
        f(2, m.udpPort);
        f(3, m.error);
    } else if constexpr (std::is_same_v<T, KeyframeRequest>) {
        f(1, m.sessionId);
    } else if constexpr (std::is_same_v<T, StatsReport>) {
        f(1, m.sessionId);
        f(2, m.packetsReceived);
        f(3, m.framesCompleted);
        f(4, m.framesDropped);
        f(5, m.jitterUs);
        f(6, m.latencyUs);
        f(7, m.decodeUs);
        f(8, m.renderFpsX100);
        f(9, m.recvKbps);
    } else if constexpr (std::is_same_v<T, ConfigUpdate>) {
        f(1, m.sessionId);
        f(2, m.width);
        f(3, m.height);
        f(4, m.fps);
        f(5, m.bitrateKbps);
    } else if constexpr (std::is_same_v<T, Bye>) {
        f(1, m.reason);
    } else if constexpr (std::is_same_v<T, Ping>) {
        f(1, m.t0Us);
    } else if constexpr (std::is_same_v<T, Pong>) {
        f(1, m.t0Us);
        f(2, m.hostUs);
    } else {
        static_assert(std::is_same_v<T, HostStats>);
        f(1, m.sessionId);
        f(2, m.captureToSendUs);
        f(3, m.sentFpsX100);
        f(4, m.encoder);
    }
}

// ----------------------------------------------------------------------------- encoding
void putVarint(std::vector<std::uint8_t>& out, std::uint64_t v) {
    while (v >= 0x80) {
        out.push_back(static_cast<std::uint8_t>(v | 0x80));
        v >>= 7;
    }
    out.push_back(static_cast<std::uint8_t>(v));
}

void putTag(std::vector<std::uint8_t>& out, std::uint32_t field, Wire wire) {
    putVarint(out, (static_cast<std::uint64_t>(field) << 3) | wire);
}

struct Writer {
    std::vector<std::uint8_t>& out;

    void varintField(std::uint32_t field, std::uint64_t v) {
        if (v == 0) return;
        putTag(out, field, kVarint);
        putVarint(out, v);
    }
    void operator()(std::uint32_t field, std::uint32_t v) { varintField(field, v); }
    void operator()(std::uint32_t field, std::uint64_t v) { varintField(field, v); }
    void operator()(std::uint32_t field, bool v) { varintField(field, v ? 1u : 0u); }
    void operator()(std::uint32_t field, const std::string& s) {
        if (s.empty()) return;
        putTag(out, field, kLength);
        putVarint(out, s.size());
        out.insert(out.end(), s.begin(), s.end());
    }
    void operator()(std::uint32_t field, const std::vector<std::uint8_t>& b) {
        if (b.empty()) return;
        putTag(out, field, kLength);
        putVarint(out, b.size());
        out.insert(out.end(), b.begin(), b.end());
    }
};

// ----------------------------------------------------------------------------- decoding
struct Reader {
    std::span<const std::uint8_t> data;
    std::size_t pos = 0;

    bool done() const { return pos >= data.size(); }

    bool varint(std::uint64_t& v) {
        v = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (done()) return false;
            const std::uint8_t b = data[pos++];
            if (shift == 63 && b > 1) return false;  // does not fit 64 bits
            v |= static_cast<std::uint64_t>(b & 0x7F) << shift;
            if ((b & 0x80) == 0) return true;
        }
        return false;
    }

    bool tag(std::uint32_t& field, std::uint32_t& wire) {
        std::uint64_t t = 0;
        if (!varint(t) || t > UINT32_MAX) return false;
        field = static_cast<std::uint32_t>(t >> 3);
        wire = static_cast<std::uint32_t>(t & 7);
        return field != 0;
    }

    bool take(std::uint64_t n, std::span<const std::uint8_t>& out) {
        if (n > data.size() - pos) return false;
        out = data.subspan(pos, static_cast<std::size_t>(n));
        pos += static_cast<std::size_t>(n);
        return true;
    }

    bool lengthDelimited(std::span<const std::uint8_t>& out) {
        std::uint64_t n = 0;
        return varint(n) && take(n, out);
    }

    // Skips the value of a field whose tag has just been read.
    bool skip(std::uint32_t field, std::uint32_t wire, int depth = 0) {
        std::uint64_t v = 0;
        std::span<const std::uint8_t> bytes;
        switch (wire) {
            case kVarint:
                return varint(v);
            case kFixed64:
                return take(8, bytes);
            case kLength:
                return lengthDelimited(bytes);
            case kFixed32:
                return take(4, bytes);
            case kGroupStart:
                if (depth >= kMaxGroupDepth) return false;
                for (;;) {
                    std::uint32_t f = 0, w = 0;
                    if (!tag(f, w)) return false;
                    if (w == kGroupEnd) return f == field;
                    if (!skip(f, w, depth + 1)) return false;
                }
            default:  // stray group end, or the undefined wire types 6 and 7
                return false;
        }
    }
};

bool validUtf8(std::span<const std::uint8_t> s) {
    std::size_t i = 0;
    while (i < s.size()) {
        const std::uint8_t b = s[i];
        std::size_t n = 0;
        std::uint32_t cp = 0, min = 0;
        if (b < 0x80) {
            ++i;
            continue;
        } else if ((b & 0xE0) == 0xC0) {
            n = 1, cp = b & 0x1Fu, min = 0x80;
        } else if ((b & 0xF0) == 0xE0) {
            n = 2, cp = b & 0x0Fu, min = 0x800;
        } else if ((b & 0xF8) == 0xF0) {
            n = 3, cp = b & 0x07u, min = 0x10000;
        } else {
            return false;
        }
        if (n > s.size() - i - 1) return false;
        for (std::size_t k = 1; k <= n; ++k) {
            if ((s[i + k] & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (s[i + k] & 0x3Fu);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += n + 1;
    }
    return true;
}

// Reads the value of the known field `number` into the matching member. A known field number with an
// unexpected wire type is treated as an unknown field, like protobuf does.
struct FieldReader {
    Reader& r;
    std::uint32_t number;
    std::uint32_t wire;
    bool matched = false;
    bool ok = true;

    bool claim(std::uint32_t field, Wire expected) {
        if (field != number || wire != expected) return false;
        matched = true;
        return true;
    }
    void operator()(std::uint32_t field, std::uint32_t& out) {
        std::uint64_t v = 0;
        if (!claim(field, kVarint)) return;
        ok = r.varint(v) && v <= UINT32_MAX;
        if (ok) out = static_cast<std::uint32_t>(v);
    }
    void operator()(std::uint32_t field, std::uint64_t& out) {
        if (claim(field, kVarint)) ok = r.varint(out);
    }
    void operator()(std::uint32_t field, bool& out) {
        std::uint64_t v = 0;
        if (!claim(field, kVarint)) return;
        ok = r.varint(v);
        out = v != 0;
    }
    void operator()(std::uint32_t field, std::string& out) {
        std::span<const std::uint8_t> bytes;
        if (!claim(field, kLength)) return;
        ok = r.lengthDelimited(bytes) && validUtf8(bytes);
        if (ok) out.assign(bytes.begin(), bytes.end());
    }
    void operator()(std::uint32_t field, std::vector<std::uint8_t>& out) {
        std::span<const std::uint8_t> bytes;
        if (!claim(field, kLength)) return;
        ok = r.lengthDelimited(bytes);
        if (ok) out.assign(bytes.begin(), bytes.end());
    }
};

template <class T>
bool parseInto(T& message, std::span<const std::uint8_t> body) {
    Reader r{body};
    while (!r.done()) {
        std::uint32_t number = 0, wire = 0;
        if (!r.tag(number, wire)) return false;
        FieldReader fr{r, number, wire};
        fields(message, fr);
        if (!fr.ok) return false;
        if (!fr.matched && !r.skip(number, wire)) return false;
    }
    return true;
}

// If `number` is the Envelope field of alternative T (or a later one), parses `body` into `out`.
template <std::size_t I = 0>
bool parseMember(std::uint32_t number, std::span<const std::uint8_t> body,
                 std::optional<ControlMessage>& out, bool& known) {
    if constexpr (I == std::variant_size_v<ControlMessage>) {
        return true;
    } else {
        using T = std::variant_alternative_t<I, ControlMessage>;
        if (number != T::kEnvelopeField) return parseMember<I + 1>(number, body, out, known);
        known = true;
        if (!out || !std::holds_alternative<T>(*out)) out.emplace(std::in_place_type<T>);
        return parseInto(std::get<T>(*out), body);
    }
}

}  // namespace

std::vector<std::uint8_t> encodeMessage(const ControlMessage& message) {
    return std::visit(
        [](const auto& m) {
            std::vector<std::uint8_t> body;
            fields(m, Writer{body});
            std::vector<std::uint8_t> out;
            out.reserve(body.size() + 8);
            putTag(out, std::remove_cvref_t<decltype(m)>::kEnvelopeField, kLength);
            putVarint(out, body.size());
            out.insert(out.end(), body.begin(), body.end());
            return out;
        },
        message);
}

std::optional<ControlMessage> decodeMessage(std::span<const std::uint8_t> body) {
    std::optional<ControlMessage> result;
    Reader r{body};
    while (!r.done()) {
        std::uint32_t number = 0, wire = 0;
        if (!r.tag(number, wire)) return std::nullopt;
        bool known = false;
        if (wire == kLength) {
            std::span<const std::uint8_t> member;
            if (!r.lengthDelimited(member) || !parseMember(number, member, result, known))
                return std::nullopt;
        } else if (!r.skip(number, wire)) {
            return std::nullopt;
        }
    }
    return result;
}

}  // namespace ed::proto
