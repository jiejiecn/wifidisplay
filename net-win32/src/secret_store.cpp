// SPDX-License-Identifier: GPL-3.0-only
#include "ed/net/secret_store.h"

#include <windows.h>

#include <dpapi.h>

#include "ed/crypto/keys.h"

namespace ed::net {
namespace {

DATA_BLOB blobOf(std::span<const std::uint8_t> s) {
    return {static_cast<DWORD>(s.size()), const_cast<BYTE*>(s.data())};
}

std::vector<std::uint8_t> take(DATA_BLOB& out, bool secret) {
    std::vector<std::uint8_t> result(out.pbData, out.pbData + out.cbData);
    if (secret) crypto::wipe({out.pbData, out.cbData});
    LocalFree(out.pbData);
    return result;
}

}  // namespace

std::optional<std::vector<std::uint8_t>> protectSecret(std::span<const std::uint8_t> plain) {
    DATA_BLOB in = blobOf(plain);
    DATA_BLOB out{};
    if (!CryptProtectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return std::nullopt;
    return take(out, false);
}

std::optional<std::vector<std::uint8_t>> unprotectSecret(std::span<const std::uint8_t> blob) {
    DATA_BLOB in = blobOf(blob);
    DATA_BLOB out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                            &out))
        return std::nullopt;
    return take(out, true);
}

}  // namespace ed::net
