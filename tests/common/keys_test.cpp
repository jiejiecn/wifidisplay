// SPDX-License-Identifier: GPL-3.0-only
#include "ed/crypto/keys.h"

#include <gtest/gtest.h>

#include "crypto_test_util.h"
#include "ed/crypto/sealer.h"
#include "monocypher.h"

using namespace ed::crypto;
using ed::test::hex;
using ed::test::hexArray;
using ed::test::key32;

// RFC 4231 test case 1.
TEST(Keys, HmacSha512) {
    const std::vector<std::uint8_t> key(20, 0x0B);
    EXPECT_EQ(hmacSha512(key, bytesOf("Hi There")),
              hexArray<64>("87aa7cdea5ef619d4ff0b4241a1d6cb02379f4e2ce4ec2787ad0b30545e17cde"
                           "daa833b7d6b8a702038b274eaea3f4e4be9d914eeb61f1702e696c203a126854"));
}

// Inputs of RFC 5869 test case 1 with SHA-512 (the RFC has SHA-256 only); expected values computed
// with Python: prk = hmac.new(salt, ikm, sha512).digest(), T(i) = hmac.new(prk, T(i-1) + info +
// bytes([i]), sha512).digest().
TEST(Keys, HkdfSha512) {
    const std::vector<std::uint8_t> ikm(22, 0x0B);
    const auto salt = hex("000102030405060708090a0b0c");
    const auto info = hex("f0f1f2f3f4f5f6f7f8f9");
    const auto prk = hkdfExtract(salt, ikm);
    EXPECT_EQ(prk,
              hexArray<64>("665799823737ded04a88e47e54a5890bb2c3d247c7a4254a8e61350723590a26"
                           "c36238127d8661b88cf80ef802d57e2f7cebcf1e00e083848be19929c61b4237"));
    std::vector<std::uint8_t> okm(82);
    ASSERT_TRUE(hkdfExpand(prk, info, okm));
    EXPECT_EQ(okm, hex("832390086cda71fb47625bb5ceb168e4c8e26a1a16ed34d9fc7fe92c14815793"
                       "38da362cb8d9f925d7cbcce0dff7098769cf15959867d571c1715450cb530137"
                       "be3fb62f3cf32b84feba8f1eb1b563e20d97"));
    std::vector<std::uint8_t> none, tooLong(255 * 64 + 1);
    EXPECT_FALSE(hkdfExpand(prk, info, none));
    EXPECT_FALSE(hkdfExpand(prk, info, tooLong));
}

// RFC 8032 section 7.1, test 1.
TEST(Keys, Ed25519) {
    const Identity id(key32("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60"));
    EXPECT_EQ(id.publicKey(),
              key32("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"));
    const auto sig = id.sign({});
    EXPECT_EQ(sig, hexArray<64>("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
                                "5fb8821590a33bacc61e39701cf9b46b"
                                "d25bf5f0595bbe24655141438e7a100b"));
    EXPECT_TRUE(verifySignature(id.publicKey(), {}, sig));
    EXPECT_FALSE(verifySignature(id.publicKey(), bytesOf("x"), sig));
    auto bad = sig;
    bad[3] ^= 1;
    EXPECT_FALSE(verifySignature(id.publicKey(), {}, bad));
    EXPECT_FALSE(verifySignature(id.publicKey(), {}, ByteView(sig).first(63)));
}

TEST(Keys, X25519AgreementAndZero) {
    const auto random = ed::test::seededRandom(9);
    Key32 a{}, b{};
    ASSERT_TRUE(random(a) && random(b));
    EXPECT_EQ(x25519(a, x25519PublicKey(b)), x25519(b, x25519PublicKey(a)));
    EXPECT_FALSE(x25519(a, Key32{}));
}

TEST(Keys, ConstantTimeEqualAndWipe) {
    EXPECT_TRUE(constantTimeEqual(bytesOf("abc"), bytesOf("abc")));
    EXPECT_FALSE(constantTimeEqual(bytesOf("abc"), bytesOf("abd")));
    EXPECT_FALSE(constantTimeEqual(bytesOf("abc"), bytesOf("ab")));
    Key32 k;
    k.fill(7);
    wipe(k);
    EXPECT_EQ(k, Key32{});
}

// The AEAD under Sealer is the standard XChaCha20-Poly1305 (draft-irtf-cfrg-xchacha-03, A.3.1), so
// another implementation (Android) interoperates.
TEST(Sealer, AeadIsStandardXChaCha20Poly1305) {
    const auto key = hex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
    const auto nonce = hex("404142434445464748494a4b4c4d4e4f5051525354555657");
    const auto aad = hex("50515253c0c1c2c3c4c5c6c7");
    const std::string_view plain =
        "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the "
        "future, sunscreen would be it.";
    std::vector<std::uint8_t> out(plain.size());
    std::array<std::uint8_t, 16> tag{};
    crypto_aead_lock(out.data(), tag.data(), key.data(), nonce.data(), aad.data(), aad.size(),
                     reinterpret_cast<const std::uint8_t*>(plain.data()), plain.size());
    EXPECT_EQ(std::vector<std::uint8_t>(out.begin(), out.begin() + 16),
              hex("bd6d179d3e83d43b9576579493c0e939"));
    EXPECT_EQ(tag, hexArray<16>("c0875924c1c7987947deafd8780acf49"));
}

TEST(Sealer, CounterNoncesAndFailures) {
    Key32 key;
    key.fill(0x42);
    Sealer tx(key);
    const auto a = tx.seal(bytesOf("hello"));
    const auto b = tx.seal(bytesOf("hello"));
    EXPECT_EQ(a.size(), 5u + kSealTagBytes);
    EXPECT_NE(a, b);

    // Frame 1 uses the counter as little-endian nonce.
    std::array<std::uint8_t, 24> nonce{};
    nonce[0] = 1;
    std::vector<std::uint8_t> plain(5);
    EXPECT_EQ(crypto_aead_unlock(plain.data(), b.data() + 5, key.data(), nonce.data(), nullptr, 0,
                                 b.data(), 5),
              0);

    Sealer rx(key);
    EXPECT_EQ(rx.open(a), std::vector<std::uint8_t>(plain));
    EXPECT_EQ(rx.open(b), std::vector<std::uint8_t>(plain));
    EXPECT_FALSE(rx.open(b));  // repeated
    EXPECT_FALSE(rx.open(tx.seal(bytesOf("later"))));  // the first failure is final

    Sealer reordered(key);
    EXPECT_FALSE(reordered.open(b));
    Sealer tampered(key);
    auto bad = a;
    bad[0] ^= 1;
    EXPECT_FALSE(tampered.open(bad));
    Sealer shortFrame(key);
    EXPECT_FALSE(shortFrame.open(ByteView(a).first(15)));
}
