// SPDX-License-Identifier: GPL-3.0-only
// Switches for the tests and wifidisplay-host-probe.
#pragma once

#include "ed/host/encoder.h"

namespace ed::host::testing {

// The next encode() of a VideoToolbox encoder fails on its current backend.
void failNextEncode(IEncoder& encoder);
// Low-latency rate control for hardware sessions opened from now on (default: see the encoder).
void setLowLatency(IEncoder& encoder, bool on);
// Waits with VTCompressionSessionCompleteFrames instead of only for the output callback.
void setCompleteFrames(IEncoder& encoder, bool on);

}  // namespace ed::host::testing
