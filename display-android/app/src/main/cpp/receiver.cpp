#include <jni.h>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/random.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <set>

#include "ed/crypto/handshake.h"
#include "ed/crypto/sealer.h"
#include "ed/proto/control_framing.h"
#include "ed/proto/reassembler.h"
#include "ed/stats/clock_sync.h"
#include "ed/stats/stats.h"

namespace {
using namespace ed;
using crypto::ByteView;
using crypto::Key32;
using Bytes = std::vector<uint8_t>;

uint64_t nowUs() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

bool randomBytes(std::span<uint8_t> bytes) {
    return getentropy(bytes.data(), bytes.size()) == 0;
}

struct Socket {
    int fd = -1;
    explicit Socket(int value) : fd(value) {}
    Socket(const Socket&) = delete;
    ~Socket() { if (fd >= 0) close(fd); }

    int bindPort(int port) {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        socklen_t length = sizeof address;
        auto* addr = reinterpret_cast<sockaddr*>(&address);
        if (bind(fd, addr, length) || getsockname(fd, addr, &length)) return 0;
        return ntohs(address.sin_port);
    }
};

struct Callbacks final : proto::IPacketCipher {
    JNIEnv* env;
    jobject app;
    jclass type;
    jmethodID method(const char* name, const char* signature) {
        return env->GetMethodID(type, name, signature);
    }
    Callbacks(JNIEnv* env, jobject app) : env(env), app(app), type(env->GetObjectClass(app)) {}
    jmethodID command = method("command", "()I");
    jmethodID deviceName = method("deviceName", "()[B");
    jmethodID status = method("status", "(IIIII[B)V");
    jmethodID save = method("saveOwner", "([B[B[B)Z");
    jmethodID configure = method("configure", "(II[B)Z");
    jmethodID frame = method("frame", "([BZJ)Z");
    jmethodID decrypt = method("decrypt", "([B)[B");
    jmethodID statistics = method("statistics", "(IIIII)[I");

    jbyteArray array(ByteView bytes) {
        auto result = env->NewByteArray(bytes.size());
        if (!bytes.empty()) env->SetByteArrayRegion(result, 0, bytes.size(), reinterpret_cast<const jbyte*>(bytes.data()));
        return result;
    }

    bool store(const crypto::PeerInfo* peer) {
        if (!peer) return env->CallBooleanMethod(app, save, nullptr, nullptr, nullptr);
        auto key = array(peer->identityKey);
        auto id = array(crypto::bytesOf(peer->id));
        auto name = array(crypto::bytesOf(peer->name));
        bool ok = env->CallBooleanMethod(app, save, key, id, name);
        env->DeleteLocalRef(key);
        env->DeleteLocalRef(id);
        env->DeleteLocalRef(name);
        return ok;
    }

    bool seal(uint64_t, ByteView, ByteView, std::span<uint8_t>) override { return false; }
    bool open(uint64_t, ByteView aad, ByteView sealed, std::span<uint8_t> out) override {
        auto packet = env->NewByteArray(aad.size() + sealed.size());
        env->SetByteArrayRegion(packet, 0, aad.size(), reinterpret_cast<const jbyte*>(aad.data()));
        env->SetByteArrayRegion(packet, aad.size(), sealed.size(), reinterpret_cast<const jbyte*>(sealed.data()));
        auto data = static_cast<jbyteArray>(env->CallObjectMethod(app, decrypt, packet));
        env->DeleteLocalRef(packet);
        if (!data) return false;
        bool ok = env->GetArrayLength(data) == out.size();
        if (ok) env->GetByteArrayRegion(data, 0, out.size(), reinterpret_cast<jbyte*>(out.data()));
        env->DeleteLocalRef(data);
        return ok;
    }
};

struct Stream {
    Socket udp{socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)};
    proto::StartStream format;
    proto::Reassembler reassembly;
    stats::ClockSync clock;
    stats::JitterEstimator jitter;
    stats::BitrateMeter bitrate;
    uint64_t nextReport = nowUs() + 500000, nextRequest = nowUs() + 300000;
    uint32_t hostUs = 0, networkUs = 0;
    bool awaitKey = true;

    Stream(proto::StartStream start, Callbacks& callbacks)
        : format(start), reassembly({.sessionId = start.sessionId, .cipher = start.encrypted ? &callbacks : nullptr}) {
        int size = 4 << 20;
        setsockopt(udp.fd, SOL_SOCKET, SO_RCVBUF, &size, sizeof size);
    }

    void receive(Callbacks& callbacks, in_addr_t peer) {
        std::array<uint8_t, proto::kMaxEncryptedPacketSize + 1> packet;
        for (int count = 0; count < 96; ++count) {
            sockaddr_in from{};
            socklen_t length = sizeof from;
            auto size = recvfrom(udp.fd, packet.data(), packet.size(), 0, reinterpret_cast<sockaddr*>(&from), &length);
            if (size < 0) return;
            if (from.sin_addr.s_addr != peer || size >= packet.size()) continue;
            uint64_t now = nowUs();
            auto result = reassembly.push({packet.data(), static_cast<size_t>(size)});
            if (result != proto::PushResult::Accepted && result != proto::PushResult::FrameCompleted) continue;
            bitrate.addBytes(now, size);
            auto completed = reassembly.pop();
            if (!completed) continue;
            jitter.update(completed->sendTimestampUs, now);
            networkUs = clock.networkUs(now, completed->sendTimestampUs).value_or(0);
            if ((awaitKey || reassembly.keyframeNeeded()) && !completed->keyframe) continue;
            auto encoded = callbacks.array(completed->data);
            awaitKey = !callbacks.env->CallBooleanMethod(callbacks.app, callbacks.frame, encoded,
                                                        completed->keyframe, static_cast<jlong>(now));
            callbacks.env->DeleteLocalRef(encoded);
        }
    }

    proto::StatsReport report(Callbacks& callbacks, uint64_t now) {
        const auto& counts = reassembly.stats();
        proto::StatsReport stats{format.sessionId, counts.packetsReceived, counts.framesCompleted, counts.framesDropped};
        stats.jitterUs = static_cast<uint32_t>(jitter.jitterUs());
        stats.recvKbps = static_cast<uint32_t>(bitrate.bitsPerSecond(now) / 1000);
        auto data = static_cast<jintArray>(callbacks.env->CallObjectMethod(callbacks.app, callbacks.statistics,
            hostUs + networkUs, stats.jitterUs, stats.recvKbps, static_cast<jint>(counts.framesCompleted),
            static_cast<jint>(counts.framesDropped)));
        jint fields[3]{};
        if (data) {
            callbacks.env->GetIntArrayRegion(data, 0, 3, fields);
            callbacks.env->DeleteLocalRef(data);
        }
        stats.renderFpsX100 = fields[0];
        stats.decodeUs = fields[1];
        stats.latencyUs = fields[2];
        return stats;
    }
};

struct Client {
    Socket tcp;
    in_addr_t peer;
    proto::FrameDecoder frames;
    crypto::DisplayHandshake handshake;
    std::optional<crypto::Sealer> incoming, outgoing;
    std::unique_ptr<Stream> stream;
    std::set<uint32_t> sessionIds;
    uint64_t deadline = nowUs() + crypto::kHandshakeTimeoutMs * 1000, nextPing = 0, authenticated = 0;
    int pings = 0;
    bool closed = false;

    Client(int fd, in_addr_t peer, crypto::DisplayHandshakeConfig config)
        : tcp(fd), peer(peer), handshake(std::move(config)) {
        int enabled = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &enabled, sizeof enabled);
    }

    bool write(ByteView body) {
        auto frame = proto::encodeFrame(body);
        if (!frame) return false;
        size_t offset = 0;
        while (offset < frame->size()) {
            auto sent = send(tcp.fd, frame->data() + offset, frame->size() - offset, MSG_NOSIGNAL);
            if (sent < 0 && errno == EINTR) continue;
            if (sent <= 0) return false;
            offset += sent;
        }
        return true;
    }

    bool sendMessage(const proto::ControlMessage& message) {
        return write(outgoing->seal(proto::encodeMessage(message)));
    }

    bool configure(Callbacks& callbacks) {
        const auto& format = stream->format;
        if (!format.width || !format.height || format.width > 8192 || format.height > 8192) return false;
        auto key = handshake.result().keys.mediaKey(format.sessionId);
        auto mediaKey = format.encrypted ? callbacks.array(key) : nullptr;
        crypto::wipe(key);
        bool ready = callbacks.env->CallBooleanMethod(callbacks.app, callbacks.configure, format.width,
                                                       format.height, mediaKey);
        callbacks.env->DeleteLocalRef(mediaKey);
        stream->awaitKey = true;
        return ready;
    }

    bool handle(Callbacks& callbacks, const proto::ControlMessage& message) {
        if (std::holds_alternative<proto::Bye>(message)) return false;
        if (auto start = std::get_if<proto::StartStream>(&message)) {
            if (!start->sessionId || !sessionIds.insert(start->sessionId).second) return false;
            stream = std::make_unique<Stream>(*start, callbacks);
            int port = stream->udp.bindPort(0);
            if (!port || !configure(callbacks)) {
                sendMessage(proto::StreamStarted{start->sessionId, 0, "cannot start display"});
                return false;
            }
            nextPing = 0;
            pings = 0;
            return sendMessage(proto::StreamStarted{start->sessionId, static_cast<uint32_t>(port), {}});
        }
        if (!stream) return true;
        auto& format = stream->format;
        if (auto pong = std::get_if<proto::Pong>(&message)) {
            stream->clock.add(pong->t0Us, pong->hostUs, nowUs());
        } else if (auto stats = std::get_if<proto::HostStats>(&message)) {
            if (stats->sessionId == format.sessionId) stream->hostUs = stats->captureToSendUs;
        } else if (auto update = std::get_if<proto::ConfigUpdate>(&message)) {
            if (update->sessionId == format.sessionId && (format.width != update->width || format.height != update->height)) {
                format.width = update->width;
                format.height = update->height;
                return configure(callbacks);
            }
        }
        return true;
    }

    bool receive(Callbacks& callbacks) {
        std::array<uint8_t, 8192> data;
        auto count = recv(tcp.fd, data.data(), data.size(), 0);
        if (count <= 0) return count < 0 && (errno == EAGAIN || errno == EINTR);
        frames.feed({data.data(), static_cast<size_t>(count)});
        while (auto body = frames.next()) {
            if (authenticated) {
                auto plain = incoming->open(*body);
                if (!plain) return false;
                auto message = proto::decodeMessage(*plain);
                if (!message || !handle(callbacks, *message)) return false;
                deadline = nowUs() + 5000000;
            } else {
                auto message = proto::decodeMessage(*body);
                if (!message) return false;
                auto step = handshake.receive(*body, *message);
                const auto& result = handshake.result();
                if (result.ok()) incoming.emplace(result.keys.controlRecv);
                for (const auto& reply : step.send) if (!write(reply)) return false;
                if (step.done) {
                    if (!result.ok()) return false;
                    outgoing.emplace(result.keys.controlSend);
                    authenticated = nowUs();
                    deadline = authenticated + 5000000;
                }
            }
        }
        return !frames.failed();
    }

    bool timers(Callbacks& callbacks, uint64_t now) {
        if (now >= deadline) return false;
        if (!authenticated) return true;
        if (!stream && now > authenticated + 30000000) return false;
        if (now >= nextPing) {
            if (!sendMessage(proto::Ping{now})) return false;
            nextPing = now + (stream && ++pings < 5 ? 100000 : 1000000);
        }
        if (!stream) return true;
        if ((stream->awaitKey || stream->reassembly.keyframeNeeded()) && now >= stream->nextRequest) {
            stream->nextRequest = now + 300000;
            if (!sendMessage(proto::KeyframeRequest{stream->format.sessionId})) return false;
        }
        if (now >= stream->nextReport) {
            stream->nextReport = now + 500000;
            if (!sendMessage(stream->report(callbacks, now))) return false;
        }
        return true;
    }
};

struct Receiver {
    Callbacks& callbacks;
    crypto::LocalDevice self;
    std::optional<Key32> owner;
    crypto::PairingCode code{randomBytes};
    Socket listener{socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0)};
    std::vector<std::unique_ptr<Client>> clients;
    Client* active = nullptr;
    int port = 0;

    void acceptClient() {
        sockaddr_in address{};
        socklen_t length = sizeof address;
        int fd = accept4(listener.fd, reinterpret_cast<sockaddr*>(&address), &length, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) return;
        if (clients.size() >= 8) { close(fd); return; }
        crypto::DisplayHandshakeConfig config{self, randomBytes, active ? 3u : owner ? 2u : 1u, true, &code};
        config.ownerKey = [this] { return owner; };
        config.storeOwner = [this](const crypto::PeerInfo& peer) {
            if (owner || !callbacks.store(&peer)) return false;
            owner = peer.identityKey;
            code.setOpen(false);
            return true;
        };
        clients.push_back(std::make_unique<Client>(fd, address.sin_addr.s_addr, std::move(config)));
    }

    void notify() {
        int state = active ? (active->stream ? 3 : 2) : owner ? 1 : 0;
        std::string pin = owner ? "" : code.code();
        auto fingerprint = callbacks.array(ByteView(self.identity.publicKey()).first(8));
        callbacks.env->CallVoidMethod(callbacks.app, callbacks.status, port, state,
            pin.empty() ? -1 : std::atoi(pin.c_str()), static_cast<int>((code.remaining().count()+999)/1000),
            static_cast<int>((code.lockRemaining().count()+999)/1000), fingerprint);
        callbacks.env->DeleteLocalRef(fingerprint);
    }

    void disconnect(const char* reason) {
        if (active) active->sendMessage(proto::Bye{reason});
        active = nullptr;
        clients.clear();
    }

    bool run() {
        int enabled = 1;
        setsockopt(listener.fd, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof enabled);
        port = listener.bindPort(47800);
        if (!port) port = listener.bindPort(0);
        if (!port || listen(listener.fd, 8)) return false;
        code.setOpen(!owner);
        uint64_t nextStatus = 0, nextCommand = 0;
        while (!callbacks.env->ExceptionCheck()) {
            auto now = nowUs();
            if (now >= nextCommand) {
                int command = callbacks.env->CallIntMethod(callbacks.app, callbacks.command);
                nextCommand = now + 16000;
                if (command == 1) { disconnect("display closed"); return true; }
                if (command == 2 && !owner) { clients.clear(); code.newCode(); }
                if (command == 3 && owner && callbacks.store(nullptr)) {
                    disconnect("unpaired");
                    owner.reset();
                    code.newCode();
                    code.setOpen(true);
                }
                if (command == 4 && active && active->stream) active->stream->awaitKey = true;
                if (command == 5 && active) disconnect("decoder failed");
                if (command == 6) {
                    auto name = static_cast<jbyteArray>(callbacks.env->CallObjectMethod(callbacks.app, callbacks.deviceName));
                    self.name.resize(callbacks.env->GetArrayLength(name));
                    callbacks.env->GetByteArrayRegion(name, 0, self.name.size(), reinterpret_cast<jbyte*>(self.name.data()));
                    callbacks.env->DeleteLocalRef(name);
                }
                if (command) nextStatus = 0;
            }
            if (now >= nextStatus) { notify(); nextStatus = now + 250000; }
            std::array<pollfd, 10> events{};
            events[0] = {listener.fd, POLLIN, 0};
            auto* stream = active ? active->stream.get() : nullptr;
            events[1] = {stream ? stream->udp.fd : -1, POLLIN, 0};
            for (size_t index = 0; index < clients.size(); ++index)
                events[index+2] = {clients[index]->tcp.fd, POLLIN, 0};
            if (poll(events.data(), 2 + clients.size(), 20) < 0 && errno != EINTR) return false;
            if (events[1].revents & POLLIN) stream->receive(callbacks, active->peer);
            for (size_t index = 0; index < clients.size(); ++index) {
                Client* current = clients[index].get();
                if (current->closed) continue;
                if (nowUs() >= current->deadline || (events[index+2].revents && !current->receive(callbacks)))
                    current->closed = true;
                if (!current->closed && current->authenticated && current != active) {
                    if (active) {
                        active->sendMessage(proto::Bye{"replaced by a new connection"});
                        active->closed = true;
                    }
                    active = current;
                    nextStatus = 0;
                }
                if (!current->closed && !current->timers(callbacks, nowUs())) current->closed = true;
                if (current->closed && current == active) { active = nullptr; nextStatus = 0; }
            }
            std::erase_if(clients, [](const auto& client) { return client->closed; });
            if (events[0].revents & POLLIN) acceptClient();
        }
        return false;
    }
};
}

extern "C" JNIEXPORT jboolean JNICALL Java_org_extendeddisplay_receiver_Receiver_serve(
    JNIEnv* env, jobject app, jbyteArray id, jbyteArray name, jbyteArray seed, jbyteArray trusted) {
    auto text = [env](jbyteArray value) {
        std::string data(env->GetArrayLength(value), '\0');
        env->GetByteArrayRegion(value, 0, data.size(), reinterpret_cast<jbyte*>(data.data()));
        return data;
    };
    if (env->GetArrayLength(seed) != 32 || (trusted && env->GetArrayLength(trusted) != 32)) return false;
    Key32 secret{};
    env->GetByteArrayRegion(seed, 0, 32, reinterpret_cast<jbyte*>(secret.data()));
    Callbacks callbacks(env, app);
    Receiver receiver{callbacks, {text(id), text(name), ED_VERSION, crypto::Identity(secret)}};
    crypto::wipe(secret);
    if (trusted) {
        receiver.owner.emplace();
        env->GetByteArrayRegion(trusted, 0, 32, reinterpret_cast<jbyte*>(receiver.owner->data()));
    }
    return receiver.run();
}
