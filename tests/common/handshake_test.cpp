// SPDX-License-Identifier: GPL-3.0-only
// Host and Display handshake against each other in memory, and against hostile input.
#include "ed/crypto/handshake.h"

#include <gtest/gtest.h>

#include <deque>
#include <random>

#include "crypto_test_util.h"
#include "ed/proto/control_framing.h"

using namespace ed::crypto;
using namespace ed::proto;
using ed::test::seededRandom;

namespace {

using Bytes = std::vector<std::uint8_t>;

Identity identityOf(std::uint8_t fill) {
    Key32 seed;
    seed.fill(fill);
    return Identity(seed);
}

struct Gate : PairingGate {
    State state = State::Open;
    std::string code = "123456";
    int attempts = 0, successes = 0;
    Attempt takeAttempt() override {
        if (state != State::Open) return {state, {}};
        ++attempts;
        return {state, code};
    }
    void succeeded() override { ++successes; }
};

// Persistent state of both devices; connections are made from it.
struct World {
    Identity hostKey = identityOf(1);
    Identity displayKey = identityOf(2);
    std::string hostId = "host-id";
    Gate gate;
    std::optional<Key32> owner;    // stored by the display
    std::optional<Key32> display;  // stored by the host
    bool busy = false;
    bool storeFails = false;
    std::uint8_t connection = 0;

    HostHandshakeConfig hostConfig(std::optional<std::string> code) {
        return {{hostId, "study-pc", "1.0", hostKey},
                seededRandom(static_cast<std::uint8_t>(10 + connection)),
                std::move(code),
                [this](const std::string&) {
                    return display;
                },
                [this](const PeerInfo& p) {
                    if (storeFails) return false;
                    display = p.identityKey;
                    return true;
                }};
    }
    DisplayHandshakeConfig displayConfig() {
        DisplayHandshakeConfig c{{"display-id", "living-room", "1.0", displayKey},
                                 seededRandom(static_cast<std::uint8_t>(100 + connection))};
        c.pairState = owner ? 2 : 1;
        c.autoConnect = true;
        c.gate = &gate;
        c.ownerKey = [this] { return owner; };
        c.busy = [this](const Key32&) { return busy; };
        c.storeOwner = [this](const PeerInfo& p) {
            if (storeFails) return false;
            owner = p.identityKey;
            return true;
        };
        return c;
    }
};

struct Frame {
    bool toDisplay;
    Bytes body;
};

// Changes a frame in flight; returning nullopt drops it (and with it the connection).
using Tamper = std::function<std::optional<Bytes>(int index, const Frame&)>;

struct Exchange {
    HandshakeResult host, display;
    std::vector<Frame> frames;  // as sent
};

Exchange connect(World& world, std::optional<std::string> code, const Tamper& tamper = {},
            int dropFrom = 1000) {
    ++world.connection;
    HostHandshake host(world.hostConfig(std::move(code)));
    DisplayHandshake display(world.displayConfig());
    Exchange run;
    std::deque<Frame> queue;
    const auto push = [&](bool toDisplay, const HandshakeStep& step) {
        for (const auto& body : step.send) queue.push_back({toDisplay, body});
    };
    push(true, host.start());
    for (int index = 0; !queue.empty() && index < dropFrom; ++index) {
        const Frame frame = queue.front();
        queue.pop_front();
        run.frames.push_back(frame);
        std::optional<Bytes> body = tamper ? tamper(index, frame) : std::optional(frame.body);
        if (!body) break;
        // What the channel does with a frame that holds no known message: nothing.
        const auto message = decodeMessage(*body);
        if (!message) break;
        if (frame.toDisplay)
            push(false, display.receive(*body, *message));
        else
            push(true, host.receive(*body, *message));
    }
    run.host = host.result();
    run.display = display.result();
    return run;
}

void expectSameKeys(const Exchange& run) {
    ASSERT_TRUE(run.host.ok()) << toString(run.host.error) << " " << run.host.detail;
    ASSERT_TRUE(run.display.ok()) << toString(run.display.error) << " " << run.display.detail;
    EXPECT_EQ(run.host.keys.controlSend, run.display.keys.controlRecv);
    EXPECT_EQ(run.host.keys.controlRecv, run.display.keys.controlSend);
    EXPECT_NE(run.host.keys.controlSend, run.host.keys.controlRecv);
    EXPECT_EQ(run.host.keys.mediaKey(5), run.display.keys.mediaKey(5));
    EXPECT_NE(run.host.keys.mediaKey(5), run.host.keys.mediaKey(6));
}

template <class T>
std::optional<T> messageOf(const Exchange& run, bool toDisplay) {
    for (const auto& f : run.frames)
        if (f.toDisplay == toDisplay)
            if (const auto m = decodeMessage(f.body))
                if (const auto* t = std::get_if<T>(&*m)) return *t;
    return std::nullopt;
}

constexpr auto kCode = "123456";

}  // namespace

TEST(Handshake, PairThenAuthenticate) {
    World w;
    const Exchange run = connect(w, kCode);
    expectSameKeys(run);
    EXPECT_EQ(run.frames.size(), 8u);
    EXPECT_TRUE(run.host.newlyPaired);
    EXPECT_TRUE(run.display.newlyPaired);
    EXPECT_EQ(run.host.peer.id, "display-id");
    EXPECT_EQ(run.host.peer.name, "living-room");
    EXPECT_EQ(run.host.peer.identityKey, w.displayKey.publicKey());
    EXPECT_EQ(run.host.pairState, 1u);
    EXPECT_TRUE(run.host.autoConnect);
    EXPECT_EQ(run.display.peer.id, "host-id");
    EXPECT_EQ(run.display.peer.name, "study-pc");
    EXPECT_EQ(w.owner, w.hostKey.publicKey());
    EXPECT_EQ(w.display, w.displayKey.publicKey());
    EXPECT_EQ(w.gate.attempts, 1);
    EXPECT_EQ(w.gate.successes, 1);
}

TEST(Handshake, ReconnectWithTrustUsesNewKeys) {
    World w;
    const Exchange first = connect(w, kCode);
    w.gate.state = PairingGate::State::Closed;
    const Exchange second = connect(w, std::nullopt);
    expectSameKeys(second);
    EXPECT_EQ(second.frames.size(), 4u);
    EXPECT_FALSE(second.host.newlyPaired);
    EXPECT_NE(first.host.keys.controlSend, second.host.keys.controlSend);
    EXPECT_EQ(w.gate.attempts, 1);
}

TEST(Handshake, WrongCodeEndsBothSidesAndCounts) {
    World w;
    const Exchange run = connect(w, "654321");
    EXPECT_TRUE(run.host.done);
    EXPECT_TRUE(run.display.done);
    EXPECT_EQ(run.host.error, HandshakeError::WrongCode);
    EXPECT_EQ(run.display.error, HandshakeError::WrongCode);
    EXPECT_EQ(w.gate.attempts, 1);
    EXPECT_EQ(w.gate.successes, 0);
    EXPECT_FALSE(w.owner);
    EXPECT_FALSE(w.display);
    const auto result = messageOf<PairResult>(run, false);
    ASSERT_TRUE(result);
    EXPECT_TRUE(result->tag.empty()) << "the tag must not be revealed to a wrong guesser";
    EXPECT_EQ(result->error, "wrong_code");
}

TEST(Handshake, FiveWrongCodesLockAndChangeTheCode) {
    World w;
    PairingCode codes(seededRandom(3));
    codes.setOpen(true);
    const std::string code = codes.code();
    const std::string wrong = code == "000000" ? "000001" : "000000";
    const auto tryCode = [&](const std::string& c) {
        ++w.connection;
        HostHandshake host(w.hostConfig(c));
        auto config = w.displayConfig();
        config.gate = &codes;
        DisplayHandshake display(std::move(config));
        std::deque<Frame> queue;
        for (auto& b : host.start().send) queue.push_back({true, b});
        while (!queue.empty()) {
            const Frame f = queue.front();
            queue.pop_front();
            const auto m = *decodeMessage(f.body);
            const auto step = f.toDisplay ? display.receive(f.body, m) : host.receive(f.body, m);
            for (auto& b : step.send) queue.push_back({!f.toDisplay, b});
        }
        return host.result().error;
    };
    for (int i = 0; i < 5; ++i) EXPECT_EQ(tryCode(wrong), HandshakeError::WrongCode);
    EXPECT_NE(codes.code(), code);
    EXPECT_EQ(tryCode(codes.code()), HandshakeError::Locked);
    EXPECT_FALSE(w.owner);
}

TEST(Handshake, DisconnectAfterPairReplyCounts) {
    World w;
    const Exchange run = connect(w, kCode, {}, 4);  // Hello, Hello, PairStart, PairReply lost
    EXPECT_EQ(run.frames.back().toDisplay, false);
    EXPECT_EQ(w.gate.attempts, 1);
    EXPECT_FALSE(run.display.done);
    EXPECT_FALSE(run.host.ok());
    EXPECT_FALSE(w.owner);
}

TEST(Handshake, OtherHostAndNoOwner) {
    World w;
    connect(w, kCode);
    World other = w;
    other.hostKey = identityOf(7);
    other.hostId = "other-host";
    other.display.reset();
    for (const bool knowsDisplay : {false, true}) {
        if (knowsDisplay) other.display = w.displayKey.publicKey();
        const Exchange run = connect(other, std::nullopt);
        EXPECT_EQ(run.host.error, HandshakeError::NotOwner);
        EXPECT_EQ(run.display.error, HandshakeError::NotOwner);
    }
    const Exchange pairing = connect(other, kCode);
    EXPECT_EQ(pairing.host.error, HandshakeError::NotOwner);
    EXPECT_EQ(other.gate.attempts, 1);  // only the first pairing

    w.owner.reset();  // unbound on the display
    const Exchange unbound = connect(w, std::nullopt);
    EXPECT_EQ(unbound.host.error, HandshakeError::NotPaired);
    EXPECT_EQ(unbound.display.error, HandshakeError::NotPaired);
}

TEST(Handshake, BusyClosedAndLocked) {
    World w;
    w.busy = true;
    EXPECT_EQ(connect(w, kCode).host.error, HandshakeError::Busy);
    EXPECT_EQ(w.gate.attempts, 0);
    w.busy = false;
    w.gate.state = PairingGate::State::Closed;
    EXPECT_EQ(connect(w, kCode).host.error, HandshakeError::NotPaired);
    w.gate.state = PairingGate::State::Locked;
    EXPECT_EQ(connect(w, kCode).host.error, HandshakeError::Locked);
    w.gate.state = PairingGate::State::Open;
    connect(w, kCode);
    w.busy = true;
    EXPECT_EQ(connect(w, std::nullopt).host.error, HandshakeError::Busy);
}

TEST(Handshake, ChangedDisplayKeyIsNotTrusted) {
    World w;
    connect(w, kCode);
    w.displayKey = identityOf(9);
    const Exchange run = connect(w, std::nullopt);
    EXPECT_EQ(run.host.error, HandshakeError::KeyChanged);
    EXPECT_FALSE(run.display.ok());
    // Pairing again with a code is the way out.
    w.owner.reset();
    expectSameKeys(connect(w, kCode));
    EXPECT_EQ(w.display, w.displayKey.publicKey());
}

TEST(Handshake, SignatureOfAnotherKeyFails) {
    // The display claims the stored identity but cannot sign for it: simulated by replacing its
    // AuthResult signature.
    World w;
    connect(w, kCode);
    const Exchange run = connect(w, std::nullopt, [](int index, const Frame& f) {
        if (index != 3) return std::optional(f.body);
        const auto sig = identityOf(9).sign(bytesOf("ED display auth"));
        AuthResult forged;
        forged.signature.assign(sig.begin(), sig.end());
        return std::optional(encodeMessage(forged));
    });
    EXPECT_EQ(run.host.error, HandshakeError::BadSignature);
}

TEST(Handshake, TamperedHelloFails) {
    const auto tamperHello = [](bool toDisplay) {
        return [toDisplay](int, const Frame& f) {
            auto m = *decodeMessage(f.body);
            auto* hello = std::get_if<Hello>(&m);
            if (!hello || f.toDisplay != toDisplay) return std::optional(f.body);
            hello->deviceName += "!";
            return std::optional(encodeMessage(m));
        };
    };
    for (const bool toDisplay : {true, false}) {
        World w;
        const Exchange pairing = connect(w, kCode, tamperHello(toDisplay));
        EXPECT_EQ(pairing.host.error, HandshakeError::WrongCode);
        EXPECT_FALSE(pairing.display.ok());
        EXPECT_FALSE(w.owner);
        connect(w, kCode);
        const Exchange auth = connect(w, std::nullopt, tamperHello(toDisplay));
        EXPECT_EQ(auth.host.error, HandshakeError::BadSignature);
        EXPECT_FALSE(auth.display.ok());
    }
}

TEST(Handshake, VersionMismatchAndStorageFailure) {
    World w;
    const auto oldVersion = [](int index, const Frame& f) {
        if (index != 0) return std::optional(f.body);
        auto m = *decodeMessage(f.body);
        std::get<Hello>(m).protocolVersion = 1;
        return std::optional(encodeMessage(m));
    };
    const Exchange old = connect(w, std::nullopt, oldVersion);
    EXPECT_EQ(old.display.error, HandshakeError::Version);
    EXPECT_EQ(old.host.error, HandshakeError::Version);

    w.storeFails = true;
    const Exchange run = connect(w, kCode);
    EXPECT_EQ(run.host.error, HandshakeError::Storage);
    EXPECT_FALSE(run.display.ok());
    EXPECT_EQ(w.gate.successes, 0);
}

TEST(Handshake, BadCodeFormatSendsNothing) {
    World w;
    HostHandshake host(w.hostConfig("12345"));
    const auto step = host.start();
    EXPECT_TRUE(step.done);
    EXPECT_TRUE(step.send.empty());
    EXPECT_EQ(host.result().error, HandshakeError::WrongCode);
}

// Every frame of a pairing and of a reconnect: truncated at every length, every bit flipped. The
// receiver of the damaged frame must never succeed.
TEST(Handshake, TruncatedAndBitFlippedFramesNeverSucceed) {
    for (const bool pairing : {true, false}) {
        World base;
        if (!pairing) connect(base, kCode);
        const std::optional<std::string> code =
            pairing ? std::optional<std::string>(kCode) : std::nullopt;
        World clean = base;
        const Exchange good = connect(clean, code);
        ASSERT_TRUE(good.host.ok() && good.display.ok());
        for (int target = 0; target < static_cast<int>(good.frames.size()); ++target) {
            const std::size_t size = good.frames[target].body.size();
            const bool toDisplay = good.frames[target].toDisplay;
            const auto check = [&](const std::function<void(Bytes&)>& damage, std::size_t at) {
                World w = base;
                const Exchange run = connect(w, code, [&](int index, const Frame& f) {
                    Bytes body = f.body;
                    if (index == target) damage(body);
                    return std::optional(body);
                });
                const auto& receiver = toDisplay ? run.display : run.host;
                ASSERT_FALSE(receiver.ok()) << "frame " << target << " at " << at;
            };
            for (std::size_t n = 0; n < size; ++n)
                check([n](Bytes& b) { b.resize(n); }, n);
            for (std::size_t bit = 0; bit < size * 8; ++bit)
                check([bit](Bytes& b) { b[bit / 8] ^= static_cast<std::uint8_t>(1 << (bit % 8)); },
                      bit);
        }
    }
}

// Every frame a side ever receives, delivered at every other position (reordered or repeated).
TEST(Handshake, ReorderedAndRepeatedFramesNeverSucceed) {
    for (const bool pairing : {true, false}) {
        World base;
        if (!pairing) connect(base, kCode);
        const std::optional<std::string> code =
            pairing ? std::optional<std::string>(kCode) : std::nullopt;
        World clean = base;
        const Exchange good = connect(clean, code);
        const int count = static_cast<int>(good.frames.size());
        for (int position = 0; position < count; ++position) {
            for (int other = 0; other < count; ++other) {
                if (other == position ||
                    good.frames[other].toDisplay != good.frames[position].toDisplay)
                    continue;
                World w = base;
                const Exchange run = connect(w, code, [&](int index, const Frame& f) {
                    return std::optional(index == position ? good.frames[other].body : f.body);
                });
                const auto& receiver = good.frames[position].toDisplay ? run.display : run.host;
                ASSERT_FALSE(receiver.ok()) << other << " delivered as " << position;
            }
        }
    }
}

TEST(Handshake, RandomAndUnexpectedMessagesNeverCrash) {
    std::mt19937 rng(4);
    const std::vector<ControlMessage> strays = {
        Ping{1},       StartStream{}, PairStart{},   PairReply{},  PairConfirm{},
        PairResult{},  AuthRequest{}, AuthResult{},  Bye{"x"},     Hello{2, "a", "b", "c"},
    };
    World w;
    for (int i = 0; i < 2000; ++i) {
        HostHandshake host(w.hostConfig(i % 2 ? std::optional<std::string>(kCode) : std::nullopt));
        DisplayHandshake display(w.displayConfig());
        const auto hello = host.start().send.at(0);
        if (i % 4 < 2) {
            const auto reply = display.receive(hello, *decodeMessage(hello)).send.at(0);
            host.receive(reply, *decodeMessage(reply));
        }
        for (int k = 0; k < 6; ++k) {
            auto message = strays[rng() % strays.size()];
            std::visit(
                [&](auto& m) {
                    Bytes junk(rng() % 80);
                    for (auto& v : junk) v = static_cast<std::uint8_t>(rng());
                    if constexpr (requires { m.ya; }) m.ya = junk;
                    if constexpr (requires { m.yb; }) m.yb = junk;
                    if constexpr (requires { m.tag; }) m.tag = junk;
                    if constexpr (requires { m.signature; }) m.signature = junk;
                },
                message);
            const auto body = encodeMessage(message);
            host.receive(body, message);
            display.receive(body, message);
        }
        ASSERT_FALSE(host.result().ok());
        ASSERT_FALSE(display.result().ok());
    }
}
