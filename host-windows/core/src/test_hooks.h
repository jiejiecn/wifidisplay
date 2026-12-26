// SPDX-License-Identifier: GPL-3.0-only
// Fault injection for the self-test of wifidisplay-host-probe: recovery paths that cannot be provoked from outside
// without disturbing the desktop.
#pragma once

#include "ed/host/encoder.h"
#include "ed/host/frame_source.h"

namespace ed::host::testing {

// Acts as if AcquireNextFrame had reported DXGI_ERROR_ACCESS_LOST.
void loseDuplication(IFrameSource& source);
// Makes the open encoder fail on the next encode().
void failNextEncode(IEncoder& encoder);
// Makes the next creation of the low latency task fail.
void failNextAssist(IEncoder& encoder);
// Makes the next submission of the low latency task report a lost device.
void failNextAssistSubmit(IEncoder& encoder);

}  // namespace ed::host::testing
