// SPDX-License-Identifier: GPL-3.0-only
// This device's permanent identity, stored in identity.json (ADR-004): device id (UUID) and the
// Ed25519 seed, DPAPI protected and base64. The device name is not part of it.
#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "ed/crypto/keys.h"

namespace ed::net {

struct DeviceIdentity {
    std::string deviceId;  // lower case UUID
    crypto::Identity key;
};

// Loads <dir>/identity.json, creating it (and the directory) when missing. A damaged file, or one
// this user cannot decrypt, is renamed to identity.json.bad and replaced by a new identity. nullopt
// (with *error, if given) when the file cannot be read or written; it is then left alone.
std::optional<DeviceIdentity> loadOrCreateIdentity(const std::filesystem::path& dir,
                                                   std::string* error = nullptr);

}  // namespace ed::net
