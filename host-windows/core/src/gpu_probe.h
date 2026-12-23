// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <string>
#include <vector>

#include "ed/host/gpu.h"

namespace ed::host {

struct ProbedGpu {
    GpuInfo info;
    UINT vendorId = 0;
    std::string reason;  // why info.h264Encoder is false
};

std::vector<ProbedGpu> probeGpus();

}  // namespace ed::host
