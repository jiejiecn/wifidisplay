// SPDX-License-Identifier: GPL-3.0-only
#include "ed/proto/reassembler.h"

#include <algorithm>
#include <cstring>

namespace ed::proto {

Reassembler::Reassembler(ReassemblerConfig cfg) : cfg_(cfg) {
  if (cfg_.maxInFlightFrames == 0) cfg_.maxInFlightFrames = 1;
}

void Reassembler::reset() {
  stats_ = {};
  pending_.clear();
  ready_.clear();
  hasLast_ = false;
  lastEmitted_ = 0;
  keyframeNeeded_ = true;  // a decoder can only start at a keyframe
}

void Reassembler::markLoss(std::uint64_t frames) {
  if (frames == 0) return;
  stats_.framesDropped += frames;
  keyframeNeeded_ = true;
}

std::optional<CompletedFrame> Reassembler::pop() {
  if (ready_.empty()) return std::nullopt;
  CompletedFrame f = std::move(ready_.front());
  ready_.pop_front();
  return f;
}

void Reassembler::complete(std::size_t idx) {
  Pending p = std::move(pending_[idx]);
  pending_.erase(pending_.begin() + static_cast<std::ptrdiff_t>(idx));

  // Every frame id between the last emitted frame and this one never completed: lost. This covers
  // older in-flight frames (discarded below) and frames of which no packet ever arrived.
  if (hasLast_) {
    const std::uint32_t gap = p.frameId - lastEmitted_ - 1;
    if (gap > kMaxLossGap) {
      // Implausibly large jump: treat as a stream restart, not as `gap` lost frames.
      ++stats_.streamDiscontinuities;
      keyframeNeeded_ = true;
    } else {
      markLoss(gap);
    }
  }
  std::erase_if(pending_, [&](const Pending& o) { return !serialNewer(o.frameId, p.frameId); });

  CompletedFrame f;
  f.frameId = p.frameId;
  f.keyframe = p.keyframe;
  f.sendTimestampUs = p.sendTimestampUs;
  std::size_t total = 0;
  for (auto l : p.chunkLen) total += l;
  f.data.resize(total);
  std::size_t off = 0;
  for (std::size_t i = 0; i < p.chunkCount; ++i) {
    std::memcpy(f.data.data() + off, p.buffer.data() + i * kMaxPayload, p.chunkLen[i]);
    off += p.chunkLen[i];
  }
  hasLast_ = true;
  lastEmitted_ = p.frameId;
  ++stats_.framesCompleted;
  if (f.keyframe) keyframeNeeded_ = false;
  ready_.push_back(std::move(f));
}

PushResult Reassembler::push(std::span<const std::uint8_t> packet) {
  ++stats_.packetsReceived;
  const ParseResult r = parse(packet);
  if (!r.ok()) {
    ++stats_.malformedPackets;
    return PushResult::Malformed;
  }
  const PacketHeader& h = r.header;
  if (h.sessionId != cfg_.sessionId) {
    ++stats_.wrongSession;
    return PushResult::WrongSession;
  }
  if (h.type != PacketType::Video) {
    ++stats_.ignoredNonVideo;
    return PushResult::Ignored;
  }
  // A session is either sealed or not; packets of the other kind are dropped.
  std::span<const std::uint8_t> payload = r.payload;
  if (h.encrypted() != (cfg_.cipher != nullptr)) {
    ++stats_.malformedPackets;
    return PushResult::Malformed;
  }
  if (cfg_.cipher) {
    if (h.headerLen != kEncryptedHeaderSize || payload.size() < kPacketTagSize) {
      ++stats_.malformedPackets;
      return PushResult::Malformed;
    }
    const std::uint64_t seq = readPacketSeq(packet);
    if (!replay_.fresh(seq)) {
      ++stats_.replayedPackets;
      return PushResult::Duplicate;
    }
    const std::span<std::uint8_t> plain(plain_.data(), payload.size() - kPacketTagSize);
    if (!cfg_.cipher->open(seq, packet.first(kEncryptedHeaderSize), payload, plain)) {
      ++stats_.authFailures;
      ++stats_.malformedPackets;
      return PushResult::Malformed;
    }
    replay_.add(seq);  // only authentic packets move the window
    payload = plain;
  }
  // Empty chunks are never produced by the fragmenter.
  if (payload.empty()) {
    ++stats_.malformedPackets;
    return PushResult::Malformed;
  }
  if (hasLast_ && !serialNewer(h.frameId, lastEmitted_)) {
    ++stats_.stalePackets;
    return PushResult::Stale;
  }

  auto it = std::find_if(pending_.begin(), pending_.end(),
                         [&](const Pending& p) { return p.frameId == h.frameId; });
  if (it == pending_.end()) {
    // chunkCount chunks carry at least (chunkCount-1)*1400+1 bytes.
    // (a sealed chunk holds at most 1384 bytes.)
    const std::size_t chunkBytes = cfg_.cipher ? kMaxEncryptedChunk : kMaxPayload;
    if ((static_cast<std::size_t>(h.chunkCount) - 1) * chunkBytes + 1 > cfg_.maxFrameBytes) {
      ++stats_.malformedPackets;
      return PushResult::Malformed;
    }
    if (pending_.size() >= cfg_.maxInFlightFrames) {
      auto oldest = std::min_element(pending_.begin(), pending_.end(),
                                     [](const Pending& a, const Pending& b) {
                                       return serialNewer(b.frameId, a.frameId);
                                     });
      if (serialNewer(oldest->frameId, h.frameId)) {
        // The new frame is older than everything held: drop it instead of evicting.
        keyframeNeeded_ = true;  // counted in framesDropped when a later frame completes
        return PushResult::Stale;
      }
      pending_.erase(oldest);
      keyframeNeeded_ = true;  // counted in framesDropped when a later frame completes
    }
    Pending p;
    p.frameId = h.frameId;
    p.chunkCount = h.chunkCount;
    p.keyframe = h.keyframe();
    p.sendTimestampUs = h.sendTimestampUs;
    p.buffer.resize(static_cast<std::size_t>(h.chunkCount) * kMaxPayload);
    p.chunkLen.assign(h.chunkCount, 0);
    pending_.push_back(std::move(p));
    it = pending_.end() - 1;
  } else if (it->chunkCount != h.chunkCount) {
    // Inconsistent stream: discard the whole frame and count it lost.
    ++stats_.malformedPackets;
    pending_.erase(it);
    keyframeNeeded_ = true;  // counted in framesDropped when a later frame completes
    return PushResult::Malformed;
  }

  if (it->chunkLen[h.chunkIndex] != 0) {
    ++stats_.duplicatePackets;
    return PushResult::Duplicate;
  }
  std::memcpy(it->buffer.data() + static_cast<std::size_t>(h.chunkIndex) * kMaxPayload,
              payload.data(), payload.size());
  it->chunkLen[h.chunkIndex] = static_cast<std::uint16_t>(payload.size());
  ++it->received;

  if (it->received == it->chunkCount) {
    std::size_t bytes = 0;
    for (auto l : it->chunkLen) bytes += l;
    if (bytes > cfg_.maxFrameBytes) {
      ++stats_.malformedPackets;
      pending_.erase(it);
      keyframeNeeded_ = true;  // counted in framesDropped when a later frame completes
      return PushResult::Malformed;
    }
    complete(static_cast<std::size_t>(it - pending_.begin()));
    return PushResult::FrameCompleted;
  }
  return PushResult::Accepted;
}

}  // namespace ed::proto
