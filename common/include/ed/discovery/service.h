// SPDX-License-Identifier: GPL-3.0-only
// The _virtdisp._tcp service and its TXT record (docs/03-protocol.md section 1).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "ed/discovery/dns_message.h"

namespace ed::discovery {

enum class DeviceState { Unknown, Pairing, Paired, Busy };

const char* toString(DeviceState state);  // "pairing", "paired", "busy", "" for Unknown

struct ServiceInfo {
    std::string instance;  // DNS-SD instance name (UTF-8); empty: derived from `name`
    std::string id;        // device UUID
    std::string name;      // display name (UTF-8)
    std::string version;   // software version
    int protocol = 0;      // control protocol version, 0 = not given
    DeviceState state = DeviceState::Unknown;
    std::string fingerprint;  // first 8 bytes of the identity key, lower case hex
    bool autoConnect = false;
    std::uint16_t port = 0;  // control channel TCP port (SRV record, not part of TXT)

    bool operator==(const ServiceInfo&) const = default;
};

// TXT strings "key=value"; values that would exceed 255 bytes are cut at a character boundary.
std::vector<std::string> toTxt(const ServiceInfo& info);
// Fills the TXT fields of `info` (not instance and port). Unknown keys are ignored, the first
// occurrence of a key wins, invalid UTF-8 and control characters are replaced. False without an id.
bool fromTxt(const std::vector<std::string>& txt, ServiceInfo& info);

// The longest prefix of at most maxBytes that does not split a UTF-8 character.
std::string truncateUtf8(std::string_view text, std::size_t maxBytes);
// Valid UTF-8 without control characters; offending bytes become U+FFFD.
std::string sanitizeUtf8(std::string_view text);
// Instance label of at most 63 bytes; number >= 2 appends " (number)".
std::string instanceLabel(std::string_view name, int number = 1);
// "ed-" + the first 8 hex digits of the id.
std::string hostLabel(std::string_view id);

Name serviceTypeName();  // _virtdisp._tcp.local
Name metaQueryName();    // _services._dns-sd._udp.local
Name instanceName(const std::string& instanceLabel);
Name hostName(const std::string& hostLabel);

}  // namespace ed::discovery
