// SPDX-License-Identifier: GPL-3.0-only
#include "ed/discovery/device_cache.h"

#include <algorithm>
#include <map>

namespace ed::discovery {
namespace {

constexpr std::size_t kMaxAddresses = 8;

bool isInstanceName(const Name& n) {
    return n.size() == 4 && sameName({n.begin() + 1, n.end()}, serviceTypeName());
}

}  // namespace

DeviceCache::Instance* DeviceCache::find(const std::string& label) {
    for (auto& i : instances_)
        if (sameLabel(i.label, label)) return &i;
    return nullptr;
}

void DeviceCache::add(const Message& m, std::uint32_t source, std::uint64_t nowUs) {
    if (!m.isResponse() || (m.flags & (kOpcodeMask | kRcodeMask)) != 0) return;
    std::vector<const Record*> records;
    for (const auto* section : {&m.answers, &m.additionals})
        for (const auto& r : *section) records.push_back(&r);

    std::vector<std::string> touched, gone;
    const auto entry = [&](const std::string& label) -> Instance* {
        Instance* i = find(label);
        if (!i) {
            if (instances_.size() >= kMaxInstances) return nullptr;
            instances_.push_back({});
            i = &instances_.back();
            i->label = label;
        }
        i->seenUs = nowUs;
        touched.push_back(label);
        return i;
    };

    for (const Record* r : records) {
        if (r->type == kTypePtr && sameName(r->name, serviceTypeName()) &&
            isInstanceName(r->target)) {
            if (r->ttl == 0)
                gone.push_back(r->target.front());
            else
                entry(r->target.front());
        } else if (r->type == kTypeSrv && isInstanceName(r->name)) {
            if (r->ttl == 0) {
                gone.push_back(r->name.front());
            } else if (Instance* i = entry(r->name.front())) {
                i->host = r->target;
                i->info.port = r->port;
            }
        } else if (r->type == kTypeTxt && isInstanceName(r->name) && r->ttl != 0) {
            if (Instance* i = entry(r->name.front())) {
                const std::uint16_t port = i->info.port;
                ServiceInfo info;
                if (fromTxt(r->txt, info)) {
                    info.port = port;
                    i->info = std::move(info);
                    i->hasTxt = true;
                }
            }
        }
    }

    // Addresses: the A records of the SRV target, else whoever sent the response.
    for (const auto& label : touched) {
        Instance* i = find(label);
        if (!i || i->host.empty()) continue;
        std::vector<std::uint32_t> ips;
        for (const Record* r : records)
            if (r->type == kTypeA && r->ttl != 0 && r->address != 0 && sameName(r->name, i->host))
                ips.push_back(r->address);
        if (ips.empty() && source != 0) ips.push_back(source);
        for (const std::uint32_t ip : ips) {
            const auto at = std::find_if(i->addresses.begin(), i->addresses.end(),
                                         [ip](const Address& a) { return a.ip == ip; });
            if (at != i->addresses.end())
                at->seenUs = nowUs;
            else if (i->addresses.size() < kMaxAddresses)
                i->addresses.push_back({ip, nowUs});
        }
    }

    std::erase_if(instances_, [&gone](const Instance& i) {
        return std::any_of(gone.begin(), gone.end(),
                           [&i](const std::string& l) { return sameLabel(l, i.label); });
    });
}

void DeviceCache::expire(std::uint64_t nowUs) {
    const auto old = [nowUs](std::uint64_t seen) { return nowUs >= seen + kDeviceExpiryUs; };
    for (auto& i : instances_)
        std::erase_if(i.addresses, [&](const Address& a) { return old(a.seenUs); });
    std::erase_if(instances_, [&](const Instance& i) { return old(i.seenUs); });
}

std::vector<FoundDevice> DeviceCache::devices(const std::vector<Subnet>& local) {
    // A device that was renamed may still have its old instance around: the latest one counts.
    std::map<std::string, Instance*> byId;
    for (auto& i : instances_) {
        if (!i.hasTxt || i.host.empty() || i.addresses.empty()) continue;
        Instance*& slot = byId[i.info.id];
        if (!slot || slot->seenUs < i.seenUs) slot = &i;
    }
    std::vector<FoundDevice> out;
    for (auto& [id, i] : byId) {
        const auto score = [&](std::uint32_t ip) {
            const bool inSubnet = std::any_of(local.begin(), local.end(),
                                          [ip](const Subnet& s) { return s.contains(ip); });
            const bool linkLocal = (ip >> 16) == 0xA9FE;  // 169.254/16
            return (inSubnet ? 4 : 0) + (linkLocal ? 0 : 2) + (ip == i->chosen ? 1 : 0);
        };
        const auto best = std::max_element(
            i->addresses.begin(), i->addresses.end(),
            [&](const Address& a, const Address& b) { return score(a.ip) < score(b.ip); });
        i->chosen = best->ip;
        FoundDevice d;
        d.info = i->info;
        d.info.instance = i->label;
        d.address = i->chosen;
        out.push_back(std::move(d));
    }
    return out;
}

std::vector<Question> DeviceCache::missing() const {
    std::vector<Question> out;
    for (const auto& i : instances_) {
        Question q;
        q.name = instanceName(i.label);
        if (i.host.empty()) {
            q.type = kTypeSrv;
            out.push_back(q);
        }
        if (!i.hasTxt) {
            q.type = kTypeTxt;
            out.push_back(q);
        }
        if (!i.host.empty() && i.addresses.empty()) {
            q.name = i.host;
            q.type = kTypeA;
            out.push_back(q);
        }
        if (out.size() >= 8) break;  // keep the query small
    }
    return out;
}

}  // namespace ed::discovery
