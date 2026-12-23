// SPDX-License-Identifier: GPL-3.0-only
#include "ed/crypto/handshake.h"

#include <algorithm>

#include "ed/crypto/cpace.h"

namespace ed::crypto {
namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr std::string_view kTranscriptLabel = "ExtendedDisplay-HS-v2";
constexpr std::string_view kHostAuth = "ED host auth";
constexpr std::string_view kDisplayAuth = "ED display auth";

void appendU32(Bytes& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

// lp(x) = 4 byte little-endian length + x
void appendLp(Bytes& out, ByteView value) {
    appendU32(out, static_cast<std::uint32_t>(value.size()));
    out.insert(out.end(), value.begin(), value.end());
}

Hash512 transcriptOf(ByteView hostHello, ByteView displayHello) {
    Bytes input;
    appendLp(input, bytesOf(kTranscriptLabel));
    appendLp(input, hostHello);
    appendLp(input, displayHello);
    return sha512({input});
}

Bytes signedData(std::string_view label, const Hash512& transcript) {
    Bytes out(label.begin(), label.end());
    out.insert(out.end(), transcript.begin(), transcript.end());
    return out;
}

bool to32(const Bytes& in, Key32& out) {
    if (in.size() != out.size()) return false;
    std::copy(in.begin(), in.end(), out.begin());
    return true;
}

Bytes toBytes(ByteView v) { return Bytes(v.begin(), v.end()); }

Bytes encode(const proto::ControlMessage& m) { return proto::encodeMessage(m); }

// CPace ISK with the parameters of section 2.2; also used by both sides' tags.
Bytes channelId(const std::string& hostId, const std::string& displayId) {
    Bytes ci;
    appendLp(ci, bytesOf(hostId));
    appendLp(ci, bytesOf(displayId));
    return ci;
}

void confirmationTags(const Hash512& isk, const Hash512& transcript, Key32& host, Key32& display) {
    Hash512 prk = hkdfExtract({}, isk);
    Hash512 ck;
    hkdfExpand(prk, bytesOf("pair confirm"), ck);
    const auto tag = [&](std::string_view role, Key32& out) {
        const Hash512 mac = hmacSha512(ck, signedData(role, transcript));
        std::copy_n(mac.begin(), out.size(), out.begin());
    };
    tag("host", host);
    tag("display", display);
    wipe(prk);
    wipe(ck);
}

SessionKeys deriveKeys(const Hash512& transcript, const Key32& dh, const Hash512* isk) {
    Bytes ikm(dh.begin(), dh.end());
    if (isk) ikm.insert(ikm.end(), isk->begin(), isk->end());
    Hash512 prk = hkdfExtract(transcript, ikm);
    SessionKeys keys(prk);
    wipe(ikm);
    wipe(prk);
    return keys;
}

HandshakeError errorFromWire(const std::string& s) {
    for (const HandshakeError e :
         {HandshakeError::NotPaired, HandshakeError::NotOwner, HandshakeError::Busy,
          HandshakeError::WrongCode, HandshakeError::Locked, HandshakeError::BadSignature})
        if (s == toString(e)) return e;
    return HandshakeError::Protocol;
}

HandshakeError byeError(const std::string& reason) {
    return reason.find("version") != std::string::npos ? HandshakeError::Version
                                                       : HandshakeError::PeerClosed;
}

}  // namespace

const char* toString(HandshakeError e) {
    switch (e) {
        case HandshakeError::None: return "";
        case HandshakeError::NotPaired: return "not_paired";
        case HandshakeError::NotOwner: return "not_owner";
        case HandshakeError::Busy: return "busy";
        case HandshakeError::WrongCode: return "wrong_code";
        case HandshakeError::Locked: return "locked";
        case HandshakeError::BadSignature: return "bad_signature";
        case HandshakeError::Protocol: return "protocol";
        case HandshakeError::Version: return "version";
        case HandshakeError::KeyChanged: return "key_changed";
        case HandshakeError::PeerClosed: return "peer_closed";
        case HandshakeError::Storage: return "storage";
        case HandshakeError::Random: return "random";
    }
    return "?";
}

SessionKeys::SessionKeys(const Hash512& prk) : prk_(prk) {
    hkdfExpand(prk_, bytesOf("control h2d"), controlSend);
    hkdfExpand(prk_, bytesOf("control d2h"), controlRecv);
}

SessionKeys::~SessionKeys() {
    wipe(prk_);
    wipe(controlSend);
    wipe(controlRecv);
}

MediaKey SessionKeys::mediaKey(std::uint32_t sessionId) const {
    Bytes info = toBytes(bytesOf("media"));
    appendU32(info, sessionId);
    MediaKey out{};
    hkdfExpand(prk_, info, out);
    return out;
}

void SessionKeys::swapDirections() { std::swap(controlSend, controlRecv); }

// ------------------------------------------------------------------------------------------- Host

HostHandshake::HostHandshake(HostHandshakeConfig config) : config_(std::move(config)) {}

HostHandshake::~HostHandshake() {
    wipe(ephemeral_);
    wipe(dh_);
    wipe(scalar_);
    wipe(isk_);
    wipe(expectedTag_);
}

HandshakeStep HostHandshake::fail(HandshakeError error, std::string detail, const char* bye) {
    state_ = State::Done;
    result_.error = error;
    result_.detail = std::move(detail);
    result_.done = true;
    result_.keys = {};
    HandshakeStep step;
    step.done = true;
    if (bye) step.send.push_back(encode(proto::Bye{bye}));
    return step;
}

HandshakeStep HostHandshake::start() {
    if (state_ == State::Done) return {{}, true};
    if (state_ != State::Idle) return fail(HandshakeError::Protocol, "started twice");
    if (config_.code && (config_.code->size() != 6 ||
                         config_.code->find_first_not_of("0123456789") != std::string::npos))
        return fail(HandshakeError::WrongCode, "the code is not 6 digits");
    if (!config_.random || !config_.random(ephemeral_))
        return fail(HandshakeError::Random, "no randomness");
    proto::Hello hello{proto::kProtocolVersion, config_.self.id, config_.self.name,
                       config_.self.appVersion};
    hello.identityKey = toBytes(config_.self.identity.publicKey());
    hello.ephemeralKey = toBytes(x25519PublicKey(ephemeral_));
    helloBody_ = encode(hello);
    state_ = State::Hello;
    return {{helloBody_}, false};
}

HandshakeStep HostHandshake::receive(std::span<const std::uint8_t> body,
                                     const proto::ControlMessage& message) {
    if (state_ == State::Done) return {{}, true};
    if (const auto* bye = std::get_if<proto::Bye>(&message))
        return fail(byeError(bye->reason), bye->reason);
    switch (state_) {
        case State::Hello:
            if (const auto* m = std::get_if<proto::Hello>(&message)) return onHello(body, *m);
            break;
        case State::PairReply:
            if (const auto* m = std::get_if<proto::PairReply>(&message)) return onPairReply(*m);
            break;
        case State::PairResult:
            if (const auto* m = std::get_if<proto::PairResult>(&message)) return onPairResult(*m);
            break;
        case State::AuthResult:
            if (const auto* m = std::get_if<proto::AuthResult>(&message)) return onAuthResult(*m);
            break;
        default:
            break;
    }
    return fail(HandshakeError::Protocol, "unexpected message", "protocol error");
}

HandshakeStep HostHandshake::onHello(std::span<const std::uint8_t> body,
                                     const proto::Hello& hello) {
    if (hello.protocolVersion != proto::kProtocolVersion)
        return fail(HandshakeError::Version,
                    "display speaks protocol " + std::to_string(hello.protocolVersion),
                    "protocol version mismatch");
    Key32 identity{}, peerEphemeral{};
    if (hello.deviceId.empty() || !to32(hello.identityKey, identity) ||
        !to32(hello.ephemeralKey, peerEphemeral))
        return fail(HandshakeError::Protocol, "incomplete Hello", "protocol error");
    const auto dh = x25519(ephemeral_, peerEphemeral);
    wipe(ephemeral_);
    if (!dh) return fail(HandshakeError::Protocol, "bad ephemeral key", "protocol error");
    dh_ = *dh;
    transcript_ = transcriptOf(helloBody_, body);
    result_.peer = {hello.deviceId, hello.deviceName, identity};
    result_.pairState = hello.pairState;
    result_.autoConnect = hello.autoConnect;

    std::optional<Key32> stored;
    if (config_.knownDisplayKey) stored = config_.knownDisplayKey(hello.deviceId);
    known_ = stored && constantTimeEqual(*stored, identity);

    if (!config_.code) {
        if (stored && !known_)
            return fail(HandshakeError::KeyChanged, "the display's key changed", "key changed");
        // An unknown display is still asked, to learn why (not_paired, not_owner); it cannot
        // succeed, see onAuthResult.
        return authRequest({});
    }

    if (!config_.random(scalar_)) return fail(HandshakeError::Random, "no randomness");
    const Bytes ci = channelId(config_.self.id, hello.deviceId);
    Key32 generator = cpaceGenerator(bytesOf(*config_.code), ci, transcript_);
    ya_ = cpaceShare(scalar_, generator);
    wipe(generator);
    state_ = State::PairReply;
    proto::PairStart start;
    start.ya = toBytes(ya_);
    return {{encode(start)}, false};
}

HandshakeStep HostHandshake::onPairReply(const proto::PairReply& reply) {
    if (!reply.error.empty()) return fail(errorFromWire(reply.error), reply.error);
    Key32 yb{};
    if (!to32(reply.yb, yb))
        return fail(HandshakeError::Protocol, "bad PairReply", "protocol error");
    auto k = cpaceSharedPoint(scalar_, yb);
    wipe(scalar_);
    if (!k) return fail(HandshakeError::Protocol, "bad share", "protocol error");
    isk_ = cpaceIsk(transcript_, *k, ya_, config_.self.identity.publicKey(), yb,
                    result_.peer.identityKey);
    haveIsk_ = true;
    wipe(*k);
    Key32 ownTag{};
    confirmationTags(isk_, transcript_, ownTag, expectedTag_);
    state_ = State::PairResult;
    proto::PairConfirm confirm;
    confirm.tag = toBytes(ownTag);
    return {{encode(confirm)}, false};
}

HandshakeStep HostHandshake::onPairResult(const proto::PairResult& reply) {
    if (!reply.error.empty()) return fail(errorFromWire(reply.error), reply.error);
    if (reply.tag.size() != expectedTag_.size())
        return fail(HandshakeError::Protocol, "bad PairResult", "protocol error");
    if (!constantTimeEqual(reply.tag, expectedTag_))
        return fail(HandshakeError::WrongCode, "the display does not know the code", "wrong_code");
    if (!config_.storeDisplay || !config_.storeDisplay(result_.peer))
        return fail(HandshakeError::Storage, "cannot store the display", "cannot store pairing");
    known_ = true;
    result_.newlyPaired = true;
    return authRequest({});
}

HandshakeStep HostHandshake::authRequest(HandshakeStep step) {
    proto::AuthRequest request;
    request.signature = toBytes(config_.self.identity.sign(signedData(kHostAuth, transcript_)));
    step.send.push_back(encode(request));
    state_ = State::AuthResult;
    return step;
}

HandshakeStep HostHandshake::onAuthResult(const proto::AuthResult& reply) {
    if (!reply.error.empty()) return fail(errorFromWire(reply.error), reply.error);
    if (!verifySignature(result_.peer.identityKey, signedData(kDisplayAuth, transcript_),
                         reply.signature))
        return fail(HandshakeError::BadSignature, "bad display signature", "bad_signature");
    if (!known_)
        return fail(HandshakeError::NotPaired, "unknown display: pair with its code",
                    "unknown display");
    result_.keys = deriveKeys(transcript_, dh_, haveIsk_ ? &isk_ : nullptr);
    state_ = State::Done;
    result_.done = true;
    return {{}, true};
}

// ---------------------------------------------------------------------------------------- Display

DisplayHandshake::DisplayHandshake(DisplayHandshakeConfig config) : config_(std::move(config)) {}

DisplayHandshake::~DisplayHandshake() {
    wipe(dh_);
    wipe(isk_);
    wipe(expectedTag_);
    wipe(ownTag_);
}

HandshakeStep DisplayHandshake::fail(HandshakeError error, std::string detail, const char* bye) {
    state_ = State::Done;
    result_.error = error;
    result_.detail = std::move(detail);
    result_.done = true;
    result_.keys = {};
    HandshakeStep step;
    step.done = true;
    if (bye) step.send.push_back(encode(proto::Bye{bye}));
    return step;
}

// Ends with an `error` reply (PairReply, PairResult or AuthResult) carrying nothing else.
template <class Reply>
HandshakeStep DisplayHandshake::refuse(HandshakeError error, std::string detail) {
    HandshakeStep step = fail(error, std::move(detail));
    Reply reply;
    reply.error = toString(error);
    step.send.push_back(encode(reply));
    return step;
}

HandshakeStep DisplayHandshake::receive(std::span<const std::uint8_t> body,
                                        const proto::ControlMessage& message) {
    if (state_ == State::Done) return {{}, true};
    if (const auto* bye = std::get_if<proto::Bye>(&message))
        return fail(byeError(bye->reason), bye->reason);
    switch (state_) {
        case State::Hello:
            if (const auto* m = std::get_if<proto::Hello>(&message)) return onHello(body, *m);
            break;
        case State::PairStartOrAuth:
            if (const auto* m = std::get_if<proto::PairStart>(&message)) return onPairStart(*m);
            if (const auto* m = std::get_if<proto::AuthRequest>(&message)) return onAuthRequest(*m);
            break;
        case State::PairConfirm:
            if (const auto* m = std::get_if<proto::PairConfirm>(&message)) return onPairConfirm(*m);
            break;
        case State::Auth:
            if (const auto* m = std::get_if<proto::AuthRequest>(&message)) return onAuthRequest(*m);
            break;
        default:
            break;
    }
    return fail(HandshakeError::Protocol, "unexpected message", "protocol error");
}

HandshakeStep DisplayHandshake::onHello(std::span<const std::uint8_t> body,
                                        const proto::Hello& hello) {
    if (hello.protocolVersion != proto::kProtocolVersion)
        return fail(HandshakeError::Version,
                    "host speaks protocol " + std::to_string(hello.protocolVersion),
                    "protocol version mismatch");
    Key32 identity{}, peerEphemeral{};
    if (hello.deviceId.empty() || !to32(hello.identityKey, identity) ||
        !to32(hello.ephemeralKey, peerEphemeral))
        return fail(HandshakeError::Protocol, "incomplete Hello", "protocol error");
    Key32 ephemeral{};
    if (!config_.random || !config_.random(ephemeral))
        return fail(HandshakeError::Random, "no randomness", "internal error");
    const auto dh = x25519(ephemeral, peerEphemeral);
    const Key32 ephemeralPublic = x25519PublicKey(ephemeral);
    wipe(ephemeral);
    if (!dh) return fail(HandshakeError::Protocol, "bad ephemeral key", "protocol error");
    dh_ = *dh;
    result_.peer = {hello.deviceId, hello.deviceName, identity};

    proto::Hello own{proto::kProtocolVersion, config_.self.id, config_.self.name,
                     config_.self.appVersion};
    own.identityKey = toBytes(config_.self.identity.publicKey());
    own.ephemeralKey = toBytes(ephemeralPublic);
    own.pairState = config_.pairState;
    own.autoConnect = config_.autoConnect;
    Bytes ownBody = encode(own);
    transcript_ = transcriptOf(body, ownBody);
    state_ = State::PairStartOrAuth;
    return {{std::move(ownBody)}, false};
}

HandshakeStep DisplayHandshake::onPairStart(const proto::PairStart& start) {
    Key32 ya{};
    if (!to32(start.ya, ya))
        return fail(HandshakeError::Protocol, "bad PairStart", "protocol error");
    std::optional<Key32> owner;
    if (config_.ownerKey) owner = config_.ownerKey();
    if (owner && !constantTimeEqual(*owner, result_.peer.identityKey))
        return refuse<proto::PairReply>(HandshakeError::NotOwner, "owned by another host");
    if (config_.busy && config_.busy(result_.peer.identityKey))
        return refuse<proto::PairReply>(HandshakeError::Busy, "busy");

    Key32 scalar{};
    if (!config_.random(scalar))
        return fail(HandshakeError::Random, "no randomness", "internal error");
    // A low order share is rejected before an attempt is taken: it gets no PairReply.
    if (!cpaceSharedPoint(scalar, ya)) {
        wipe(scalar);
        return fail(HandshakeError::Protocol, "bad share", "protocol error");
    }
    PairingGate::Attempt attempt;
    if (config_.gate) attempt = config_.gate->takeAttempt();
    if (attempt.state != PairingGate::State::Open) {
        wipe(scalar);
        if (attempt.state == PairingGate::State::Locked)
            return refuse<proto::PairReply>(HandshakeError::Locked, "too many attempts");
        // Section 2.3 has no code for "not showing a code": an owned display cannot match any code,
        // an unowned one is simply not paired.
        return refuse<proto::PairReply>(
            owner ? HandshakeError::WrongCode : HandshakeError::NotPaired, "pairing is closed");
    }

    const Bytes ci = channelId(result_.peer.id, config_.self.id);
    Key32 generator = cpaceGenerator(bytesOf(attempt.code), ci, transcript_);
    const Key32 yb = cpaceShare(scalar, generator);
    auto k = cpaceSharedPoint(scalar, ya);
    wipe(generator);
    wipe(scalar);
    if (!k) return fail(HandshakeError::Protocol, "bad share", "protocol error");
    isk_ = cpaceIsk(transcript_, *k, ya, result_.peer.identityKey, yb,
                    config_.self.identity.publicKey());
    wipe(*k);
    confirmationTags(isk_, transcript_, expectedTag_, ownTag_);
    state_ = State::PairConfirm;
    proto::PairReply reply;
    reply.yb = toBytes(yb);
    return {{encode(reply)}, false};
}

HandshakeStep DisplayHandshake::onPairConfirm(const proto::PairConfirm& confirm) {
    if (confirm.tag.size() != expectedTag_.size())
        return fail(HandshakeError::Protocol, "bad PairConfirm", "protocol error");
    // The display's own tag is only revealed to a peer that proved the code.
    if (!constantTimeEqual(confirm.tag, expectedTag_))
        return refuse<proto::PairResult>(HandshakeError::WrongCode, "wrong code");
    haveIsk_ = true;
    state_ = State::Auth;
    proto::PairResult reply;
    reply.tag = toBytes(ownTag_);
    return {{encode(reply)}, false};
}

HandshakeStep DisplayHandshake::onAuthRequest(const proto::AuthRequest& request) {
    if (request.signature.size() != 64)
        return fail(HandshakeError::Protocol, "bad AuthRequest", "protocol error");
    // Asked again here: another connection may have paired meanwhile.
    std::optional<Key32> owner;
    if (config_.ownerKey) owner = config_.ownerKey();
    if (owner && !constantTimeEqual(*owner, result_.peer.identityKey))
        return refuse<proto::AuthResult>(HandshakeError::NotOwner, "owned by another host");
    if (!owner && !haveIsk_)
        return refuse<proto::AuthResult>(HandshakeError::NotPaired, "no owner");
    if (!verifySignature(result_.peer.identityKey, signedData(kHostAuth, transcript_),
                         request.signature))
        return refuse<proto::AuthResult>(HandshakeError::BadSignature, "bad host signature");
    if (config_.busy && config_.busy(result_.peer.identityKey))
        return refuse<proto::AuthResult>(HandshakeError::Busy, "busy");
    if (haveIsk_) {
        if (!config_.storeOwner || !config_.storeOwner(result_.peer))
            return fail(HandshakeError::Storage, "cannot store the owner", "cannot store pairing");
        if (config_.gate) config_.gate->succeeded();
        result_.newlyPaired = true;
    }
    result_.keys = deriveKeys(transcript_, dh_, haveIsk_ ? &isk_ : nullptr);
    result_.keys.swapDirections();
    state_ = State::Done;
    result_.done = true;
    proto::AuthResult reply;
    reply.signature = toBytes(config_.self.identity.sign(signedData(kDisplayAuth, transcript_)));
    return {{encode(reply)}, true};
}

}  // namespace ed::crypto
