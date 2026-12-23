// SPDX-License-Identifier: GPL-3.0-only
// DPAPI protection of secrets at rest for the current user (ADR-004). macOS does not encrypt them: there
// the file permissions protect identity.json (ADR-008).
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ed::net {

// nullopt on failure. unprotect() fails for data of another user or machine, or if damaged. The
// caller wipes returned plaintext (ed::crypto::wipe).
std::optional<std::vector<std::uint8_t>> protectSecret(std::span<const std::uint8_t> plain);
std::optional<std::vector<std::uint8_t>> unprotectSecret(std::span<const std::uint8_t> blob);

}  // namespace ed::net
