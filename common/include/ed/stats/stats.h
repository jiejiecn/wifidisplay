// SPDX-License-Identifier: GPL-3.0-only
// Statistics feeding the Display OSD (latency, jitter, bitrate, fps, loss). The library never reads
// a clock: every call takes timestamps (microseconds, monotonic, caller-defined epoch).
#pragma once

#include <cstdint>
#include <deque>
#include <vector>

namespace ed::stats {

// RFC 3550 section 6.4.1 interarrival jitter: J += (|D| - J) / 16,
// D = (arrival_j - arrival_i) - (send_j - send_i). The send timestamp is the 32-bit wrapping
// sendTimestampUs of the media header (wrap handled); arrival is a 64-bit clock in microseconds.
class JitterEstimator {
 public:
  void update(std::uint32_t sendTimestampUs, std::int64_t arrivalUs);
  double jitterUs() const { return jitter_; }
  std::uint64_t samples() const { return samples_; }
  void reset();

 private:
  bool has_ = false;
  std::uint32_t prevSend_ = 0;
  std::int64_t prevArrival_ = 0;
  double jitter_ = 0.0;
  std::uint64_t samples_ = 0;
};

// Bits per second over the trailing window. The divisor is always the full window, so a stream
// that just started reads low until the window fills.
class BitrateMeter {
 public:
  explicit BitrateMeter(std::int64_t windowUs = 1'000'000) : windowUs_(windowUs) {}
  void addBytes(std::int64_t nowUs, std::uint64_t bytes);
  double bitsPerSecond(std::int64_t nowUs);

 private:
  struct Sample { std::int64_t t; std::uint64_t bytes; };
  void prune(std::int64_t nowUs);
  std::int64_t windowUs_;
  std::deque<Sample> samples_;
  std::uint64_t sum_ = 0;
};

// Frames per second over the trailing window (event count * 1e6 / window).
class FpsMeter {
 public:
  explicit FpsMeter(std::int64_t windowUs = 1'000'000) : windowUs_(windowUs) {}
  void tick(std::int64_t nowUs);
  double fps(std::int64_t nowUs);

 private:
  void prune(std::int64_t nowUs);
  std::int64_t windowUs_;
  std::deque<std::int64_t> ticks_;
};

// Loss ratio lost / (received + lost) over the trailing window; units are caller-defined
// (packets or frames).
class LossTracker {
 public:
  explicit LossTracker(std::int64_t windowUs = 1'000'000) : windowUs_(windowUs) {}
  void add(std::int64_t nowUs, std::uint64_t received, std::uint64_t lost);
  double lossRate(std::int64_t nowUs);  // 0 when no data in the window
  std::uint64_t totalReceived() const { return totalReceived_; }
  std::uint64_t totalLost() const { return totalLost_; }

 private:
  struct Sample { std::int64_t t; std::uint64_t received; std::uint64_t lost; };
  void prune(std::int64_t nowUs);
  std::int64_t windowUs_;
  std::deque<Sample> samples_;
  std::uint64_t recv_ = 0, lost_ = 0;
  std::uint64_t totalReceived_ = 0, totalLost_ = 0;
};

// Median / p95 of latency samples (microseconds) in the trailing window. Median of an even count
// is the mean of the two middle values; p95 is nearest-rank (ceil(0.95 n)-th smallest).
class LatencyWindow {
 public:
  explicit LatencyWindow(std::int64_t windowUs = 5'000'000) : windowUs_(windowUs) {}
  void add(std::int64_t nowUs, double latencyUs);
  double medianUs(std::int64_t nowUs);  // 0 when empty
  double p95Us(std::int64_t nowUs);     // 0 when empty
  std::size_t count(std::int64_t nowUs);

 private:
  struct Sample { std::int64_t t; double v; };
  void prune(std::int64_t nowUs);
  std::vector<double> sorted() const;
  std::int64_t windowUs_;
  std::deque<Sample> samples_;
};

}  // namespace ed::stats
