// SPDX-License-Identifier: GPL-3.0-only
// The subset of the DNS message format that mDNS / DNS-SD needs (RFC 1035, 6762, 6763).
// parse() is safe on hostile input: every read is bounds checked and compression pointers must
// point strictly backwards, so they cannot loop.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ed::discovery {

// A domain name as its labels, without the root label. Labels are raw bytes and may contain dots.
using Name = std::vector<std::string>;

inline constexpr std::uint16_t kTypeA = 1;
inline constexpr std::uint16_t kTypePtr = 12;
inline constexpr std::uint16_t kTypeTxt = 16;
inline constexpr std::uint16_t kTypeSrv = 33;
inline constexpr std::uint16_t kTypeAny = 255;
inline constexpr std::uint16_t kClassIn = 1;
inline constexpr std::uint16_t kClassAny = 255;

inline constexpr std::uint16_t kFlagResponse = 0x8000;
inline constexpr std::uint16_t kFlagAuthoritative = 0x0400;
inline constexpr std::uint16_t kOpcodeMask = 0x7800;
inline constexpr std::uint16_t kRcodeMask = 0x000F;

inline constexpr std::size_t kMaxLabelBytes = 63;
inline constexpr std::size_t kMaxNameBytes = 255;  // encoded, including the root label

struct Question {
    Name name;
    std::uint16_t type = kTypeAny;
    std::uint16_t cls = kClassIn;
    bool unicastResponse = false;  // the "QU" bit (RFC 6762 section 5.4)

    bool operator==(const Question&) const = default;
};

struct Record {
    Name name;
    std::uint16_t type = kTypeA;
    std::uint16_t cls = kClassIn;
    bool cacheFlush = false;  // RFC 6762 section 10.2
    std::uint32_t ttl = 0;

    // Only the members that belong to `type` are used.
    Name target;                     // PTR, SRV
    std::uint16_t priority = 0;      // SRV
    std::uint16_t weight = 0;        // SRV
    std::uint16_t port = 0;          // SRV
    std::vector<std::string> txt;    // TXT, one entry per character-string (255 bytes at most)
    std::uint32_t address = 0;       // A, host byte order
    std::vector<std::uint8_t> data;  // any other type: the RDATA as received

    bool operator==(const Record&) const = default;
};

struct Message {
    std::uint16_t id = 0;
    std::uint16_t flags = 0;
    std::vector<Question> questions;
    std::vector<Record> answers;
    std::vector<Record> authorities;
    std::vector<Record> additionals;

    bool isResponse() const { return (flags & kFlagResponse) != 0; }
    bool operator==(const Message&) const = default;
};

// Encodes without name compression. Empty if something does not fit the format (label empty or
// longer than 63 bytes, name longer than 255, TXT string longer than 255, too many entries).
std::vector<std::uint8_t> encode(const Message& message);

// nullopt for anything malformed or truncated. Bytes after the last record are ignored.
std::optional<Message> parse(std::span<const std::uint8_t> packet);

// Names compare without regard to ASCII case (RFC 6762 section 16).
bool sameLabel(const std::string& a, const std::string& b);
bool sameName(const Name& a, const Name& b);

}  // namespace ed::discovery
