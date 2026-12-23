// SPDX-License-Identifier: GPL-3.0-only
// Per-session frame reassembly with bounded memory and loss detection.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <vector>

#include "ed/proto/media_packet.h"
#include "ed/proto/packet_cipher.h"

namespace ed::proto {

// A jump of more than this many frame ids is a discontinuity, not a loss burst.
inline constexpr std::uint32_t kMaxLossGap = 1024;

struct ReassemblerConfig {
  std::uint32_t sessionId = 0;
  std::size_t maxInFlightFrames = 8;
  std::size_t maxFrameBytes = 4 * 1024 * 1024;  // larger frames are rejected as malformed
  // Non-null: the session is encrypted (section 4.1). Only sealed packets are accepted, each
  // packetSeq once. Null: sealed packets are rejected. Not owned.
  IPacketCipher* cipher = nullptr;
};

struct CompletedFrame {
  std::uint32_t frameId = 0;
  bool keyframe = false;
  std::uint32_t sendTimestampUs = 0;  // from the first chunk that arrived for the frame
  std::vector<std::uint8_t> data;
};

struct ReassemblerStats {
  std::uint64_t packetsReceived = 0;   // every push() call
  std::uint64_t duplicatePackets = 0;  // chunk already held for an in-flight frame
  std::uint64_t stalePackets = 0;      // frame already completed / skipped (not newer than last)
  std::uint64_t wrongSession = 0;
  std::uint64_t ignoredNonVideo = 0;   // Fec / Config packets (handled elsewhere)
  std::uint64_t malformedPackets = 0;  // parse errors, oversize frames, inconsistent chunkCount
  std::uint64_t framesCompleted = 0;
  std::uint64_t streamDiscontinuities = 0;  // frameId jumps > kMaxLossGap (stream restart)
  std::uint64_t framesDropped = 0;     // lost frame ids, counted when a newer frame completes
  std::uint64_t authFailures = 0;      // sealed packets that did not open (also malformed)
  std::uint64_t replayedPackets = 0;   // packetSeq seen before or too old (returned as Duplicate)
};

enum class PushResult : std::uint8_t {
  Accepted,        // chunk stored, frame still incomplete
  FrameCompleted,  // frame finished; fetch with pop()
  Duplicate,
  Stale,
  WrongSession,
  Ignored,         // non-Video type
  Malformed,
};

// Not thread-safe. Frames are emitted in increasing frameId order using RFC 1982 serial-number
// arithmetic, so uint32 wraparound is handled.
class Reassembler {
 public:
  explicit Reassembler(ReassemblerConfig cfg = {});

  PushResult push(std::span<const std::uint8_t> packet);

  // Pops the oldest completed frame, if any.
  std::optional<CompletedFrame> pop();

  // True initially and after any loss/discontinuity, until a keyframe completes. Frames completed while true are still
  // emitted (the caller decides whether to feed the decoder); CompletedFrame::keyframe tells which.
  bool keyframeNeeded() const { return keyframeNeeded_; }

  const ReassemblerStats& stats() const { return stats_; }
  std::size_t inFlightFrames() const { return pending_.size(); }
  // Forget all state and stats (new stream); keeps config and, for an encrypted session, the
  // replay window.
  void reset();

 private:
  struct Pending {
    std::uint32_t frameId = 0;
    std::uint16_t chunkCount = 0;
    std::uint16_t received = 0;
    bool keyframe = false;
    std::uint32_t sendTimestampUs = 0;
    std::vector<std::uint8_t> buffer;     // chunkCount * kMaxPayload; chunk i at i * kMaxPayload
    std::vector<std::uint16_t> chunkLen;  // 0 = chunk not received (payloads are never empty)
  };

  static bool serialNewer(std::uint32_t a, std::uint32_t b) {
    return static_cast<std::int32_t>(a - b) > 0;
  }
  void markLoss(std::uint64_t frames);
  void complete(std::size_t idx);

  ReassemblerConfig cfg_;
  ReassemblerStats stats_{};
  std::vector<Pending> pending_;
  std::deque<CompletedFrame> ready_;
  bool hasLast_ = false;
  std::uint32_t lastEmitted_ = 0;
  bool keyframeNeeded_ = true;  // true until the first keyframe completes
  ReplayWindow replay_;
  std::array<std::uint8_t, kMaxPayload> plain_{};  // the opened chunk, no allocation per packet
};

}  // namespace ed::proto
