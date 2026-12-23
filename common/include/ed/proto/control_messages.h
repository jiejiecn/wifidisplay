// SPDX-License-Identifier: GPL-3.0-only
// Control messages, docs/03-protocol.md section 3.2 (schema: common/proto/control.proto) and their
// proto3 wire encoding, hand written per docs/adr/0003-control-message-encoding.md. One
// ControlMessage maps to one Envelope, which is the body of one control_framing.h frame.
// Strings are UTF-8.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace ed::proto {

// Version of the control protocol, sent in Hello (the media packet header has its own,
// media_packet.h).
inline constexpr std::uint32_t kProtocolVersion = 2;

// kEnvelopeField is the field number of the message inside `Envelope.msg`.
struct Hello {
    static constexpr std::uint32_t kEnvelopeField = 1;
    std::uint32_t protocolVersion = 0;
    std::string deviceId;
    std::string deviceName;
    std::string appVersion;
    std::vector<std::uint8_t> identityKey;   // 32 bytes, Ed25519
    std::vector<std::uint8_t> ephemeralKey;  // 32 bytes, X25519
    std::uint32_t pairState = 0;             // Display only: 0 unknown 1 waiting 2 paired 3 in use
    bool autoConnect = false;                // Display only
    bool operator==(const Hello&) const = default;
};

// Handshake, section 2. Lengths of the byte fields are checked by the handshake, not the decoder.
struct PairStart {
    static constexpr std::uint32_t kEnvelopeField = 2;
    std::vector<std::uint8_t> ya;  // 32
    bool operator==(const PairStart&) const = default;
};

struct PairReply {
    static constexpr std::uint32_t kEnvelopeField = 3;
    std::vector<std::uint8_t> yb;  // 32
    std::string error;
    bool operator==(const PairReply&) const = default;
};

struct PairConfirm {
    static constexpr std::uint32_t kEnvelopeField = 4;
    std::vector<std::uint8_t> tag;  // 32
    bool operator==(const PairConfirm&) const = default;
};

struct PairResult {
    static constexpr std::uint32_t kEnvelopeField = 16;
    std::vector<std::uint8_t> tag;
    std::string error;
    bool operator==(const PairResult&) const = default;
};

struct AuthRequest {
    static constexpr std::uint32_t kEnvelopeField = 17;
    std::vector<std::uint8_t> signature;  // 64
    bool operator==(const AuthRequest&) const = default;
};

struct AuthResult {
    static constexpr std::uint32_t kEnvelopeField = 18;
    std::vector<std::uint8_t> signature;
    std::string error;
    bool operator==(const AuthResult&) const = default;
};

struct StartStream {
    static constexpr std::uint32_t kEnvelopeField = 5;
    std::uint32_t sessionId = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t fps = 0;
    std::uint32_t bitrateKbps = 0;
    bool encrypted = false;
    bool operator==(const StartStream&) const = default;
};

struct StreamStarted {
    static constexpr std::uint32_t kEnvelopeField = 6;
    std::uint32_t sessionId = 0;
    std::uint32_t udpPort = 0;
    std::string error;  // non-empty: refused
    bool operator==(const StreamStarted&) const = default;
};

struct KeyframeRequest {
    static constexpr std::uint32_t kEnvelopeField = 7;
    std::uint32_t sessionId = 0;
    bool operator==(const KeyframeRequest&) const = default;
};

struct StatsReport {
    static constexpr std::uint32_t kEnvelopeField = 8;
    std::uint32_t sessionId = 0;
    std::uint64_t packetsReceived = 0;
    std::uint64_t framesCompleted = 0;
    std::uint64_t framesDropped = 0;
    std::uint32_t jitterUs = 0;
    std::uint32_t latencyUs = 0;
    std::uint32_t decodeUs = 0;
    std::uint32_t renderFpsX100 = 0;
    std::uint32_t recvKbps = 0;
    bool operator==(const StatsReport&) const = default;
};

struct ConfigUpdate {
    static constexpr std::uint32_t kEnvelopeField = 9;
    std::uint32_t sessionId = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t fps = 0;
    std::uint32_t bitrateKbps = 0;
    bool operator==(const ConfigUpdate&) const = default;
};

struct Bye {
    static constexpr std::uint32_t kEnvelopeField = 12;
    std::string reason;
    bool operator==(const Bye&) const = default;
};

struct Ping {
    static constexpr std::uint32_t kEnvelopeField = 13;
    std::uint64_t t0Us = 0;
    bool operator==(const Ping&) const = default;
};

struct Pong {
    static constexpr std::uint32_t kEnvelopeField = 14;
    std::uint64_t t0Us = 0;
    std::uint64_t hostUs = 0;
    bool operator==(const Pong&) const = default;
};

struct HostStats {
    static constexpr std::uint32_t kEnvelopeField = 15;
    std::uint32_t sessionId = 0;
    std::uint32_t captureToSendUs = 0;
    std::uint32_t sentFpsX100 = 0;
    std::string encoder;
    bool operator==(const HostStats&) const = default;
};

using ControlMessage = std::variant<Hello, StartStream, StreamStarted, KeyframeRequest, StatsReport,
                                    ConfigUpdate, Bye, Ping, Pong, HostStats, PairStart, PairReply,
                                    PairConfirm, PairResult, AuthRequest, AuthResult>;

// Serialises the Envelope. Fields holding their default value are omitted (proto3). Strings are
// written as they are: the caller must supply valid UTF-8 or the peer rejects the message.
std::vector<std::uint8_t> encodeMessage(const ControlMessage& message);

// Parses one Envelope. Unknown fields and unknown oneof members are skipped; for repeated fields the
// last value wins (a repeated oneof member of the same kind is merged, as protobuf does). Returns
// nullopt for malformed input (truncation, varint overflow, value out of range for a uint32 field,
// invalid UTF-8, bad wire type or field number 0) and for an Envelope without a known message.
std::optional<ControlMessage> decodeMessage(std::span<const std::uint8_t> body);

}  // namespace ed::proto
