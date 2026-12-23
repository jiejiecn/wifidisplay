// SPDX-License-Identifier: GPL-3.0-only
// TCP control-channel framing, docs/03-protocol.md section 3.1: u32 little-endian length (1..65536)
// followed by an opaque body (Protobuf Envelope, see control_messages.h).
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ed::proto {

inline constexpr std::size_t kFrameLengthBytes = 4;
inline constexpr std::size_t kMaxControlBody = 65536;

// Returns length prefix + body, or nullopt if body is empty or larger than 65536 bytes.
std::optional<std::vector<std::uint8_t>> encodeFrame(std::span<const std::uint8_t> body);

enum class FramingError : std::uint8_t { None = 0, ZeroLength, Oversize };

// Incremental decoder: feed() arbitrary byte chunks (half frames, several frames per read), then
// call next() until it returns nullopt. A bad length is a sticky protocol error: the caller must
// disconnect; frames completed before the bad header are still returned by next().
class FrameDecoder {
 public:
  void feed(std::span<const std::uint8_t> bytes);
  std::optional<std::vector<std::uint8_t>> next();
  FramingError error() const { return error_; }
  bool failed() const { return error_ != FramingError::None; }
  std::size_t bufferedBytes() const { return buf_.size() - pos_; }

 private:
  std::vector<std::uint8_t> buf_;
  std::size_t pos_ = 0;
  FramingError error_ = FramingError::None;
};

}  // namespace ed::proto
