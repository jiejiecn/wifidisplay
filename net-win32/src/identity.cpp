// SPDX-License-Identifier: GPL-3.0-only
#include "ed/net/identity.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <system_error>

#include "base64.h"
#include "ed/net/random.h"
#include "ed/net/secret_store.h"
#include "ed/util/json_file.h"

namespace ed::net {
namespace {

namespace fs = std::filesystem;

// Random (version 4) UUID.
std::optional<std::string> newUuid() {
    std::uint8_t b[16];
    if (!randomBytes(b)) return std::nullopt;
    b[6] = static_cast<std::uint8_t>((b[6] & 0x0F) | 0x40);
    b[8] = static_cast<std::uint8_t>((b[8] & 0x3F) | 0x80);
    std::string out;
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out += '-';
        char hex[3];
        std::snprintf(hex, sizeof hex, "%02x", b[i]);
        out += hex;
    }
    return out;
}

std::optional<DeviceIdentity> parse(const nlohmann::json& file) {
    if (!file.is_object()) return std::nullopt;
    const auto id = file.find("id");
    const auto key = file.find("key");
    if (id == file.end() || !id->is_string() || key == file.end() || !key->is_string())
        return std::nullopt;
    const auto blob = detail::base64Decode(key->get_ref<const std::string&>());
    if (!blob || id->get_ref<const std::string&>().empty()) return std::nullopt;
    auto plain = unprotectSecret(*blob);
    if (!plain) return std::nullopt;
    std::optional<DeviceIdentity> result;
    crypto::Key32 seed{};
    if (plain->size() == seed.size()) {
        std::copy(plain->begin(), plain->end(), seed.begin());
        result.emplace(DeviceIdentity{id->get<std::string>(), crypto::Identity(seed)});
        crypto::wipe(seed);
    }
    crypto::wipe(*plain);
    return result;
}

}  // namespace

std::optional<DeviceIdentity> loadOrCreateIdentity(const fs::path& dir, std::string* error) {
    const auto fail = [error](const char* text) -> std::optional<DeviceIdentity> {
        if (error) *error = text;
        return std::nullopt;
    };
    try {
        const fs::path path = dir / "identity.json";
        fs::path bad = path;
        bad += ".bad";
        std::error_code ec;
        if (const auto json = util::loadJson(path)) {
            if (auto identity = parse(*json)) return identity;
            fs::rename(path, bad, ec);
            if (ec) return fail("cannot back up the damaged identity file");
        } else if (const bool exists = fs::exists(path, ec); ec || exists) {
            // loadJson renames what is not JSON; a file still there could not be read.
            return fail("cannot read the identity file");
        }

        const auto id = newUuid();
        auto key = crypto::Identity::generate(randomBytes);
        if (!id || !key) return fail("no randomness available");
        const auto blob = protectSecret(key->seed());
        if (!blob) return fail("cannot protect the identity key");
#ifndef _WIN32
        // There protectSecret() does not encrypt: the permissions keep the key private (ADR-008). The
        // directory is closed before the file is written.
        fs::create_directories(dir, ec);
        fs::permissions(dir, fs::perms::owner_all, ec);
        if (ec) return fail("cannot restrict the identity directory");
#endif
        if (!util::saveJson(path, {{"id", *id}, {"key", detail::base64Encode(*blob)}}))
            return fail("cannot write the identity file");
#ifndef _WIN32
        fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write, ec);
        if (ec) return fail("cannot restrict the identity file");
#endif
        return DeviceIdentity{*id, *key};
    } catch (...) {
        return fail("cannot load the identity");
    }
}

}  // namespace ed::net
