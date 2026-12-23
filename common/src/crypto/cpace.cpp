// SPDX-License-Identifier: GPL-3.0-only
#include "ed/crypto/cpace.h"

#include <algorithm>

#include "monocypher.h"

namespace ed::crypto {
namespace {

constexpr std::string_view kDsi = "CPace255";
constexpr std::string_view kDsiIsk = "CPace255_ISK";
constexpr std::size_t kHashBlock = 128;  // SHA-512

std::size_t prefixedSize(std::size_t n) {
    std::size_t bytes = 1;
    for (std::size_t v = n; v >= 128; v >>= 7) ++bytes;
    return bytes + n;
}

void appendLv(std::vector<std::uint8_t>& out, ByteView value) {
    std::size_t n = value.size();
    do {
        const auto low = static_cast<std::uint8_t>(n & 0x7F);
        n >>= 7;
        out.push_back(n != 0 ? static_cast<std::uint8_t>(low | 0x80) : low);
    } while (n != 0);
    out.insert(out.end(), value.begin(), value.end());
}

// out = a - b over 256 bits, returns the borrow. Constant time.
unsigned subtract(Key32& out, const Key32& a, const Key32& b) {
    unsigned borrow = 0;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const unsigned d = 0x100u + a[i] - b[i] - borrow;
        out[i] = static_cast<std::uint8_t>(d);
        borrow = 1u - (d >> 8);
    }
    return borrow;
}

// out = flag ? a : out, flag being 0 or 1. Constant time.
void select(Key32& out, const Key32& a, unsigned flag) {
    const auto mask = static_cast<std::uint8_t>(0u - flag);
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = static_cast<std::uint8_t>((out[i] & ~mask) | (a[i] & mask));
}

}  // namespace

std::vector<std::uint8_t> cpaceGeneratorString(ByteView prs, ByteView ci, ByteView sid) {
    const std::size_t used = 1 + prefixedSize(prs.size()) + prefixedSize(kDsi.size());
    const std::vector<std::uint8_t> zpad(used < kHashBlock ? kHashBlock - used : 0, 0);
    std::vector<std::uint8_t> out;
    appendLv(out, bytesOf(kDsi));
    appendLv(out, prs);
    appendLv(out, zpad);
    appendLv(out, ci);
    appendLv(out, sid);
    return out;
}

namespace detail {

// Monocypher's crypto_elligator_map only reads 254 bits. The map gives the same point for r and -r,
// so a field element with bit 254 set is replaced by p - r, which is below 2^254.
Key32 mapToCurve(const Key32& bytes) {
    Key32 p;
    p.fill(0xFF);
    p[0] = 0xED;
    p[31] = 0x7F;
    Key32 u = bytes;
    u[31] &= 0x7F;
    Key32 reduced;
    const unsigned below = subtract(reduced, u, p);
    select(u, reduced, 1u - below);
    Key32 negated;
    subtract(negated, p, u);
    select(u, negated, (u[31] >> 6) & 1u);
    Key32 out;
    crypto_elligator_map(out.data(), u.data());
    wipe(u);
    wipe(reduced);
    wipe(negated);
    return out;
}

}  // namespace detail

Key32 cpaceGenerator(ByteView prs, ByteView ci, ByteView sid) {
    std::vector<std::uint8_t> input = cpaceGeneratorString(prs, ci, sid);
    Hash512 hash = sha512({input});
    Key32 u;
    std::copy_n(hash.begin(), u.size(), u.begin());
    const Key32 g = detail::mapToCurve(u);
    wipe(input);
    wipe(hash);
    wipe(u);
    return g;
}

Key32 cpaceShare(const Key32& scalar, const Key32& generator) {
    Key32 out;
    crypto_x25519(out.data(), scalar.data(), generator.data());
    return out;
}

Hash512 cpaceIsk(ByteView sid, const Key32& k, const Key32& ya, ByteView ada, const Key32& yb,
                 ByteView adb) {
    std::vector<std::uint8_t> input;
    appendLv(input, bytesOf(kDsiIsk));
    appendLv(input, sid);
    appendLv(input, k);
    appendLv(input, ya);
    appendLv(input, ada);
    appendLv(input, yb);
    appendLv(input, adb);
    const Hash512 isk = sha512({input});
    wipe(input);
    return isk;
}

}  // namespace ed::crypto
