// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "ed/crypto/keys.h"

namespace ed::test {

inline std::vector<std::uint8_t> hex(std::string_view text) {
    const auto digit = [](char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; };
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i + 1 < text.size(); i += 2)
        out.push_back(static_cast<std::uint8_t>(digit(text[i]) * 16 + digit(text[i + 1])));
    return out;
}

template <std::size_t N>
std::array<std::uint8_t, N> hexArray(std::string_view text) {
    std::array<std::uint8_t, N> out{};
    const auto bytes = hex(text);
    for (std::size_t i = 0; i < N && i < bytes.size(); ++i) out[i] = bytes[i];
    return out;
}

inline crypto::Key32 key32(std::string_view text) { return hexArray<32>(text); }

// Deterministic "randomness" for tests: a different stream per seed.
inline crypto::RandomFn seededRandom(std::uint8_t seed) {
    return [seed, counter = std::uint32_t{0}](std::span<std::uint8_t> out) mutable {
        for (std::size_t i = 0; i < out.size();) {
            const std::uint8_t in[5] = {seed, static_cast<std::uint8_t>(counter),
                                        static_cast<std::uint8_t>(counter >> 8),
                                        static_cast<std::uint8_t>(counter >> 16),
                                        static_cast<std::uint8_t>(counter >> 24)};
            ++counter;
            const auto h = crypto::sha512({crypto::ByteView(in)});
            for (std::size_t k = 0; k < h.size() && i < out.size(); ++k) out[i++] = h[k];
        }
        return true;
    };
}

}  // namespace ed::test
