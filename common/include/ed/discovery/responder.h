// SPDX-License-Identifier: GPL-3.0-only
// Protocol logic of the mDNS responder, without sockets or clocks: probing and announcing, answers
// to queries, name conflicts and goodbyes. ed::net::MdnsResponder drives it.
#pragma once

#include <cstdint>
#include <limits>
#include <optional>

#include "ed/discovery/service.h"

namespace ed::discovery {

inline constexpr std::uint16_t kMdnsPort = 5353;
inline constexpr std::uint32_t kRecordTtl = 120;
inline constexpr std::uint32_t kLegacyTtl = 10;  // RFC 6762 section 6.7

class ResponderLogic {
 public:
    static constexpr std::uint64_t kNever = std::numeric_limits<std::uint64_t>::max();

    enum class Action { None, SendProbe, SendAnnouncement };
    struct Reply {
        Message message;
        bool unicast = false;  // to the source of the query instead of the multicast group
    };

    explicit ResponderLogic(ServiceInfo info);

    // The registered service; `instance` is the label currently claimed, e.g. "name (2)".
    const ServiceInfo& info() const { return info_; }
    // True once probing succeeded; only then queries are answered.
    bool claimed() const { return phase_ != Phase::Probing; }

    // Begins (again) with three probes, 250 ms apart, followed by two announcements 1 s apart.
    void restart(std::uint64_t nowUs);
    // Replaces the service. A different name or id probes again, anything else is announced again.
    // True if the name changed, so the caller has to send a goodbye with the old data first.
    bool update(ServiceInfo info, std::uint64_t nowUs);

    std::uint64_t nextActionUs() const { return nextUs_; }
    // What to send now. Messages that carry an address are built per interface afterwards.
    Action tick(std::uint64_t nowUs);

    // Looks for name conflicts in any received message and restarts if necessary.
    void observe(const Message& message, std::uint64_t nowUs);

    // The messages for the interface with address `address` (host byte order).
    Message probe() const;
    Message announcement(std::uint32_t address, bool goodbye = false) const;
    // The announcement in the form a legacy querier accepts (its query id, short TTL).
    Message legacyNotice(std::uint16_t id, std::uint32_t address, bool goodbye) const;
    std::optional<Reply> answer(const Message& query, std::uint32_t address,
                                std::uint16_t sourcePort) const;

 private:
    enum class Phase { Probing, Announcing, Ready };

    Record ptr() const;
    Record metaPtr() const;
    Record srv() const;
    Record txt() const;
    Record a(std::uint32_t address) const;
    void announceAgain(std::uint64_t nowUs);

    ServiceInfo info_;
    std::string requested_;  // label without the conflict number
    int number_ = 1;
    Phase phase_ = Phase::Probing;
    int sent_ = 0;
    std::uint64_t nextUs_ = 0;
};

}  // namespace ed::discovery
