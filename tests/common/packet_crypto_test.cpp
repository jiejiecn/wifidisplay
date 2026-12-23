// SPDX-License-Identifier: GPL-3.0-only
// Sealed media packets through fragmenter and reassembler, with a stand-in cipher (AES-GCM itself
// is tested in tests/net).
#include <gtest/gtest.h>

#include <numeric>
#include <vector>

#include "ed/crypto/keys.h"
#include "ed/proto/fragmenter.h"
#include "ed/proto/reassembler.h"

using namespace ed::proto;

namespace {

using Bytes = std::vector<std::uint8_t>;

struct FakeCipher : IPacketCipher {
    bool failSeal = false;
    static std::array<std::uint8_t, 64> tagOf(std::uint64_t seq, std::span<const std::uint8_t> aad,
                                              std::span<const std::uint8_t> data) {
        std::uint8_t s[8];
        for (int i = 0; i < 8; ++i) s[i] = static_cast<std::uint8_t>(seq >> (8 * i));
        return ed::crypto::sha512({ed::crypto::ByteView(s), aad, data});
    }
    bool seal(std::uint64_t seq, std::span<const std::uint8_t> aad,
              std::span<const std::uint8_t> plain, std::span<std::uint8_t> out) override {
        if (failSeal || out.size() != plain.size() + 16) return false;
        for (std::size_t i = 0; i < plain.size(); ++i) out[i] = plain[i] ^ 0xA5;
        const auto tag = tagOf(seq, aad, out.first(plain.size()));
        std::copy_n(tag.begin(), 16, out.begin() + static_cast<std::ptrdiff_t>(plain.size()));
        return true;
    }
    bool open(std::uint64_t seq, std::span<const std::uint8_t> aad,
              std::span<const std::uint8_t> sealed, std::span<std::uint8_t> out) override {
        const auto tag = tagOf(seq, aad, sealed.first(out.size()));
        if (!std::equal(tag.begin(), tag.begin() + 16, sealed.end() - 16)) return false;
        for (std::size_t i = 0; i < out.size(); ++i) out[i] = sealed[i] ^ 0xA5;
        return true;
    }
};

Bytes frameOf(std::size_t n) {
    Bytes b(n);
    std::iota(b.begin(), b.end(), std::uint8_t{1});
    return b;
}

std::vector<Bytes> packetsOf(const Bytes& frame, std::uint32_t frameId, PacketEncryption* enc) {
    FragmentParams p{77, frameId, true};
    p.encryption = enc;
    std::vector<Bytes> out;
    const auto sink = [&](std::span<const std::uint8_t> s) {
        out.emplace_back(s.begin(), s.end());
    };
    EXPECT_EQ(fragment(frame, p, sink), FragmentError::None);
    return out;
}

ReassemblerConfig config(IPacketCipher* cipher) {
    ReassemblerConfig c;
    c.sessionId = 77;
    c.cipher = cipher;
    return c;
}

}  // namespace

TEST(SealedPackets, LayoutAndRoundTrip) {
    FakeCipher cipher;
    PacketEncryption enc{&cipher, 0};
    const Bytes frame = frameOf(3000);
    const auto packets = packetsOf(frame, 1, &enc);
    ASSERT_EQ(packets.size(), 3u);
    EXPECT_EQ(enc.nextSeq, 3u);
    EXPECT_EQ(packets[0].size(), 32u + 1384 + 16);
    EXPECT_EQ(packets[2].size(), 32u + (3000 - 2 * 1384) + 16);
    for (std::size_t i = 0; i < packets.size(); ++i) {
        const auto r = parse(packets[i]);
        ASSERT_TRUE(r.ok());
        EXPECT_EQ(r.header.headerLen, 32);
        EXPECT_TRUE(r.header.encrypted());
        EXPECT_EQ(readPacketSeq(packets[i]), i);
        EXPECT_LE(r.payload.size(), kMaxPayload);
    }
    Reassembler rx(config(&cipher));
    EXPECT_EQ(rx.push(packets[2]), PushResult::Accepted);
    EXPECT_EQ(rx.push(packets[0]), PushResult::Accepted);
    EXPECT_EQ(rx.push(packets[1]), PushResult::FrameCompleted);
    EXPECT_EQ(rx.pop()->data, frame);
    EXPECT_EQ(packetsOf(frame, 2, &enc).size(), 3u);
    EXPECT_EQ(enc.nextSeq, 6u);  // continues across frames
}

TEST(SealedPackets, TamperingAndReplayAreRejected) {
    FakeCipher cipher;
    PacketEncryption enc{&cipher, 0};
    const auto packets = packetsOf(frameOf(2000), 1, &enc);
    Reassembler rx(config(&cipher));
    // Header (frame id, timestamp, packetSeq), ciphertext and tag are all authenticated.
    for (const std::size_t at : {std::size_t{12}, std::size_t{20}, std::size_t{24}, std::size_t{32},
                                 packets[0].size() - 1}) {
        Bytes bad = packets[0];
        bad[at] ^= 1;
        EXPECT_EQ(rx.push(bad), PushResult::Malformed) << at;
    }
    EXPECT_EQ(rx.stats().authFailures, 5u);
    Bytes truncated(packets[0].begin(), packets[0].begin() + 40);
    EXPECT_EQ(rx.push(truncated), PushResult::Malformed);

    EXPECT_EQ(rx.push(packets[0]), PushResult::Accepted);
    EXPECT_EQ(rx.push(packets[0]), PushResult::Duplicate);
    EXPECT_EQ(rx.push(packets[1]), PushResult::FrameCompleted);
    EXPECT_EQ(rx.push(packets[1]), PushResult::Duplicate);
    EXPECT_EQ(rx.stats().replayedPackets, 2u);
    rx.reset();  // the window survives: old packets stay rejected
    EXPECT_EQ(rx.push(packets[0]), PushResult::Duplicate);
}

TEST(SealedPackets, PlainAndSealedSessionsDoNotMix) {
    FakeCipher cipher;
    PacketEncryption enc{&cipher, 0};
    const auto sealed = packetsOf(frameOf(10), 1, &enc);
    const auto plain = packetsOf(frameOf(10), 1, nullptr);
    Reassembler secure(config(&cipher));
    EXPECT_EQ(secure.push(plain[0]), PushResult::Malformed);
    EXPECT_EQ(secure.push(sealed[0]), PushResult::FrameCompleted);
    Reassembler open(config(nullptr));
    EXPECT_EQ(open.push(sealed[0]), PushResult::Malformed);
    EXPECT_EQ(open.push(plain[0]), PushResult::FrameCompleted);
}

TEST(SealedPackets, FrameAtTheSizeLimitAndSealFailure) {
    FakeCipher cipher;
    PacketEncryption enc{&cipher, 0};
    auto c = config(&cipher);
    c.maxFrameBytes = 100 * kMaxEncryptedChunk;
    Reassembler rx(c);
    for (const auto& p : packetsOf(frameOf(c.maxFrameBytes), 1, &enc)) rx.push(p);
    EXPECT_EQ(rx.stats().framesCompleted, 1u);

    cipher.failSeal = true;
    FragmentParams params{77, 2};
    params.encryption = &enc;
    int sent = 0;
    EXPECT_EQ(fragment(frameOf(10), params, [&](std::span<const std::uint8_t>) { ++sent; }),
              FragmentError::CipherFailed);
    EXPECT_EQ(sent, 0);
}

TEST(ReplayWindow, SlidesOver1024) {
    ReplayWindow w;
    EXPECT_TRUE(w.fresh(5));
    w.add(5);
    EXPECT_FALSE(w.fresh(5));
    EXPECT_TRUE(w.fresh(4));
    w.add(2000);
    EXPECT_FALSE(w.fresh(2000 - 1024));
    EXPECT_TRUE(w.fresh(2000 - 1023));
    w.add(2000 - 1023);
    EXPECT_FALSE(w.fresh(2000 - 1023));
    w.add(2001);  // slot of 977 is reused, 978 leaves nothing stale behind
    EXPECT_FALSE(w.fresh(977));
    EXPECT_TRUE(w.fresh(978));
    for (std::uint64_t s = 2002; s < 5000; ++s) {
        ASSERT_TRUE(w.fresh(s));
        w.add(s);
        ASSERT_FALSE(w.fresh(s));
    }
    w.add(1'000'000);
    EXPECT_TRUE(w.fresh(999'999));
    EXPECT_FALSE(w.fresh(4999));
}
