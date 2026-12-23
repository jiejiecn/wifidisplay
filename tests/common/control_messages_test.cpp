// SPDX-License-Identifier: GPL-3.0-only
#include "ed/proto/control_messages.h"

#include <gtest/gtest.h>

#include <limits>
#include <random>

using namespace ed::proto;

namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr auto kU32 = std::numeric_limits<std::uint32_t>::max();
constexpr auto kU64 = std::numeric_limits<std::uint64_t>::max();

struct Golden {
    const char* name;
    ControlMessage message;
    Bytes bytes;
};

// Bytes produced by the official implementation: protoc (grpcio-tools) on common/proto/control.proto
// and Python protobuf SerializeToString().
std::vector<Golden> goldens() {
    return {
        {"Hello",
         Hello{1, "host-01", "\xE5\xAE\xA2\xE5\x8E\x85\xE7\x94\xB5\xE8\xA7\x86", "0.1.0"},
         {0x0A, 0x20, 0x08, 0x01, 0x12, 0x07, 0x68, 0x6F, 0x73, 0x74, 0x2D, 0x30,
          0x31, 0x1A, 0x0C, 0xE5, 0xAE, 0xA2, 0xE5, 0x8E, 0x85, 0xE7, 0x94, 0xB5,
          0xE8, 0xA7, 0x86, 0x22, 0x05, 0x30, 0x2E, 0x31, 0x2E, 0x30}},
        {"StartStream",
         StartStream{0xDEADBEEF, 1920, 1080, 30, 8000, true},
         {0x2A, 0x13, 0x08, 0xEF, 0xFD, 0xB6, 0xF5, 0x0D, 0x10, 0x80, 0x0F,
          0x18, 0xB8, 0x08, 0x20, 0x1E, 0x28, 0xC0, 0x3E, 0x30, 0x01}},
        {"StreamStarted",
         StreamStarted{7, 50000, ""},
         {0x32, 0x06, 0x08, 0x07, 0x10, 0xD0, 0x86, 0x03}},
        {"StreamRefused",
         StreamStarted{7, 0, "busy"},
         {0x32, 0x08, 0x08, 0x07, 0x1A, 0x04, 0x62, 0x75, 0x73, 0x79}},
        {"KeyframeRequest", KeyframeRequest{300}, {0x3A, 0x03, 0x08, 0xAC, 0x02}},
        {"StatsReport",
         StatsReport{kU32, kU64, std::uint64_t{1} << 32, 3, 4100, 38000, 5000, 2997, 8200},
         {0x42, 0x29, 0x08, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x10, 0xFF, 0xFF,
          0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0x18, 0x80, 0x80,
          0x80, 0x80, 0x10, 0x20, 0x03, 0x28, 0x84, 0x20, 0x30, 0xF0, 0xA8,
          0x02, 0x38, 0x88, 0x27, 0x40, 0xB5, 0x17, 0x48, 0x88, 0x40}},
        {"ConfigUpdate",
         ConfigUpdate{1, 2560, 1440, 60, 20000},
         {0x4A, 0x0E, 0x08, 0x01, 0x10, 0x80, 0x14, 0x18, 0xA0, 0x0B, 0x20, 0x3C, 0x28, 0xA0, 0x9C,
          0x01}},
        {"Bye", Bye{"version"}, {0x62, 0x09, 0x0A, 0x07, 0x76, 0x65, 0x72, 0x73, 0x69, 0x6F, 0x6E}},
        {"EmptyBye", Bye{}, {0x62, 0x00}},
        {"Ping", Ping{123456789012}, {0x6A, 0x07, 0x08, 0x94, 0xB4, 0xE4, 0xF4, 0xCB, 0x03}},
        {"Pong",
         Pong{1, kU64},
         {0x72, 0x0D, 0x08, 0x01, 0x10, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
          0x01}},
        {"HostStats",
         HostStats{5, 12000, 3000, "nvenc"},
         {0x7A, 0x0F, 0x08, 0x05, 0x10, 0xE0, 0x5D, 0x18, 0xB8, 0x17, 0x22, 0x05, 0x6E, 0x76, 0x65,
          0x6E, 0x63}},
    };
}

}  // namespace

TEST(ControlMessages, GoldenBytesBothDirections) {
    for (const auto& g : goldens()) {
        SCOPED_TRACE(g.name);
        EXPECT_EQ(encodeMessage(g.message), g.bytes);
        const auto decoded = decodeMessage(g.bytes);
        ASSERT_TRUE(decoded.has_value());
        EXPECT_TRUE(*decoded == g.message);
    }
}

// Version 2 additions, encoded by hand from control.proto (fields 16 and up have two byte tags).
TEST(ControlMessages, HandshakeGoldenBytes) {
    Hello hello{kProtocolVersion, "h", "n", "v"};
    hello.identityKey = {0xAA};
    hello.ephemeralKey = {0xBB};
    hello.pairState = 2;
    hello.autoConnect = true;
    PairResult pairResult;
    pairResult.tag = {1, 2};
    pairResult.error = "wrong_code";
    AuthRequest request;
    request.signature = {7};
    PairStart start;
    start.ya = {9};
    const std::vector<Golden> all = {
        {"Hello", hello, {0x0A, 0x15, 0x08, 0x02, 0x12, 0x01, 0x68, 0x1A, 0x01, 0x6E, 0x22, 0x01,
                          0x76, 0x2A, 0x01, 0xAA, 0x32, 0x01, 0xBB, 0x38, 0x02, 0x40, 0x01}},
        {"PairStart", start, {0x12, 0x03, 0x0A, 0x01, 0x09}},
        {"PairResult", pairResult, {0x82, 0x01, 0x10, 0x0A, 0x02, 0x01, 0x02, 0x12, 0x0A, 0x77,
                                    0x72, 0x6F, 0x6E, 0x67, 0x5F, 0x63, 0x6F, 0x64, 0x65}},
        {"AuthRequest", request, {0x8A, 0x01, 0x03, 0x0A, 0x01, 0x07}},
    };
    for (const auto& g : all) {
        SCOPED_TRACE(g.name);
        EXPECT_EQ(encodeMessage(g.message), g.bytes);
        const auto decoded = decodeMessage(g.bytes);
        ASSERT_TRUE(decoded.has_value());
        EXPECT_TRUE(*decoded == g.message);
    }
}

TEST(ControlMessages, DefaultsRoundTripForEveryType) {
    const std::vector<ControlMessage> all = {
        Hello{},        StartStream{}, StreamStarted{}, KeyframeRequest{}, StatsReport{},
        ConfigUpdate{}, Bye{},         Ping{},          Pong{},            HostStats{},
        PairStart{},    PairReply{},   PairConfirm{},   PairResult{},      AuthRequest{},
        AuthResult{}};
    ASSERT_EQ(all.size(), std::variant_size_v<ControlMessage>);
    for (const auto& m : all) {
        const auto bytes = encodeMessage(m);
        // Envelope fields from 16 on have a two byte tag.
        const auto field = std::visit([](const auto& x) { return x.kEnvelopeField; }, m);
        EXPECT_EQ(bytes.size(), field < 16 ? 2u : 3u) << "default values must be omitted";
        const auto decoded = decodeMessage(bytes);
        ASSERT_TRUE(decoded.has_value());
        EXPECT_TRUE(*decoded == m);
    }
}

TEST(ControlMessages, LongStringRoundTrip) {
    const ControlMessage m = Bye{std::string(60000, 'x')};
    const auto decoded = decodeMessage(encodeMessage(m));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_TRUE(*decoded == m);
}

TEST(ControlMessages, TruncationAtEveryLengthIsRejected) {
    for (const auto& g : goldens()) {
        for (std::size_t n = 0; n < g.bytes.size(); ++n) {
            const Bytes prefix(g.bytes.begin(), g.bytes.begin() + static_cast<std::ptrdiff_t>(n));
            EXPECT_FALSE(decodeMessage(prefix).has_value()) << g.name << " at " << n;
        }
    }
}

TEST(ControlMessages, UnknownFieldsOfEveryWireTypeAreSkipped) {
    // Field 100: varint, fixed64, length delimited, group (with a nested group), fixed32.
    const Bytes unknown = {0xA0, 0x06, 0x05,                                       //
                           0xA1, 0x06, 1, 2, 3, 4, 5, 6, 7, 8,                     //
                           0xA2, 0x06, 0x02, 0xFF, 0xFE,                           //
                           0xA3, 0x06, 0x0B, 0x08, 0x01, 0x0C, 0xA4, 0x06,         //
                           0xA5, 0x06, 1, 2, 3, 4};
    // Inside the message: unknown fields, then session_id = 9.
    Bytes inner = unknown;
    inner.insert(inner.end(), {0x08, 0x09});
    Bytes envelope = unknown;
    envelope.push_back(0x3A);  // keyframe_request
    envelope.push_back(static_cast<std::uint8_t>(inner.size()));
    envelope.insert(envelope.end(), inner.begin(), inner.end());
    envelope.insert(envelope.end(), unknown.begin(), unknown.end());
    const auto decoded = decodeMessage(envelope);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_TRUE(*decoded == ControlMessage{KeyframeRequest{9}});
}

TEST(ControlMessages, UnknownOneofMember) {
    // Field 10 (reserved for Pause) only: no known message.
    EXPECT_FALSE(decodeMessage(Bytes{0x52, 0x02, 0x08, 0x01}).has_value());
    // A known message stays when an unknown member surrounds it.
    const auto m = decodeMessage(Bytes{0x52, 0x00, 0x3A, 0x02, 0x08, 0x04, 0x5A, 0x00});
    ASSERT_TRUE(m.has_value());
    EXPECT_TRUE(*m == ControlMessage{KeyframeRequest{4}});
}

TEST(ControlMessages, LastValueWins) {
    // session_id twice inside one message.
    auto m = decodeMessage(Bytes{0x3A, 0x04, 0x08, 0x01, 0x08, 0x02});
    ASSERT_TRUE(m.has_value());
    EXPECT_TRUE(*m == ControlMessage{KeyframeRequest{2}});
    // Another oneof member replaces the earlier one.
    m = decodeMessage(Bytes{0x3A, 0x02, 0x08, 0x01, 0x6A, 0x02, 0x08, 0x05});
    ASSERT_TRUE(m.has_value());
    EXPECT_TRUE(*m == ControlMessage{Ping{5}});
    // The same member repeated is merged, as protobuf does.
    m = decodeMessage(Bytes{0x72, 0x02, 0x08, 0x01, 0x72, 0x02, 0x10, 0x02});
    ASSERT_TRUE(m.has_value());
    EXPECT_TRUE(*m == (ControlMessage{Pong{1, 2}}));
}

TEST(ControlMessages, KnownFieldWithOtherWireTypeIsIgnored) {
    const auto m = decodeMessage(Bytes{0x3A, 0x03, 0x0A, 0x01, 0x07});
    ASSERT_TRUE(m.has_value());
    EXPECT_TRUE(*m == ControlMessage{KeyframeRequest{0}});
}

TEST(ControlMessages, MalformedInputIsRejected) {
    const std::vector<Bytes> bad = {
        {},
        {0x00, 0x00},                    // field number 0
        {0x3E, 0x00},                    // wire type 6
        {0x3C},                          // stray group end
        {0x3B},                          // unterminated group
        {0x3B, 0x44},                    // group closed by another field number
        {0x3A, 0x05, 0x08, 0x01},        // length past the end
        {0x3A, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01},  // huge length
        {0x3A, 0x06, 0x08, 0x80, 0x80, 0x80, 0x80, 0x10},                     // uint32 field > 32 bit
        // varint of 11 bytes, and a 10th byte that overflows 64 bits
        {0x6A, 0x0C, 0x08, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x00},
        {0x6A, 0x0B, 0x08, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x02},
    };
    for (std::size_t i = 0; i < bad.size(); ++i)
        EXPECT_FALSE(decodeMessage(bad[i]).has_value()) << "case " << i;

    Bytes deep(10000, 0x3B);  // nested groups must not exhaust the stack
    EXPECT_FALSE(decodeMessage(deep).has_value());
}

TEST(ControlMessages, StringsMustBeUtf8) {
    const std::vector<std::string> bad = {
        "\x80",         "\xC0\xAF",         "\xC3",             "\xE0\x80\xAF",
        "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xF8\x88\x80\x80", "a\xFF",
    };
    for (std::size_t i = 0; i < bad.size(); ++i)
        EXPECT_FALSE(decodeMessage(encodeMessage(Bye{bad[i]})).has_value()) << "case " << i;
    EXPECT_TRUE(decodeMessage(encodeMessage(Bye{"\xF4\x8F\xBF\xBF\xED\x9F\xBF"})).has_value());
}

TEST(ControlMessages, RandomInputNeverCrashes) {
    std::mt19937 rng(20261222);
    for (int i = 0; i < 20000; ++i) {
        Bytes b(rng() % 64);
        for (auto& v : b) v = static_cast<std::uint8_t>(rng());
        decodeMessage(b);
    }
    // Mutated valid messages reach the nested parsers far more often.
    const auto all = goldens();
    for (int i = 0; i < 20000; ++i) {
        Bytes b = all[rng() % all.size()].bytes;
        for (int k = 0; k < 3; ++k) b[rng() % b.size()] = static_cast<std::uint8_t>(rng());
        if (const auto m = decodeMessage(b)) {
            // Whatever was accepted must survive a round trip.
            const auto again = decodeMessage(encodeMessage(*m));
            ASSERT_TRUE(again.has_value());
            EXPECT_TRUE(*again == *m);
        }
    }
}
