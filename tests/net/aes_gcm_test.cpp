// SPDX-License-Identifier: GPL-3.0-only
#include "ed/net/aes_gcm.h"

#include <gtest/gtest.h>

#include <numeric>

#include "../common/crypto_test_util.h"
#include "ed/net/random.h"
#include "ed/proto/fragmenter.h"
#include "ed/proto/reassembler.h"

using ed::net::AesGcm;
using ed::test::hex;
using ed::test::hexArray;

namespace {
using Bytes = std::vector<std::uint8_t>;
}

// NIST / McGrew-Viega GCM test case 4 (AES-128, with AAD): key feffe992..., IV cafebabe ||
// facedbaddecaf888, the latter as the little-endian packetSeq.
TEST(AesGcm, NistKnownAnswer) {
    const auto cipher =
        AesGcm::create(hexArray<20>("feffe9928665731c6d6a8f9467308308cafebabe"));
    ASSERT_TRUE(cipher);
    constexpr std::uint64_t kSeq = 0x88f8cadeaddbcefaULL;
    const auto plain = hex(
        "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
        "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39");
    const auto aad = hex("feedfacedeadbeeffeedfacedeadbeefabaddad2");
    Bytes out(plain.size() + 16);
    ASSERT_TRUE(cipher->seal(kSeq, aad, plain, out));
    EXPECT_EQ(out, hex("42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e"
                       "21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091"
                       "5bc94fbc3221a5db94fae95ae7121a47"));
    Bytes back(plain.size());
    ASSERT_TRUE(cipher->open(kSeq, aad, out, back));
    EXPECT_EQ(back, plain);
    EXPECT_FALSE(cipher->open(kSeq + 1, aad, out, back));
    auto badAad = aad;
    badAad[0] ^= 1;
    EXPECT_FALSE(cipher->open(kSeq, badAad, out, back));
    for (const std::size_t at : {std::size_t{0}, plain.size() - 1, plain.size(), out.size() - 1}) {
        auto bad = out;
        bad[at] ^= 0x80;
        EXPECT_FALSE(cipher->open(kSeq, aad, bad, back)) << at;
    }
    EXPECT_FALSE(cipher->seal(kSeq, aad, plain, back));  // wrong output size
}

// Test case 1: empty plaintext and AAD with a zero key and IV.
TEST(AesGcm, EmptyInput) {
    const auto cipher = AesGcm::create({});
    ASSERT_TRUE(cipher);
    Bytes tag(16);
    ASSERT_TRUE(cipher->seal(0, {}, {}, tag));
    EXPECT_EQ(tag, hex("58e2fccefa7e3061367f1d57a4e7455a"));
    EXPECT_TRUE(cipher->open(0, {}, tag, {}));
    tag[0] ^= 1;
    EXPECT_FALSE(cipher->open(0, {}, tag, {}));
}

TEST(AesGcm, SealedStreamThroughReassembler) {
    ed::crypto::MediaKey key{};
    ASSERT_TRUE(ed::net::randomBytes(key));
    const auto tx = AesGcm::create(key);
    const auto rx = AesGcm::create(key);
    ASSERT_TRUE(tx && rx);
    ed::proto::ReassemblerConfig config;
    config.sessionId = 9;
    config.cipher = rx.get();
    ed::proto::Reassembler reassembler(config);
    ed::proto::PacketEncryption enc{tx.get(), 0};
    Bytes frame(100'000);
    std::iota(frame.begin(), frame.end(), std::uint8_t{0});
    for (std::uint32_t id = 1; id <= 20; ++id) {
        ed::proto::FragmentParams p{9, id, id == 1};
        p.encryption = &enc;
        std::vector<Bytes> packets;
        ASSERT_EQ(ed::proto::fragment(frame, p,
                                      [&](std::span<const std::uint8_t> s) {
                                          packets.emplace_back(s.begin(), s.end());
                                      }),
                  ed::proto::FragmentError::None);
        for (const auto& packet : packets) reassembler.push(packet);
        const auto done = reassembler.pop();
        ASSERT_TRUE(done);
        ASSERT_EQ(done->data, frame);
        EXPECT_EQ(reassembler.push(packets.back()), ed::proto::PushResult::Duplicate);
    }
    EXPECT_EQ(reassembler.stats().authFailures, 0u);
}
