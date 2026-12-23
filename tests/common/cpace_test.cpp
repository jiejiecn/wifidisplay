// SPDX-License-Identifier: GPL-3.0-only
// draft-irtf-cfrg-cpace-14, appendix B.1 (X25519 / SHA-512).
#include "ed/crypto/cpace.h"

#include <gtest/gtest.h>

#include "crypto_test_util.h"

using namespace ed::crypto;
using ed::test::hex;
using ed::test::key32;

namespace {

const auto kPrs = hex("50617373776f7264");
const auto kCi = hex("6f630b425f726573706f6e6465720b415f696e69746961746f72");
const auto kSid = hex("7e4b4791d6a8ef019b936c79fb7f2c57");
const auto kG = key32("64e8099e3ea682cfdc5cb665c057ebb514d06bf23ebc9f743b51b82242327074");
const auto kYaScalar = key32("21b4f4bd9e64ed355c3eb676a28ebedaf6d8f17bdc365995b319097153044080");
const auto kYbScalar = key32("848b0779ff415f0af4ea14df9dd1d3c29ac41d836c7808896c4eba19c51ac40a");
const auto kYa = key32("1b02dad6dbd29a07b6d28c9e04cb2f184f0734350e32bb7e62ff9dbcfdb63d15");
const auto kYb = key32("20cda5955f82c4931545bcbf40758ce1010d7db4db2a907013d79c7a8fcf957f");
const auto kK = key32("f97fdfcfff1c983ed6283856a401de3191ca919902b323c5f950c9703df7297a");

}  // namespace

TEST(Cpace, GeneratorString) {
    std::string expected = "0843506163653235350850617373776f72646d";
    expected += std::string(2 * 109, '0');
    expected += "1a6f630b425f726573706f6e6465720b415f696e69746961746f72";
    expected += "107e4b4791d6a8ef019b936c79fb7f2c57";
    const auto s = cpaceGeneratorString(kPrs, kCi, kSid);
    EXPECT_EQ(s.size(), 172u);
    EXPECT_EQ(s, hex(expected));
    const auto h = sha512({s});
    EXPECT_EQ(std::vector<std::uint8_t>(h.begin(), h.begin() + 32),
              hex("92806dc608984dbf4e4aae478c6ec453ae979cc01ecc1a2a7cf49f5cee56551b"));
}

TEST(Cpace, CalculateGenerator) { EXPECT_EQ(cpaceGenerator(kPrs, kCi, kSid), kG); }

// Field elements the B.1 vector does not reach (bit 254 set, not reduced). Expected values from a
// direct Python implementation of RFC 9380 map_to_curve_elligator2 (curve25519, Z = 2).
TEST(Cpace, MapToCurveWholeFieldRange) {
    const struct {
        const char* u;
        const char* x;
    } cases[] = {
        {"0500000000000000000000000000000000000000000000000000000000000040",
         "2e61730c25d2649cd76ed91c43893419e7b55b36c750224dc679ed96cd319448"},
        {"eaffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
         "55c4aea1bc86f21aca6b28afa1bc86f21aca6b28afa1bc86f21aca6b28afa13c"},
        {"efffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
         "b349328ee3388ee3388ee3388ee3388ee3388ee3388ee3388ee3388ee3388e63"},
        {"ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
         "1e5942dd97c756040d27755f1e5b11349cd47d796c45d07052f7e5b11541c349"},
        {"0000000000000000000000000000000000000000000000000000000000000040",
         "bcf24d5555555555555555555555555555555555555555555555555555555555"},
        {"ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff3f",
         "80e5132b658f7f451b2b658f7f451b2b658f7f451b2b658f7f451b2b658f7f45"},
    };
    for (const auto& c : cases) EXPECT_EQ(detail::mapToCurve(key32(c.u)), key32(c.x)) << c.u;
}

TEST(Cpace, MessagesAndSharedPoint) {
    EXPECT_EQ(cpaceShare(kYaScalar, kG), kYa);
    EXPECT_EQ(cpaceShare(kYbScalar, kG), kYb);
    EXPECT_EQ(cpaceSharedPoint(kYaScalar, kYb), kK);
    EXPECT_EQ(cpaceSharedPoint(kYbScalar, kYa), kK);
}

TEST(Cpace, IskInitiatorResponder) {
    const auto isk = cpaceIsk(kSid, kK, kYa, bytesOf("ADa"), kYb, bytesOf("ADb"));
    EXPECT_EQ(std::vector<std::uint8_t>(isk.begin(), isk.end()),
              hex("a051ee5ee2499d16da3f69f430218b8ea94a18a45b67f9e86495b382c33d14a5"
                  "c38cecc0cc834f960e39e0d1bf7d76b9ef5d54eecc5e0f386c97ad12da8c3d5f"));
}

// B.1.10: low order points, including non-canonical ones and bit 255 set.
TEST(Cpace, LowOrderAndNonCanonicalPoints) {
    const auto s = key32("af46e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449aff");
    const char* const u[] = {
        "0000000000000000000000000000000000000000000000000000000000000000",
        "0100000000000000000000000000000000000000000000000000000000000000",
        "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
        "e0eb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b800",
        "5f9c95bca3508c24b1d0b1559c83ef5b04445cc4581c8e86d8224eddd09f1157",
        "edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
        "daffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
        "eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
        "dbffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
        "d9ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
        "cdeb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b880",
        "4c9c95bca3508c24b1d0b1559c83ef5b04445cc4581c8e86d8224eddd09f11d7",
    };
    const char* const q[] = {
        nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
        "d8e2c776bbacd510d09fd9278b7edcd25fc5ae9adfba3b6e040e8d3b71b21806",
        nullptr,
        "c85c655ebe8be44ba9c0ffde69f2fe10194458d137f09bbff725ce58803cdb38",
        "db64dafa9b8fdd136914e61461935fe92aa372cb056314e1231bc4ec12417456",
        "e062dcd5376d58297be2618c7498f55baa07d7e03184e8aada20bca28888bf7a",
        "993c6ad11c4c29da9a56f7691fd0ff8d732e49de6250b6c2e80003ff4629a175",
    };
    for (int i = 0; i < 12; ++i) {
        const auto k = cpaceSharedPoint(s, key32(u[i]));
        if (q[i]) {
            ASSERT_TRUE(k) << i;
            EXPECT_EQ(*k, key32(q[i])) << i;
        } else {
            EXPECT_FALSE(k) << "u" << i << " must abort";
        }
    }
}
