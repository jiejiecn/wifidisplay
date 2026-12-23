// SPDX-License-Identifier: GPL-3.0-only
// Automatic discovery over mDNS / DNS-SD (docs/03-protocol.md section 1): the Display answers with
// MdnsResponder, the Host looks with MdnsBrowser. Neither fails permanently: without a network or
// UDP port 5353 they retry every 5 s and report the reason in lastError().
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "ed/discovery/service.h"
#include "ed/net/endpoint.h"

namespace ed::net {

// start(), update() and stop() are called from one owner thread; the queries are answered on an
// internal thread.
class MdnsResponder {
 public:
    MdnsResponder();
    ~MdnsResponder();  // stop()
    MdnsResponder(const MdnsResponder&) = delete;
    MdnsResponder& operator=(const MdnsResponder&) = delete;

    // Probes for the name (about 750 ms), then announces. A running responder is updated instead.
    void start(discovery::ServiceInfo info);
    // Announces the new data. Ignored when not started.
    void update(discovery::ServiceInfo info);
    // Sends the goodbye (TTL 0) and ends the thread.
    void stop();

    // The instance name in use, e.g. "name (2)" after a conflict. Empty when stopped.
    std::string instanceName() const;
    // True once the name is claimed and queries are answered.
    bool announced() const;
    // Empty while everything works.
    std::string lastError() const;

 private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct DiscoveredDevice {
    discovery::ServiceInfo info;
    Endpoint endpoint;  // address of the device and its control port

    bool operator==(const DiscoveredDevice&) const = default;
};

class MdnsBrowser {
 public:
    // Gets the complete list (sorted by id) whenever it changed. Runs on the browser thread.
    using Handler = std::function<void(const std::vector<DiscoveredDevice>&)>;

    MdnsBrowser();
    ~MdnsBrowser();  // stop(); must not run inside the handler
    MdnsBrowser(const MdnsBrowser&) = delete;
    MdnsBrowser& operator=(const MdnsBrowser&) = delete;

    // Starts the thread, inactive. A running browser is stopped first.
    void start(Handler handler);
    // No handler call after it returned (from inside the handler: after the handler returns).
    void stop();
    // While active, queries go out at once, after 1 s, after 3 s, then every 5 s. Entries without a
    // reply for 15 s are removed, also while inactive. Safe from any thread.
    void setActive(bool active);
    std::string lastError() const;

 private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ed::net
