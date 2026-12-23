// SPDX-License-Identifier: GPL-3.0-only
#include "ed/proto/control_framing.h"

#include <algorithm>

namespace ed::proto {

std::optional<std::vector<std::uint8_t>> encodeFrame(std::span<const std::uint8_t> body) {
  if (body.empty() || body.size() > kMaxControlBody) return std::nullopt;
  std::vector<std::uint8_t> out;
  out.reserve(kFrameLengthBytes + body.size());
  const auto len = static_cast<std::uint32_t>(body.size());
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(len >> (8 * i)));
  out.insert(out.end(), body.begin(), body.end());
  return out;
}

void FrameDecoder::feed(std::span<const std::uint8_t> bytes) {
  if (failed()) return;
  buf_.insert(buf_.end(), bytes.begin(), bytes.end());
}

std::optional<std::vector<std::uint8_t>> FrameDecoder::next() {
  if (failed() || buf_.size() - pos_ < kFrameLengthBytes) return std::nullopt;
  const std::uint8_t* p = buf_.data() + pos_;
  const std::uint32_t len = static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
                            (static_cast<std::uint32_t>(p[2]) << 16) |
                            (static_cast<std::uint32_t>(p[3]) << 24);
  if (len == 0) {
    error_ = FramingError::ZeroLength;
    return std::nullopt;
  }
  if (len > kMaxControlBody) {
    error_ = FramingError::Oversize;
    return std::nullopt;
  }
  if (buf_.size() - pos_ < kFrameLengthBytes + len) return std::nullopt;
  std::vector<std::uint8_t> body(p + kFrameLengthBytes, p + kFrameLengthBytes + len);
  pos_ += kFrameLengthBytes + len;
  if (pos_ == buf_.size()) {
    buf_.clear();
    pos_ = 0;
  } else if (pos_ > 65536) {
    buf_.erase(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(pos_));
    pos_ = 0;
  }
  return body;
}

}  // namespace ed::proto
