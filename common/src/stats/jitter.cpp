// SPDX-License-Identifier: GPL-3.0-only
#include "ed/stats/stats.h"

#include <cmath>

namespace ed::stats {

void JitterEstimator::reset() { *this = JitterEstimator{}; }

void JitterEstimator::update(std::uint32_t sendTimestampUs, std::int64_t arrivalUs) {
  if (has_) {
    const std::int64_t sendDelta = static_cast<std::int32_t>(sendTimestampUs - prevSend_);
    const std::int64_t d = (arrivalUs - prevArrival_) - sendDelta;
    jitter_ += (std::fabs(static_cast<double>(d)) - jitter_) / 16.0;
  }
  has_ = true;
  prevSend_ = sendTimestampUs;
  prevArrival_ = arrivalUs;
  ++samples_;
}

}  // namespace ed::stats
