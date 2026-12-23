// SPDX-License-Identifier: GPL-3.0-only
#include <gtest/gtest.h>

#include <random>

#include "ed/discovery/device_cache.h"
#include "ed/discovery/dns_message.h"
#include "ed/discovery/responder.h"
#include "ed/discovery/service.h"

namespace {

using namespace ed::discovery;
using Bytes = std::vector<std::uint8_t>;

constexpr std::uint32_t kOurIp = 0xC0A80132;    // 192.168.1.50
constexpr std::uint32_t kPeerIp = 0xC0A80107;   // 192.168.1.7
constexpr std::uint64_t kSecond = 1'000'000;

ServiceInfo sample() {
    ServiceInfo s;
    s.id = "0123ABCD-4567-89ab-cdef-000000000001";
    s.name = "\xE5\xAE\xA2\xE5\x8E\x85\xE5\xB9\xB3\xE6\x9D\xBF";  // a Chinese name
    s.version = "0.1.0";
    s.protocol = 2;
    s.state = DeviceState::Pairing;
    s.fingerprint = "00112233aabbccdd";
    s.autoConnect = true;
    s.port = 47800;
    return s;
}

Message ptrQuery(std::uint16_t id = 0x1234) {
    Message m;
    m.id = id;
    m.questions.push_back({serviceTypeName(), kTypePtr, kClassIn, false});
    return m;
}

// Runs probing and announcing to the end.
void claim(ResponderLogic& logic, std::uint64_t from = 0) {
    logic.restart(from);
    while (logic.nextActionUs() != ResponderLogic::kNever) logic.tick(logic.nextActionUs());
}

const Record* findRecord(const std::vector<Record>& records, std::uint16_t type) {
    for (const auto& r : records)
        if (r.type == type) return &r;
    return nullptr;
}

// ---- messages ----

TEST(DnsMessage, GoldenQuery) {
    const Bytes expected = {
        0x12, 0x34, 0,    0,   0,   1,   0,   0,   0,   0,   0,   0,   9,   '_', 'v', 'i',
        'r',  't',  'd',  'i', 's', 'p', 4,   '_', 't', 'c', 'p', 5,   'l', 'o', 'c', 'a',
        'l',  0,    0,    12,  0x80, 1};
    Message m = ptrQuery();
    m.questions[0].unicastResponse = true;
    EXPECT_EQ(encode(m), expected);
    EXPECT_EQ(parse(expected), m);
}

TEST(DnsMessage, GoldenCompressedResponse) {
    // PTR, SRV and A with compression pointers, as other implementations send them.
    const Bytes packet = {
        0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 2,
        // 12: _virtdisp._tcp.local PTR "a"._virtdisp._tcp.local
        9, '_', 'v', 'i', 'r', 't', 'd', 'i', 's', 'p', 4, '_', 't', 'c', 'p', 5, 'l', 'o', 'c',
        'a', 'l', 0, 0, 12, 0, 1, 0, 0, 0, 120, 0, 4, 1, 'a', 0xC0, 12,
        // SRV (instance at offset 44), cache flush
        0xC0, 44, 0, 33, 0x80, 1, 0, 0, 0, 120, 0, 11, 0, 0, 0, 0, 0xBA, 0xB8, 2, 'h', 'h', 0xC0,
        27,
        // A for the SRV target (offset 66)
        0xC0, 66, 0, 1, 0x80, 1, 0, 0, 0, 120, 0, 4, 192, 168, 1, 50};
    const auto m = parse(packet);
    ASSERT_TRUE(m);
    ASSERT_EQ(m->answers.size(), 1u);
    ASSERT_EQ(m->additionals.size(), 2u);
    EXPECT_EQ(m->answers[0].target, instanceName("a"));
    EXPECT_EQ(m->additionals[0].name, instanceName("a"));
    EXPECT_TRUE(m->additionals[0].cacheFlush);
    EXPECT_EQ(m->additionals[0].port, 47800);
    EXPECT_EQ(m->additionals[0].target, hostName("hh"));
    EXPECT_EQ(m->additionals[1].name, hostName("hh"));
    EXPECT_EQ(m->additionals[1].address, kOurIp);
}

TEST(DnsMessage, RoundTripAllRecordTypes) {
    ResponderLogic logic(sample());
    Message m = logic.announcement(kOurIp);
    m.id = 7;
    m.questions.push_back({metaQueryName(), kTypeAny, kClassAny, false});
    m.authorities.push_back(logic.probe().authorities[0]);
    Record other;
    other.name = {"x.y z", "local"};  // dots and spaces are part of a label
    other.type = 47;
    other.ttl = 0xFFFFFFFF;
    other.data = {1, 2, 3};
    m.additionals.push_back(other);
    EXPECT_EQ(parse(encode(m)), m);
}

TEST(DnsMessage, EncodeRefusesWhatDoesNotFit) {
    Message m = ptrQuery();
    m.questions[0].name = {std::string(64, 'a')};
    EXPECT_TRUE(encode(m).empty());
    m.questions[0].name = {""};
    EXPECT_TRUE(encode(m).empty());
    m.questions[0].name.assign(5, std::string(63, 'a'));
    EXPECT_TRUE(encode(m).empty());
}

TEST(DnsMessage, RejectsPointerLoopsAndForwardPointers) {
    const auto question = [](Bytes name) {
        Bytes p = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
        p.insert(p.end(), name.begin(), name.end());
        p.insert(p.end(), {0, 12, 0, 1});
        return p;
    };
    EXPECT_FALSE(parse(question({0xC0, 12})));                  // itself
    EXPECT_FALSE(parse(question({1, 'a', 0xC0, 12})));          // back into the same name
    EXPECT_FALSE(parse(question({0xC0, 14, 0xC0, 12})));        // forward
    EXPECT_FALSE(parse(question({0xC0, 0xFF})));                // out of range
    EXPECT_FALSE(parse(question({0x40, 'a', 0})));              // reserved label type
    Bytes longName;
    for (int i = 0; i < 5; ++i) {
        longName.push_back(63);
        longName.insert(longName.end(), 63, 'a');
    }
    longName.push_back(0);
    EXPECT_FALSE(parse(question(longName)));
    // Two questions pointing at each other's pointer.
    const Bytes mutual = {0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0,  //
                          0xC0, 18, 0, 12, 0, 1, 0xC0, 12, 0, 12, 0, 1};
    EXPECT_FALSE(parse(mutual));
}

TEST(DnsMessage, EveryTruncationIsRejected) {
    ResponderLogic logic(sample());
    claim(logic);
    const Bytes full = encode(logic.answer(ptrQuery(), kOurIp, 50000)->message);
    ASSERT_TRUE(parse(full));
    for (std::size_t n = 0; n < full.size(); ++n) {
        const Bytes cut(full.begin(), full.begin() + static_cast<std::ptrdiff_t>(n));
        EXPECT_FALSE(parse(cut)) << n;
    }
}

TEST(DnsMessage, FuzzDoesNotCrash) {
    ResponderLogic logic(sample());
    claim(logic);
    const Bytes seed = encode(logic.answer(ptrQuery(), kOurIp, 50000)->message);
    std::mt19937 random(20261222);
    DeviceCache cache;
    for (int i = 0; i < 300'000; ++i) {
        Bytes p;
        if (i % 2 == 0) {
            p = seed;
            for (std::uint32_t k = random() % 8; k-- > 0;) {
                const std::size_t at = random() % p.size();
                p[at] = static_cast<std::uint8_t>(random() % 3 == 0 ? 0xC0 : random());
            }
            if (random() % 4 == 0) p.resize(random() % p.size());
        } else {
            p.resize(random() % 96);
            for (auto& b : p) b = static_cast<std::uint8_t>(random() % 4 == 0 ? random() : 0);
            if (p.size() > 12 && i % 4 == 1) p[4] = p[6] = p[8] = p[10] = 0;
        }
        const auto m = parse(p);
        if (!m) continue;
        cache.add(*m, kPeerIp, static_cast<std::uint64_t>(i));
        logic.observe(*m, static_cast<std::uint64_t>(i));
        logic.answer(*m, kOurIp, 50000);
    }
    cache.devices({{kOurIp, 24}});
}

// ---- service and TXT ----

TEST(Service, TxtRoundTrip) {
    ServiceInfo in = sample();
    ServiceInfo out;
    ASSERT_TRUE(fromTxt(toTxt(in), out));
    out.port = in.port;
    EXPECT_EQ(out, in);
    for (const auto state : {DeviceState::Paired, DeviceState::Busy}) {
        in.state = state;
        ASSERT_TRUE(fromTxt(toTxt(in), out));
        EXPECT_EQ(out.state, state);
    }
}

TEST(Service, TxtIgnoresUnknownAndHandlesHostileValues) {
    ServiceInfo out;
    ASSERT_TRUE(fromTxt({"ID=abc", "id=second", "x=1", "flag", "state=??", "proto=12x",
                         "name=a\x01\xFF"},
                        out));
    EXPECT_EQ(out.id, "abc");
    EXPECT_EQ(out.state, DeviceState::Unknown);
    EXPECT_EQ(out.protocol, 0);
    EXPECT_FALSE(out.autoConnect);
    EXPECT_EQ(out.name, "a\xEF\xBF\xBD\xEF\xBF\xBD");
    EXPECT_FALSE(fromTxt({"name=a"}, out));
}

TEST(Service, TruncationKeepsWholeCharacters) {
    std::string chinese;
    for (int i = 0; i < 100; ++i) chinese += "\xE4\xB8\xAD";
    EXPECT_EQ(instanceLabel(chinese), chinese.substr(0, 63));
    EXPECT_EQ(instanceLabel(chinese, 2), chinese.substr(0, 57) + " (2)");
    EXPECT_EQ(truncateUtf8("a" + chinese, 63), "a" + chinese.substr(0, 60));
    EXPECT_EQ(truncateUtf8("\xF0\x9F\x98\x80x", 3), "");
    EXPECT_EQ(instanceLabel(""), "Display");
    ServiceInfo s = sample();
    s.name = chinese;
    for (const auto& entry : toTxt(s)) EXPECT_LE(entry.size(), 255u);
    ServiceInfo out;
    ASSERT_TRUE(fromTxt(toTxt(s), out));
    EXPECT_EQ(out.name, chinese.substr(0, 249));  // 250 bytes left, whole characters
    EXPECT_EQ(hostLabel("0123ABCD-4567"), "ed-0123abcd");
}

// ---- responder ----

TEST(Responder, ProbesThenAnnouncesTwice) {
    ResponderLogic logic(sample());
    logic.restart(0);
    EXPECT_FALSE(logic.answer(ptrQuery(), kOurIp, 50000));
    std::vector<std::pair<std::uint64_t, ResponderLogic::Action>> actions;
    while (logic.nextActionUs() != ResponderLogic::kNever) {
        const std::uint64_t at = logic.nextActionUs();
        actions.emplace_back(at, logic.tick(at));
    }
    using A = ResponderLogic::Action;
    const std::vector<std::pair<std::uint64_t, A>> expected = {
        {0, A::SendProbe},          {250'000, A::SendProbe},
        {500'000, A::SendProbe},    {750'000, A::SendAnnouncement},
        {1'750'000, A::SendAnnouncement}};
    EXPECT_EQ(actions, expected);
    EXPECT_TRUE(logic.claimed());
    const Message a = logic.announcement(kOurIp);
    ASSERT_EQ(a.answers.size(), 4u);
    EXPECT_FALSE(findRecord(a.answers, kTypePtr)->cacheFlush);
    EXPECT_TRUE(findRecord(a.answers, kTypeSrv)->cacheFlush);
    EXPECT_EQ(findRecord(a.answers, kTypeA)->address, kOurIp);
    EXPECT_EQ(findRecord(a.answers, kTypeA)->ttl, 120u);
}

TEST(Responder, LegacyUnicastQuery) {
    ResponderLogic logic(sample());
    claim(logic);
    const auto reply = logic.answer(ptrQuery(0xBEEF), kOurIp, 50000);
    ASSERT_TRUE(reply);
    EXPECT_TRUE(reply->unicast);
    const Message& m = reply->message;
    EXPECT_EQ(m.id, 0xBEEF);
    EXPECT_EQ(m.flags, kFlagResponse | kFlagAuthoritative);
    EXPECT_EQ(m.questions, ptrQuery().questions);
    ASSERT_EQ(m.answers.size(), 1u);
    ASSERT_EQ(m.additionals.size(), 3u);
    for (const auto* section : {&m.answers, &m.additionals}) {
        for (const auto& r : *section) {
            EXPECT_LE(r.ttl, 10u);
            EXPECT_FALSE(r.cacheFlush);
        }
    }
    EXPECT_EQ(findRecord(m.additionals, kTypeSrv)->port, 47800);
    EXPECT_EQ(findRecord(m.additionals, kTypeSrv)->target, hostName("ed-0123abcd"));
    EXPECT_EQ(findRecord(m.additionals, kTypeA)->address, kOurIp);
}

TEST(Responder, MulticastQueries) {
    ResponderLogic logic(sample());
    claim(logic);
    auto reply = logic.answer(ptrQuery(0), kOurIp, 5353);
    ASSERT_TRUE(reply);
    EXPECT_FALSE(reply->unicast);
    EXPECT_TRUE(reply->message.questions.empty());
    EXPECT_EQ(reply->message.answers[0].ttl, 120u);

    Message qu = ptrQuery(0);
    qu.questions[0].unicastResponse = true;
    EXPECT_TRUE(logic.answer(qu, kOurIp, 5353)->unicast);

    Message known = ptrQuery(0);
    known.answers.push_back(reply->message.answers[0]);
    EXPECT_FALSE(logic.answer(known, kOurIp, 5353));

    Message meta;
    meta.questions.push_back({metaQueryName(), kTypePtr, kClassIn, false});
    EXPECT_EQ(logic.answer(meta, kOurIp, 5353)->message.answers[0].target, serviceTypeName());

    Message host;
    host.questions.push_back({{"ED-0123ABCD", "LOCAL"}, kTypeA, kClassIn, false});
    EXPECT_EQ(logic.answer(host, kOurIp, 5353)->message.answers[0].address, kOurIp);

    Message txt;
    txt.questions.push_back({instanceName(logic.info().instance), kTypeTxt, kClassIn, false});
    EXPECT_EQ(logic.answer(txt, kOurIp, 5353)->message.answers[0].type, kTypeTxt);

    Message foreign;
    foreign.questions.push_back({{"_http", "_tcp", "local"}, kTypePtr, kClassIn, false});
    EXPECT_FALSE(logic.answer(foreign, kOurIp, 5353));
    Message response = ptrQuery();
    response.flags = kFlagResponse;
    EXPECT_FALSE(logic.answer(response, kOurIp, 5353));
}

TEST(Responder, ConflictTakesNextNumber) {
    ServiceInfo otherInfo = sample();
    otherInfo.id = "ffffffff-0000-0000-0000-000000000000";
    ResponderLogic other(otherInfo);
    claim(other);

    ResponderLogic logic(sample());
    logic.restart(0);
    logic.tick(0);
    // Our own records, looped back, are not a conflict.
    logic.observe(logic.announcement(kOurIp), 1);
    EXPECT_EQ(logic.info().instance, sample().name);
    // The other device defends the name against the probe.
    const auto defence = other.answer(logic.probe(), kPeerIp, 5353);
    ASSERT_TRUE(defence);
    EXPECT_FALSE(defence->unicast);
    logic.observe(defence->message, 100);
    EXPECT_EQ(logic.info().instance, sample().name + " (2)");
    EXPECT_FALSE(logic.claimed());
    EXPECT_EQ(logic.nextActionUs(), 100u);
    logic.observe(defence->message, 200);  // about the old name: nothing happens
    EXPECT_EQ(logic.info().instance, sample().name + " (2)");
}

TEST(Responder, SimultaneousProbeLoserWaits) {
    ServiceInfo otherInfo = sample();
    otherInfo.id = "ffffffff-0000-0000-0000-000000000000";
    ResponderLogic high(otherInfo), low(sample());
    high.restart(0);
    low.restart(0);
    low.observe(high.probe(), 10);
    high.observe(low.probe(), 10);
    EXPECT_EQ(low.nextActionUs(), 10 + kSecond);
    EXPECT_EQ(high.nextActionUs(), 0u);
}

TEST(Responder, UpdateAndGoodbye) {
    ResponderLogic logic(sample());
    claim(logic);
    ServiceInfo busy = sample();
    busy.state = DeviceState::Busy;
    EXPECT_FALSE(logic.update(busy, 10 * kSecond));
    EXPECT_EQ(logic.tick(10 * kSecond), ResponderLogic::Action::SendAnnouncement);
    EXPECT_EQ(logic.tick(11 * kSecond), ResponderLogic::Action::SendAnnouncement);
    EXPECT_EQ(logic.nextActionUs(), ResponderLogic::kNever);
    EXPECT_FALSE(logic.update(busy, 12 * kSecond));  // unchanged: silent
    EXPECT_EQ(logic.nextActionUs(), ResponderLogic::kNever);

    const Message bye = logic.announcement(kOurIp, true);
    for (const auto& r : bye.answers) EXPECT_EQ(r.ttl, 0u);
    for (const auto& r : logic.legacyNotice(5, kOurIp, true).answers) EXPECT_EQ(r.ttl, 0u);

    busy.name = "other";
    EXPECT_TRUE(logic.update(busy, 13 * kSecond));
    EXPECT_FALSE(logic.claimed());
    EXPECT_EQ(logic.info().instance, "other");
}

// ---- browser cache ----

TEST(DeviceCache, ListsAndExpires) {
    ResponderLogic logic(sample());
    claim(logic);
    DeviceCache cache;
    cache.add(logic.answer(ptrQuery(), kOurIp, 50000)->message, kOurIp, 0);
    auto devices = cache.devices({{kPeerIp, 24}});
    ASSERT_EQ(devices.size(), 1u);
    EXPECT_EQ(devices[0].address, kOurIp);
    EXPECT_EQ(devices[0].info.port, 47800);
    EXPECT_EQ(devices[0].info.name, sample().name);
    EXPECT_EQ(devices[0].info.instance, sample().name);
    cache.expire(kDeviceExpiryUs - 1);
    EXPECT_EQ(cache.devices({}).size(), 1u);
    cache.expire(kDeviceExpiryUs);
    EXPECT_TRUE(cache.devices({}).empty());
}

TEST(DeviceCache, GoodbyeRemoves) {
    ResponderLogic logic(sample());
    DeviceCache cache;
    cache.add(logic.announcement(kOurIp), kOurIp, 0);
    ASSERT_EQ(cache.devices({}).size(), 1u);
    cache.add(logic.announcement(kOurIp, true), kOurIp, 1);
    EXPECT_TRUE(cache.devices({}).empty());
}

TEST(DeviceCache, OneEntryPerIdPreferringOurSubnet) {
    ResponderLogic logic(sample());
    DeviceCache cache;
    const std::uint32_t otherNet = 0x0A000005;
    cache.add(logic.announcement(otherNet), otherNet, 0);
    EXPECT_EQ(cache.devices({{kPeerIp, 24}})[0].address, otherNet);
    cache.add(logic.announcement(kOurIp), kOurIp, 1);
    auto devices = cache.devices({{kPeerIp, 24}});
    ASSERT_EQ(devices.size(), 1u);
    EXPECT_EQ(devices[0].address, kOurIp);
    cache.add(logic.announcement(otherNet), otherNet, 2);
    EXPECT_EQ(cache.devices({{kPeerIp, 24}})[0].address, kOurIp);  // stays
}

TEST(DeviceCache, LinkLocalIsTheLastChoice) {
    ResponderLogic logic(sample());
    DeviceCache cache;
    const std::uint32_t linkLocal = 0xA9FE0102;
    const std::vector<Subnet> local = {{linkLocal, 16}, {kPeerIp, 24}};
    cache.add(logic.announcement(linkLocal), linkLocal, 0);
    EXPECT_EQ(cache.devices(local)[0].address, linkLocal);
    cache.add(logic.announcement(kOurIp), kOurIp, 1);
    EXPECT_EQ(cache.devices(local)[0].address, kOurIp);
}

TEST(DeviceCache, PartialRecordsAreAskedForAndSourceAddressUsed) {
    ResponderLogic logic(sample());
    const Message full = logic.announcement(kOurIp);
    DeviceCache cache;
    Message part = full;
    part.answers = {full.answers[0]};  // PTR only
    cache.add(part, kPeerIp, 0);
    EXPECT_TRUE(cache.devices({}).empty());
    EXPECT_EQ(cache.missing().size(), 2u);  // SRV and TXT
    part.answers = {full.answers[1], full.answers[2]};  // SRV and TXT, no address
    cache.add(part, kPeerIp, 1);
    ASSERT_EQ(cache.devices({}).size(), 1u);
    EXPECT_EQ(cache.devices({})[0].address, kPeerIp);
    EXPECT_TRUE(cache.missing().empty());
}

TEST(DeviceCache, IsBounded) {
    DeviceCache cache;
    for (int i = 0; i < 500; ++i) {
        ServiceInfo s = sample();
        s.id = "id" + std::to_string(i);
        s.name = "n" + std::to_string(i);
        cache.add(ResponderLogic(s).announcement(kOurIp), kOurIp, 0);
    }
    EXPECT_EQ(cache.devices({}).size(), DeviceCache::kMaxInstances);
}

}  // namespace
