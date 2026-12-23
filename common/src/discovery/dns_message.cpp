// SPDX-License-Identifier: GPL-3.0-only
#include "ed/discovery/dns_message.h"

#include <algorithm>

namespace ed::discovery {
namespace {

constexpr std::uint16_t kTopBit = 0x8000;  // cache-flush / unicast-response
constexpr int kMaxPointerJumps = 64;

class Writer {
 public:
    std::vector<std::uint8_t> out;
    bool ok = true;

    void u8(std::uint8_t v) { out.push_back(v); }
    void u16(std::uint16_t v) {
        u8(static_cast<std::uint8_t>(v >> 8));
        u8(static_cast<std::uint8_t>(v));
    }
    void u32(std::uint32_t v) {
        u16(static_cast<std::uint16_t>(v >> 16));
        u16(static_cast<std::uint16_t>(v));
    }
    void count(std::size_t n) {
        ok = ok && n <= 0xFFFF;
        u16(static_cast<std::uint16_t>(n));
    }
    void bytes(const std::string& s) { out.insert(out.end(), s.begin(), s.end()); }
    void name(const Name& n) {
        std::size_t total = 1;
        for (const auto& label : n) {
            if (label.empty() || label.size() > kMaxLabelBytes) {
                ok = false;
                return;
            }
            total += label.size() + 1;
            u8(static_cast<std::uint8_t>(label.size()));
            bytes(label);
        }
        ok = ok && total <= kMaxNameBytes;
        u8(0);
    }
    void record(const Record& r) {
        name(r.name);
        u16(r.type);
        u16(static_cast<std::uint16_t>((r.cls & ~kTopBit) | (r.cacheFlush ? kTopBit : 0)));
        u32(r.ttl);
        const std::size_t lengthAt = out.size();
        u16(0);
        switch (r.type) {
            case kTypeA:
                u32(r.address);
                break;
            case kTypePtr:
                name(r.target);
                break;
            case kTypeSrv:
                u16(r.priority);
                u16(r.weight);
                u16(r.port);
                name(r.target);
                break;
            case kTypeTxt:
                // RFC 6763 section 6.1: an empty TXT record is one empty string.
                if (r.txt.empty()) u8(0);
                for (const auto& s : r.txt) {
                    ok = ok && s.size() <= 255;
                    u8(static_cast<std::uint8_t>(s.size()));
                    bytes(s);
                }
                break;
            default:
                out.insert(out.end(), r.data.begin(), r.data.end());
                break;
        }
        const std::size_t length = out.size() - lengthAt - 2;
        ok = ok && length <= 0xFFFF;
        out[lengthAt] = static_cast<std::uint8_t>(length >> 8);
        out[lengthAt + 1] = static_cast<std::uint8_t>(length);
    }
};

class Reader {
 public:
    explicit Reader(std::span<const std::uint8_t> data) : data_(data) {}

    std::size_t pos() const { return pos_; }
    std::size_t remaining() const { return data_.size() - pos_; }

    bool u8(std::uint8_t& v) {
        if (remaining() < 1) return false;
        v = data_[pos_++];
        return true;
    }
    bool u16(std::uint16_t& v) {
        if (remaining() < 2) return false;
        v = static_cast<std::uint16_t>((data_[pos_] << 8) | data_[pos_ + 1]);
        pos_ += 2;
        return true;
    }
    bool u32(std::uint32_t& v) {
        std::uint16_t hi = 0, lo = 0;
        if (!u16(hi) || !u16(lo)) return false;
        v = (std::uint32_t{hi} << 16) | lo;
        return true;
    }
    bool bytes(std::size_t n, std::string& v) {
        if (remaining() < n) return false;
        v.assign(reinterpret_cast<const char*>(data_.data()) + pos_, n);
        pos_ += n;
        return true;
    }
    bool name(Name& out) {
        std::size_t at = pos_;
        std::size_t limit = pos_;  // a pointer must go before everything visited so far
        std::size_t total = 1;
        bool jumped = false;
        int jumps = 0;
        for (;;) {
            if (at >= data_.size()) return false;
            const std::uint8_t length = data_[at];
            if (length == 0) {
                if (!jumped) pos_ = at + 1;
                return true;
            }
            if ((length & 0xC0) == 0xC0) {
                if (at + 1 >= data_.size() || ++jumps > kMaxPointerJumps) return false;
                const std::size_t target =
                    (static_cast<std::size_t>(length & 0x3F) << 8) | data_[at + 1];
                if (target >= limit) return false;
                if (!jumped) pos_ = at + 2;
                jumped = true;
                at = limit = target;
                continue;
            }
            if ((length & 0xC0) != 0) return false;
            total += length + 1u;
            if (total > kMaxNameBytes || data_.size() - at - 1 < length) return false;
            out.emplace_back(reinterpret_cast<const char*>(data_.data()) + at + 1, length);
            at += 1u + length;
        }
    }
    bool record(Record& r) {
        std::uint16_t cls = 0, length = 0;
        if (!name(r.name) || !u16(r.type) || !u16(cls) || !u32(r.ttl) || !u16(length)) return false;
        r.cacheFlush = (cls & kTopBit) != 0;
        r.cls = static_cast<std::uint16_t>(cls & ~kTopBit);
        if (remaining() < length) return false;
        const std::size_t end = pos_ + length;
        switch (r.type) {
            case kTypeA:
                if (length != 4) return false;
                return u32(r.address);
            case kTypePtr:
                return name(r.target) && pos_ == end;
            case kTypeSrv:
                return u16(r.priority) && u16(r.weight) && u16(r.port) && name(r.target) &&
                       pos_ == end;
            case kTypeTxt:
                while (pos_ < end) {
                    std::uint8_t n = 0;
                    std::string s;
                    if (!u8(n) || n > end - pos_ || !bytes(n, s)) return false;
                    if (!s.empty()) r.txt.push_back(std::move(s));
                }
                return true;
            default:
                r.data.assign(data_.begin() + pos_, data_.begin() + end);
                pos_ = end;
                return true;
        }
    }

 private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
};

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

}  // namespace

bool sameLabel(const std::string& a, const std::string& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](char x, char y) { return lower(x) == lower(y); });
}

bool sameName(const Name& a, const Name& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), sameLabel);
}

std::vector<std::uint8_t> encode(const Message& m) {
    Writer w;
    w.u16(m.id);
    w.u16(m.flags);
    w.count(m.questions.size());
    w.count(m.answers.size());
    w.count(m.authorities.size());
    w.count(m.additionals.size());
    for (const auto& q : m.questions) {
        w.name(q.name);
        w.u16(q.type);
        w.u16(static_cast<std::uint16_t>((q.cls & ~kTopBit) | (q.unicastResponse ? kTopBit : 0)));
    }
    for (const auto* section : {&m.answers, &m.authorities, &m.additionals})
        for (const auto& r : *section) w.record(r);
    if (!w.ok) return {};
    return std::move(w.out);
}

std::optional<Message> parse(std::span<const std::uint8_t> packet) {
    Reader r(packet);
    Message m;
    std::uint16_t counts[4]{};
    if (!r.u16(m.id) || !r.u16(m.flags)) return std::nullopt;
    for (auto& c : counts)
        if (!r.u16(c)) return std::nullopt;

    for (std::uint16_t i = 0; i < counts[0]; ++i) {
        Question q;
        std::uint16_t cls = 0;
        if (!r.name(q.name) || !r.u16(q.type) || !r.u16(cls)) return std::nullopt;
        q.unicastResponse = (cls & kTopBit) != 0;
        q.cls = static_cast<std::uint16_t>(cls & ~kTopBit);
        m.questions.push_back(std::move(q));
    }
    std::vector<Record>* sections[] = {&m.answers, &m.authorities, &m.additionals};
    for (int s = 0; s < 3; ++s) {
        for (std::uint16_t i = 0; i < counts[s + 1]; ++i) {
            Record record;
            if (!r.record(record)) return std::nullopt;
            sections[s]->push_back(std::move(record));
        }
    }
    return m;
}

}  // namespace ed::discovery
