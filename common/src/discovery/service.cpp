// SPDX-License-Identifier: GPL-3.0-only
#include "ed/discovery/service.h"

#include <charconv>

namespace ed::discovery {
namespace {

// Length of the valid UTF-8 sequence at the start of `s`, 0 if there is none.
std::size_t sequenceLength(std::string_view s) {
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(s[i]); };
    const unsigned char first = byte(0);
    if (first < 0x80) return 1;
    std::size_t n = 0;
    unsigned char low = 0x80, high = 0xBF;  // allowed range of the second byte
    if (first >= 0xC2 && first <= 0xDF) {
        n = 2;
    } else if (first >= 0xE0 && first <= 0xEF) {
        n = 3;
        if (first == 0xE0) low = 0xA0;
        if (first == 0xED) high = 0x9F;  // surrogates
    } else if (first >= 0xF0 && first <= 0xF4) {
        n = 4;
        if (first == 0xF0) low = 0x90;
        if (first == 0xF4) high = 0x8F;
    } else {
        return 0;
    }
    if (s.size() < n || byte(1) < low || byte(1) > high) return 0;
    for (std::size_t i = 2; i < n; ++i)
        if ((byte(i) & 0xC0) != 0x80) return 0;
    return n;
}

}  // namespace

const char* toString(DeviceState state) {
    switch (state) {
        case DeviceState::Pairing: return "pairing";
        case DeviceState::Paired: return "paired";
        case DeviceState::Busy: return "busy";
        case DeviceState::Unknown: break;
    }
    return "";
}

std::string truncateUtf8(std::string_view text, std::size_t maxBytes) {
    if (text.size() <= maxBytes) return std::string(text);
    std::size_t end = maxBytes;
    // At most three continuation bytes belong to one character.
    for (int i = 0; i < 3 && end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80; ++i)
        --end;
    return std::string(text.substr(0, end));
}

std::string sanitizeUtf8(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    while (!text.empty()) {
        const std::size_t n = sequenceLength(text);
        const auto first = static_cast<unsigned char>(text.front());
        if (n == 0 || (n == 1 && (first < 0x20 || first == 0x7F)))
            out += "\xEF\xBF\xBD";
        else
            out += text.substr(0, n);
        text.remove_prefix(n == 0 ? 1 : n);
    }
    return out;
}

std::string instanceLabel(std::string_view name, int number) {
    const std::string suffix = number >= 2 ? " (" + std::to_string(number) + ")" : "";
    std::string base = truncateUtf8(name, kMaxLabelBytes - suffix.size());
    if (base.empty()) base = "Display";
    return base + suffix;
}

std::string hostLabel(std::string_view id) {
    std::string out = "ed-";
    for (const char c : id) {
        if (out.size() == 11) break;
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) out += c;
        if (c >= 'A' && c <= 'F') out += static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::vector<std::string> toTxt(const ServiceInfo& info) {
    std::vector<std::string> out;
    const auto add = [&out](const char* key, std::string_view value) {
        std::string s = std::string(key) + "=";
        s += truncateUtf8(value, 255 - s.size());
        out.push_back(std::move(s));
    };
    add("id", info.id);
    add("name", info.name);
    add("ver", info.version);
    add("proto", std::to_string(info.protocol));
    add("state", toString(info.state));
    add("fp", info.fingerprint);
    add("auto", info.autoConnect ? "1" : "0");
    return out;
}

bool fromTxt(const std::vector<std::string>& txt, ServiceInfo& info) {
    const auto find = [&txt](const char* key) -> std::string_view {
        for (const auto& entry : txt) {
            const std::size_t eq = entry.find('=');
            if (eq == std::string::npos) continue;
            if (sameLabel(entry.substr(0, eq), key)) return std::string_view(entry).substr(eq + 1);
        }
        return {};
    };
    info.id = sanitizeUtf8(find("id"));
    info.name = sanitizeUtf8(find("name"));
    info.version = sanitizeUtf8(find("ver"));
    info.fingerprint = sanitizeUtf8(find("fp"));
    info.autoConnect = find("auto") == "1";
    info.protocol = 0;
    const std::string_view proto = find("proto");
    int value = 0;
    const auto [end, error] = std::from_chars(proto.data(), proto.data() + proto.size(), value);
    if (error == std::errc{} && end == proto.data() + proto.size() && value > 0)
        info.protocol = value;
    info.state = DeviceState::Unknown;
    for (const DeviceState s : {DeviceState::Pairing, DeviceState::Paired, DeviceState::Busy})
        if (find("state") == toString(s)) info.state = s;
    return !info.id.empty();
}

Name serviceTypeName() { return {"_virtdisp", "_tcp", "local"}; }
Name metaQueryName() { return {"_services", "_dns-sd", "_udp", "local"}; }
Name instanceName(const std::string& label) { return {label, "_virtdisp", "_tcp", "local"}; }
Name hostName(const std::string& label) { return {label, "local"}; }

}  // namespace ed::discovery
