// SPDX-License-Identifier: GPL-3.0-only
#include "ed/net/mdns.h"

#include "mdns_socket.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <optional>
#include <random>
#include <thread>

#include "ed/discovery/device_cache.h"
#include "ed/discovery/responder.h"
#include "ed/log/log.h"
#include "ed/net/clock.h"

namespace ed::net {
namespace {

using discovery::Message;
using discovery::ResponderLogic;
using detail::Datagram;
using detail::errorText;
using detail::Interface;
using detail::interfaces;
using detail::kGroup;
using detail::Socket;

constexpr std::uint64_t kRecheckUs = 5'000'000;  // interfaces and retries
constexpr std::size_t kMaxPacket = 9000;         // RFC 6762 section 17
constexpr int kBurst = 64;                       // datagrams handled before timers run again

// Error text shared between a worker thread and its owner.
class LastError {
 public:
    void set(std::string text) {
        std::lock_guard lock(mutex_);
        if (text == text_) return;
        if (!text.empty()) log::warn("mdns: {}", text);
        text_ = std::move(text);
    }
    std::string get() const {
        std::lock_guard lock(mutex_);
        return text_;
    }

 private:
    mutable std::mutex mutex_;
    std::string text_;
};

long long waitMs(std::uint64_t deadlineUs, std::uint64_t now) {
    return deadlineUs <= now ? 0 : static_cast<long long>((deadlineUs - now + 999) / 1000);
}

}  // namespace

// ---- responder -------------------------------------------------------------------------------

struct MdnsResponder::Impl {
    // Legacy queriers heard recently also get changes and the goodbye by unicast, because they do
    // not listen to the multicast group.
    struct Querier {
        Endpoint from;
        std::uint16_t id = 0;
        std::uint32_t address = 0;  // ours, towards this querier
        std::uint64_t seenUs = 0;
    };
    static constexpr std::size_t kMaxQueriers = 16;

    detail::Event wake{false};
    std::thread thread;
    LastError error;

    mutable std::mutex mutex;  // guards the four members below
    std::optional<discovery::ServiceInfo> pending;
    std::string instance;
    bool announced = false;
    bool stopping = false;

    // Worker thread only.
    Socket socket;
    std::vector<Interface> joined;
    std::vector<Querier> queriers;

    void sendToAll(const ResponderLogic& logic, bool goodbye) {
        for (const auto& i : joined)
            socket.multicast(logic.announcement(i.address, goodbye), i.address);
        const std::uint64_t now = nowUs();
        for (const auto& q : queriers) {
            if (now - q.seenUs < discovery::kDeviceExpiryUs)
                socket.send(logic.legacyNotice(q.id, q.address, goodbye), q.from);
        }
    }

    // (Re)opens the socket when the interfaces changed or it could not be opened before.
    void refresh(ResponderLogic& logic) {
        std::vector<Interface> current = interfaces();
        if (socket.valid() && current == joined) return;
        socket.close();
        joined.clear();
        queriers.clear();
        if (current.empty()) {
            error.set("no usable IPv4 network interface");
            return;
        }
        std::string problem;
        if (!socket.open(discovery::kMdnsPort, problem)) {
            error.set(problem);
            return;
        }
        std::vector<std::uint32_t> indexes;
        for (const auto& i : current) {
            // Membership is per interface, not per address.
            if (std::find(indexes.begin(), indexes.end(), i.index) == indexes.end()) {
                if (!socket.join(i.address)) {
                    problem = errorText("joining 224.0.0.251", WSAGetLastError());
                    continue;
                }
                indexes.push_back(i.index);
            }
            joined.push_back(i);
        }
        if (joined.empty()) {
            socket.close();
            error.set(problem);
            return;
        }
        error.set(problem);
        logic.restart(nowUs());
    }

    // Our address towards a datagram: the receiving interface's, in the sender's subnet if it has
    // several. onLink tells whether the sender is in that subnet.
    const Interface* route(const Datagram& d, bool& onLink) const {
        const Interface* found = nullptr;
        onLink = false;
        for (const auto& i : joined) {
            const bool inSubnet = i.subnet().contains(d.from.ip);
            if (d.interfaceIndex != 0 && i.index == d.interfaceIndex) {
                if (!found || inSubnet) found = &i;
                onLink = onLink || inSubnet;
            }
        }
        if (found) return found;
        for (const auto& i : joined) {
            if (!i.subnet().contains(d.from.ip)) continue;
            onLink = true;
            return &i;
        }
        return nullptr;
    }

    void receive(ResponderLogic& logic) {
        std::vector<std::uint8_t> buffer(kMaxPacket);
        Datagram d;
        for (int n = 0; n < kBurst && socket.receive(buffer, d); ++n) {
            const auto message = discovery::parse({buffer.data(), d.size});
            if (!message) continue;
            logic.observe(*message, nowUs());
            bool onLink = false;
            const Interface* via = route(d, onLink);
            if (!via) continue;
            const auto reply = logic.answer(*message, via->address, d.from.port);
            if (!reply) continue;
            if (reply->unicast) {
                if (!onLink) continue;  // no reflection to foreign networks
                socket.send(reply->message, d.from);
                if (d.from.port != discovery::kMdnsPort)
                    remember({d.from, message->id, via->address, nowUs()});
            } else {
                socket.multicast(reply->message, via->address);
            }
        }
    }

    void remember(const Querier& querier) {
        for (auto& q : queriers) {
            if (q.from == querier.from) {
                q = querier;
                return;
            }
        }
        if (queriers.size() < kMaxQueriers) {
            queriers.push_back(querier);
            return;
        }
        *std::min_element(queriers.begin(), queriers.end(), [](const Querier& a, const Querier& b) {
            return a.seenUs < b.seenUs;
        }) = querier;
    }

    void publish(const ResponderLogic& logic) {
        std::lock_guard lock(mutex);
        instance = logic.info().instance;
        announced = socket.valid() && logic.claimed();
    }

    void run(discovery::ServiceInfo info) {
        ResponderLogic logic(std::move(info));
        std::uint64_t recheckAt = 0;
        for (;;) {
            std::optional<discovery::ServiceInfo> change;
            {
                std::lock_guard lock(mutex);
                if (stopping) break;
                change.swap(pending);
            }
            if (change) {
                const ResponderLogic old = logic;
                const bool renamed = logic.update(std::move(*change), nowUs());
                if (renamed && old.claimed()) sendToAll(old, true);
            }
            std::uint64_t now = nowUs();
            if (now >= recheckAt) {
                refresh(logic);
                recheckAt = now + kRecheckUs;
            }
            std::uint64_t deadline = recheckAt;
            if (socket.valid()) {
                switch (logic.tick(nowUs())) {
                    case ResponderLogic::Action::SendProbe:
                        for (const auto& i : joined) socket.multicast(logic.probe(), i.address);
                        break;
                    case ResponderLogic::Action::SendAnnouncement:
                        sendToAll(logic, false);
                        break;
                    case ResponderLogic::Action::None:
                        break;
                }
                deadline = std::min(deadline, logic.nextActionUs());
            }
            publish(logic);
            detail::waitEither(wake, socket.ready, waitMs(deadline, nowUs()));
            receive(logic);
        }
        if (socket.valid() && logic.claimed()) sendToAll(logic, true);
        socket.close();
        joined.clear();
        queriers.clear();
    }
};

MdnsResponder::MdnsResponder() : impl_(std::make_unique<Impl>()) {}

MdnsResponder::~MdnsResponder() { stop(); }

void MdnsResponder::start(discovery::ServiceInfo info) {
    if (impl_->thread.joinable()) {
        update(std::move(info));
        return;
    }
    if (!detail::ensureWinsock()) {
        impl_->error.set("Winsock 2.2 is unavailable");
        return;
    }
    impl_->stopping = false;
    impl_->pending.reset();
    impl_->instance = discovery::ResponderLogic(info).info().instance;
    impl_->thread = std::thread([impl = impl_.get(), info = std::move(info)]() mutable {
        impl->run(std::move(info));
    });
}

void MdnsResponder::update(discovery::ServiceInfo info) {
    if (!impl_->thread.joinable()) return;
    {
        std::lock_guard lock(impl_->mutex);
        impl_->pending = std::move(info);
    }
    impl_->wake.set();
}

void MdnsResponder::stop() {
    if (!impl_->thread.joinable()) return;
    {
        std::lock_guard lock(impl_->mutex);
        impl_->stopping = true;
    }
    impl_->wake.set();
    impl_->thread.join();
    std::lock_guard lock(impl_->mutex);
    impl_->instance.clear();
    impl_->announced = false;
}

std::string MdnsResponder::instanceName() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->instance;
}

bool MdnsResponder::announced() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->announced;
}

std::string MdnsResponder::lastError() const { return impl_->error.get(); }

// ---- browser ---------------------------------------------------------------------------------

struct MdnsBrowser::Impl {
    detail::Event wake{false};
    std::thread thread;
    LastError error;
    std::atomic<bool> stopping{false};
    std::atomic<bool> active{false};

    void run(const Handler& handler) {
        Socket socket;
        discovery::DeviceCache cache;
        std::vector<DiscoveredDevice> delivered;
        std::vector<Interface> current;
        std::vector<std::uint8_t> buffer(kMaxPacket);
        const auto id = static_cast<std::uint16_t>(std::random_device{}() % 0xFFFF + 1);
        bool wasActive = false;
        int queries = 0;
        std::uint64_t queryAt = 0, interfacesAt = 0;

        const auto local = [&current] {
            std::vector<discovery::Subnet> out;
            for (const auto& i : current) out.push_back(i.subnet());
            return out;
        };

        while (!stopping) {
            std::uint64_t now = nowUs();
            const bool isActive = active;
            if (isActive && !wasActive) {
                queries = 0;
                queryAt = interfacesAt = now;
            }
            wasActive = isActive;

            if (isActive && now >= interfacesAt) {
                current = interfaces();
                interfacesAt = now + kRecheckUs;
                std::string problem;
                if (current.empty())
                    error.set("no usable IPv4 network interface");
                else if (!socket.valid() && !socket.open(0, problem))
                    error.set(problem);
                else
                    error.set({});
            }
            if (isActive && now >= queryAt) {
                if (socket.valid() && !current.empty()) {
                    Message query;
                    query.id = id;
                    query.questions.push_back(
                        {discovery::serviceTypeName(), discovery::kTypePtr, discovery::kClassIn,
                         false});
                    for (auto& q : cache.missing()) query.questions.push_back(std::move(q));
                    int sent = 0;
                    for (const auto& i : current)
                        sent += socket.multicast(query, i.address) ? 1 : 0;
                    if (sent == 0) {
                        error.set(errorText("sending the query", WSAGetLastError()));
                        socket.close();  // reopened at the next interface check
                    }
                    // At 0, 1 s, 3 s, then every 5 s.
                    const std::uint64_t gap = queries == 0 ? 1 : queries == 1 ? 2 : 5;
                    queryAt = now + gap * 1'000'000;
                    ++queries;
                } else {
                    queryAt = now + kRecheckUs;
                    interfacesAt = std::min(interfacesAt, queryAt);
                }
            }

            cache.expire(nowUs());
            std::vector<DiscoveredDevice> list;
            for (auto& d : cache.devices(local())) {
                const Endpoint endpoint{d.address, d.info.port};
                list.push_back({std::move(d.info), endpoint});
            }
            if (list != delivered && !stopping) {
                delivered = std::move(list);
                if (handler) handler(delivered);
            }

            // Wake at least once a second while there are entries that may expire.
            now = nowUs();
            std::uint64_t deadline = now + (delivered.empty() ? 60'000'000 : 1'000'000);
            if (isActive) deadline = std::min({deadline, queryAt, interfacesAt});
            detail::waitEither(wake, socket.ready, waitMs(deadline, now));

            Datagram d;
            for (int n = 0; n < kBurst && socket.receive(buffer, d); ++n) {
                if (d.from.port != discovery::kMdnsPort) continue;
                const bool onLink =
                    std::any_of(current.begin(), current.end(), [&d](const Interface& i) {
                        return i.subnet().contains(d.from.ip);
                    });
                if (!onLink) continue;
                const auto message = discovery::parse({buffer.data(), d.size});
                if (!message || message->id != id) continue;
                cache.add(*message, d.from.ip, nowUs());
            }
        }
    }
};

MdnsBrowser::MdnsBrowser() : impl_(std::make_unique<Impl>()) {}

MdnsBrowser::~MdnsBrowser() { stop(); }

void MdnsBrowser::start(Handler handler) {
    stop();
    if (impl_->thread.joinable()) return;  // called from the handler
    if (!detail::ensureWinsock()) {
        impl_->error.set("Winsock 2.2 is unavailable");
        return;
    }
    impl_->stopping = false;
    impl_->active = false;
    impl_->thread = std::thread(
        [impl = impl_.get(), handler = std::move(handler)] { impl->run(handler); });
}

void MdnsBrowser::stop() {
    if (!impl_->thread.joinable()) return;
    impl_->stopping = true;
    impl_->wake.set();
    if (impl_->thread.get_id() != std::this_thread::get_id()) impl_->thread.join();
}

void MdnsBrowser::setActive(bool active) {
    impl_->active = active;
    impl_->wake.set();
}

std::string MdnsBrowser::lastError() const { return impl_->error.get(); }

}  // namespace ed::net
