// SPDX-License-Identifier: GPL-3.0-only
#include <algorithm>
#include <cmath>

#include "ed/stats/stats.h"

namespace ed::stats {

void BitrateMeter::prune(std::int64_t nowUs) {
  while (!samples_.empty() && samples_.front().t <= nowUs - windowUs_) {
    sum_ -= samples_.front().bytes;
    samples_.pop_front();
  }
}
void BitrateMeter::addBytes(std::int64_t nowUs, std::uint64_t bytes) {
  prune(nowUs);
  samples_.push_back({nowUs, bytes});
  sum_ += bytes;
}
double BitrateMeter::bitsPerSecond(std::int64_t nowUs) {
  prune(nowUs);
  return static_cast<double>(sum_) * 8.0 * 1e6 / static_cast<double>(windowUs_);
}

void FpsMeter::prune(std::int64_t nowUs) {
  while (!ticks_.empty() && ticks_.front() <= nowUs - windowUs_) ticks_.pop_front();
}
void FpsMeter::tick(std::int64_t nowUs) {
  prune(nowUs);
  ticks_.push_back(nowUs);
}
double FpsMeter::fps(std::int64_t nowUs) {
  prune(nowUs);
  return static_cast<double>(ticks_.size()) * 1e6 / static_cast<double>(windowUs_);
}

void LossTracker::prune(std::int64_t nowUs) {
  while (!samples_.empty() && samples_.front().t <= nowUs - windowUs_) {
    recv_ -= samples_.front().received;
    lost_ -= samples_.front().lost;
    samples_.pop_front();
  }
}
void LossTracker::add(std::int64_t nowUs, std::uint64_t received, std::uint64_t lost) {
  prune(nowUs);
  samples_.push_back({nowUs, received, lost});
  recv_ += received;
  lost_ += lost;
  totalReceived_ += received;
  totalLost_ += lost;
}
double LossTracker::lossRate(std::int64_t nowUs) {
  prune(nowUs);
  const std::uint64_t total = recv_ + lost_;
  return total == 0 ? 0.0 : static_cast<double>(lost_) / static_cast<double>(total);
}

void LatencyWindow::prune(std::int64_t nowUs) {
  while (!samples_.empty() && samples_.front().t <= nowUs - windowUs_) samples_.pop_front();
}
void LatencyWindow::add(std::int64_t nowUs, double latencyUs) {
  prune(nowUs);
  samples_.push_back({nowUs, latencyUs});
}
std::vector<double> LatencyWindow::sorted() const {
  std::vector<double> v;
  v.reserve(samples_.size());
  for (const auto& s : samples_) v.push_back(s.v);
  std::sort(v.begin(), v.end());
  return v;
}
std::size_t LatencyWindow::count(std::int64_t nowUs) {
  prune(nowUs);
  return samples_.size();
}
double LatencyWindow::medianUs(std::int64_t nowUs) {
  prune(nowUs);
  if (samples_.empty()) return 0.0;
  const auto v = sorted();
  const std::size_t n = v.size();
  return n % 2 == 1 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0;
}
double LatencyWindow::p95Us(std::int64_t nowUs) {
  prune(nowUs);
  if (samples_.empty()) return 0.0;
  const auto v = sorted();
  const auto rank = static_cast<std::size_t>(std::ceil(0.95 * static_cast<double>(v.size())));
  return v[std::max<std::size_t>(rank, 1) - 1];
}

}  // namespace ed::stats
