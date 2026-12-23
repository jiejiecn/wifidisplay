// SPDX-License-Identifier: GPL-3.0-only
// Trusted peers as a JSON file (docs/03-protocol.md sections 2.2 and 2.3). The Host keeps many
// displays; the Display keeps at most one, its owner (setOnly / only).
#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "ed/crypto/keys.h"

namespace ed::net {

struct TrustedPeer {
    std::string id;
    std::string name;
    crypto::Key32 publicKey{};
    std::int64_t firstPaired = 0;  // Unix seconds; add() fills 0 with now
    std::int64_t lastSeen = 0;     // Unix seconds
    std::string lastAddress;
};

// Thread safe. Every change is written at once; if writing fails the call returns false and
// nothing changes. A file with damaged content is backed up to <file>.bad and its readable entries
// are kept; a file that cannot be read is never overwritten (all changes fail).
class TrustStore {
 public:
    explicit TrustStore(std::filesystem::path file);

    std::vector<TrustedPeer> peers() const;
    std::optional<TrustedPeer> find(const std::string& id) const;
    // The first entry: the Display's owner.
    std::optional<TrustedPeer> only() const;
    // Replaces an entry with the same id.
    bool add(TrustedPeer peer);
    // Replaces the whole list with this peer.
    bool setOnly(TrustedPeer peer);
    // False if there is no such id.
    bool remove(const std::string& id);
    // Sets lastSeen to now and, unless empty, lastAddress.
    bool touch(const std::string& id, const std::string& address = {});

 private:
    void load();
    bool commit(std::vector<TrustedPeer> peers);

    mutable std::mutex mutex_;
    std::filesystem::path file_;
    std::vector<TrustedPeer> peers_;
    bool writable_ = true;
};

}  // namespace ed::net
