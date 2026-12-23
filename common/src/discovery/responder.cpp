// SPDX-License-Identifier: GPL-3.0-only
#include "ed/discovery/responder.h"

#include <algorithm>

namespace ed::discovery {
namespace {

constexpr std::uint64_t kProbeIntervalUs = 250'000;
constexpr std::uint64_t kAnnounceIntervalUs = 1'000'000;
constexpr std::uint64_t kTieBreakDelayUs = 1'000'000;
constexpr std::uint64_t kConflictBackoffUs = 5'000'000;  // RFC 6762 section 8.1
constexpr int kProbes = 3;
constexpr int kAnnouncements = 2;
constexpr int kConflictsBeforeBackoff = 15;

std::string requestedLabel(const ServiceInfo& info) {
    return instanceLabel(info.instance.empty() ? info.name : info.instance);
}

void makeLegacy(Record& r) {
    r.ttl = std::min(r.ttl, kLegacyTtl);
    r.cacheFlush = false;
}

}  // namespace

ResponderLogic::ResponderLogic(ServiceInfo info) : info_(std::move(info)) {
    requested_ = requestedLabel(info_);
    info_.instance = requested_;
}

void ResponderLogic::restart(std::uint64_t nowUs) {
    phase_ = Phase::Probing;
    sent_ = 0;
    nextUs_ = nowUs;
}

void ResponderLogic::announceAgain(std::uint64_t nowUs) {
    if (phase_ == Phase::Probing) return;
    phase_ = Phase::Announcing;
    sent_ = 0;
    nextUs_ = nowUs;
}

bool ResponderLogic::update(ServiceInfo info, std::uint64_t nowUs) {
    const std::string requested = requestedLabel(info);
    const bool renamed = requested != requested_ || info.id != info_.id;
    if (renamed) {
        requested_ = requested;
        number_ = 1;
        info.instance = requested;
    } else {
        info.instance = info_.instance;
    }
    const bool changed = info != info_;
    info_ = std::move(info);
    if (renamed)
        restart(nowUs);
    else if (changed)
        announceAgain(nowUs);
    return renamed;
}

ResponderLogic::Action ResponderLogic::tick(std::uint64_t nowUs) {
    if (nowUs < nextUs_) return Action::None;
    if (phase_ == Phase::Probing) {
        if (sent_ < kProbes) {
            ++sent_;
            nextUs_ = nowUs + kProbeIntervalUs;
            return Action::SendProbe;
        }
        phase_ = Phase::Announcing;
        sent_ = 0;
    }
    if (phase_ == Phase::Announcing) {
        if (++sent_ >= kAnnouncements) {
            phase_ = Phase::Ready;
            nextUs_ = kNever;
        } else {
            nextUs_ = nowUs + kAnnounceIntervalUs;
        }
        return Action::SendAnnouncement;
    }
    return Action::None;
}

void ResponderLogic::observe(const Message& m, std::uint64_t nowUs) {
    const Name own = instanceName(info_.instance);
    const Name host = hostName(hostLabel(info_.id));
    if (!m.isResponse()) {
        // Simultaneous probe (RFC 6762 section 8.2): the lexicographically later data wins.
        if (phase_ != Phase::Probing) return;
        for (const auto& r : m.authorities) {
            if (r.type != kTypeSrv || !sameName(r.name, own) || sameName(r.target, host)) continue;
            if (r.target.empty() || r.target.front() < host.front()) continue;
            restart(nowUs + kTieBreakDelayUs);
            return;
        }
        return;
    }
    bool conflict = false;
    for (const auto* section : {&m.answers, &m.additionals}) {
        for (const auto& r : *section) {
            if (r.ttl == 0 || !sameName(r.name, own)) continue;
            if (r.type == kTypeSrv && !sameName(r.target, host)) conflict = true;
            if (r.type == kTypeTxt) {
                ServiceInfo other;
                if (fromTxt(r.txt, other) && other.id != info_.id) conflict = true;
            }
        }
    }
    if (!conflict) return;
    ++number_;
    info_.instance = instanceLabel(requested_, number_);
    restart(number_ > kConflictsBeforeBackoff ? nowUs + kConflictBackoffUs : nowUs);
}

Record ResponderLogic::ptr() const {
    Record r;
    r.name = serviceTypeName();
    r.type = kTypePtr;
    r.ttl = kRecordTtl;
    r.target = instanceName(info_.instance);
    return r;
}

Record ResponderLogic::metaPtr() const {
    Record r;
    r.name = metaQueryName();
    r.type = kTypePtr;
    r.ttl = kRecordTtl;
    r.target = serviceTypeName();
    return r;
}

Record ResponderLogic::srv() const {
    Record r;
    r.name = instanceName(info_.instance);
    r.type = kTypeSrv;
    r.cacheFlush = true;
    r.ttl = kRecordTtl;
    r.port = info_.port;
    r.target = hostName(hostLabel(info_.id));
    return r;
}

Record ResponderLogic::txt() const {
    Record r;
    r.name = instanceName(info_.instance);
    r.type = kTypeTxt;
    r.cacheFlush = true;
    r.ttl = kRecordTtl;
    r.txt = toTxt(info_);
    return r;
}

Record ResponderLogic::a(std::uint32_t address) const {
    Record r;
    r.name = hostName(hostLabel(info_.id));
    r.type = kTypeA;
    r.cacheFlush = true;
    r.ttl = kRecordTtl;
    r.address = address;
    return r;
}

Message ResponderLogic::probe() const {
    Message m;
    Question q;
    q.name = instanceName(info_.instance);
    q.type = kTypeAny;
    m.questions.push_back(std::move(q));
    Record proposed = srv();
    proposed.cacheFlush = false;
    m.authorities.push_back(std::move(proposed));
    return m;
}

Message ResponderLogic::announcement(std::uint32_t address, bool goodbye) const {
    Message m;
    m.flags = kFlagResponse | kFlagAuthoritative;
    m.answers = {ptr(), srv(), txt(), a(address)};
    if (goodbye)
        for (auto& r : m.answers) r.ttl = 0;
    return m;
}

Message ResponderLogic::legacyNotice(std::uint16_t id, std::uint32_t address, bool goodbye) const {
    Message m = announcement(address, goodbye);
    m.id = id;
    for (auto& r : m.answers) makeLegacy(r);
    return m;
}

std::optional<ResponderLogic::Reply> ResponderLogic::answer(const Message& query,
                                                            std::uint32_t address,
                                                            std::uint16_t sourcePort) const {
    if (!claimed() || query.isResponse() || (query.flags & (kOpcodeMask | kRcodeMask)) != 0)
        return std::nullopt;
    const bool legacy = sourcePort != kMdnsPort;
    const Name own = instanceName(info_.instance);
    const Name host = hostName(hostLabel(info_.id));

    bool wantPtr = false, wantMeta = false, wantSrv = false, wantTxt = false, wantA = false;
    bool allUnicast = true;
    for (const auto& q : query.questions) {
        const std::uint16_t cls = q.cls;
        if (cls != kClassIn && cls != kClassAny) continue;
        const auto asks = [&q](std::uint16_t type) { return q.type == type || q.type == kTypeAny; };
        bool matched = false;
        if (sameName(q.name, serviceTypeName()) && asks(kTypePtr)) matched = wantPtr = true;
        if (sameName(q.name, metaQueryName()) && asks(kTypePtr)) matched = wantMeta = true;
        if (sameName(q.name, own)) {
            if (asks(kTypeSrv)) matched = wantSrv = true;
            if (asks(kTypeTxt)) matched = wantTxt = true;
        }
        if (sameName(q.name, host) && asks(kTypeA)) matched = wantA = true;
        if (matched && !q.unicastResponse) allUnicast = false;
    }
    // Known-answer suppression (RFC 6762 section 7.1).
    if (!legacy) {
        for (const auto& known : query.answers) {
            if (known.type == kTypePtr && known.ttl >= kRecordTtl / 2 &&
                sameName(known.name, serviceTypeName()) && sameName(known.target, own))
                wantPtr = false;
        }
    }
    if (!wantPtr && !wantMeta && !wantSrv && !wantTxt && !wantA) return std::nullopt;

    Reply reply;
    reply.unicast = legacy || allUnicast;
    Message& m = reply.message;
    m.flags = kFlagResponse | kFlagAuthoritative;
    if (wantPtr) m.answers.push_back(ptr());
    if (wantMeta) m.answers.push_back(metaPtr());
    if (wantSrv) m.answers.push_back(srv());
    if (wantTxt) m.answers.push_back(txt());
    if (wantA) m.answers.push_back(a(address));
    if (wantPtr && !wantSrv) m.additionals.push_back(srv());
    if (wantPtr && !wantTxt) m.additionals.push_back(txt());
    if ((wantPtr || wantSrv) && !wantA) m.additionals.push_back(a(address));
    if (legacy) {
        m.id = query.id;
        m.questions = query.questions;
        for (auto& q : m.questions) q.unicastResponse = false;
        for (auto& r : m.answers) makeLegacy(r);
        for (auto& r : m.additionals) makeLegacy(r);
    }
    return reply;
}

}  // namespace ed::discovery
