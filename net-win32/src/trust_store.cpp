// SPDX-License-Identifier: GPL-3.0-only
#include "ed/net/trust_store.h"

#include <algorithm>
#include <chrono>
#include <system_error>

#include "base64.h"
#include "ed/util/json_file.h"

namespace ed::net {
namespace {

namespace fs = std::filesystem;

std::int64_t unixNow() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

std::optional<TrustedPeer> parse(const nlohmann::json& j) {
    try {
        TrustedPeer p;
        p.id = j.at("id").get<std::string>();
        p.name = j.at("name").get<std::string>();
        const auto key = detail::base64Decode(j.at("key").get<std::string>());
        if (p.id.empty() || !key || key->size() != p.publicKey.size()) return std::nullopt;
        std::copy(key->begin(), key->end(), p.publicKey.begin());
        p.firstPaired = j.value("firstPaired", std::int64_t{0});
        p.lastSeen = j.value("lastSeen", std::int64_t{0});
        p.lastAddress = j.value("lastAddress", std::string{});
        return p;
    } catch (const nlohmann::json::exception&) {
        return std::nullopt;
    }
}

auto withId(std::vector<TrustedPeer>& peers, const std::string& id) {
    return std::find_if(peers.begin(), peers.end(),
                        [&](const TrustedPeer& p) { return p.id == id; });
}

}  // namespace

TrustStore::TrustStore(fs::path file) : file_(std::move(file)) { load(); }

void TrustStore::load() {
    const auto json = util::loadJson(file_);
    std::error_code ec;
    if (!json) {
        // Missing, or renamed by loadJson because it is not JSON: start empty.
        const bool exists = fs::exists(file_, ec);
        writable_ = !ec && !exists;
        return;
    }
    bool damaged = !json->is_array();
    if (!damaged) {
        for (const auto& entry : *json) {
            auto peer = parse(entry);
            if (peer && withId(peers_, peer->id) == peers_.end())
                peers_.push_back(std::move(*peer));
            else
                damaged = true;
        }
    }
    if (damaged) {
        fs::path bad = file_;
        bad += ".bad";
        fs::copy_file(file_, bad, fs::copy_options::overwrite_existing, ec);
        if (ec) writable_ = false;
    }
}

bool TrustStore::commit(std::vector<TrustedPeer> peers) {
    if (!writable_) return false;
    nlohmann::json list = nlohmann::json::array();
    for (const auto& p : peers)
        list.push_back({{"id", p.id},
                        {"name", p.name},
                        {"key", detail::base64Encode(p.publicKey)},
                        {"firstPaired", p.firstPaired},
                        {"lastSeen", p.lastSeen},
                        {"lastAddress", p.lastAddress}});
    if (!util::saveJson(file_, list)) return false;
    peers_ = std::move(peers);
    return true;
}

std::vector<TrustedPeer> TrustStore::peers() const {
    std::lock_guard lock(mutex_);
    return peers_;
}

std::optional<TrustedPeer> TrustStore::find(const std::string& id) const {
    std::lock_guard lock(mutex_);
    for (const auto& p : peers_)
        if (p.id == id) return p;
    return std::nullopt;
}

std::optional<TrustedPeer> TrustStore::only() const {
    std::lock_guard lock(mutex_);
    if (peers_.empty()) return std::nullopt;
    return peers_.front();
}

bool TrustStore::add(TrustedPeer peer) {
    if (peer.id.empty()) return false;
    std::lock_guard lock(mutex_);
    if (peer.firstPaired == 0) peer.firstPaired = unixNow();
    auto next = peers_;
    const auto it = withId(next, peer.id);
    if (it != next.end())
        *it = std::move(peer);
    else
        next.push_back(std::move(peer));
    return commit(std::move(next));
}

bool TrustStore::setOnly(TrustedPeer peer) {
    if (peer.id.empty()) return false;
    std::lock_guard lock(mutex_);
    if (peer.firstPaired == 0) peer.firstPaired = unixNow();
    return commit({std::move(peer)});
}

bool TrustStore::remove(const std::string& id) {
    std::lock_guard lock(mutex_);
    auto next = peers_;
    const auto it = withId(next, id);
    if (it == next.end()) return false;
    next.erase(it);
    return commit(std::move(next));
}

bool TrustStore::touch(const std::string& id, const std::string& address) {
    std::lock_guard lock(mutex_);
    auto next = peers_;
    const auto it = withId(next, id);
    if (it == next.end()) return false;
    it->lastSeen = unixNow();
    if (!address.empty()) it->lastAddress = address;
    return commit(std::move(next));
}

}  // namespace ed::net
