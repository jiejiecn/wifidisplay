// SPDX-License-Identifier: GPL-3.0-only
// Fault injection for the self-test of ed-host-probe: recovery paths that cannot be provoked from outside
// without disturbing the desktop.
#pragma once

#include "ed/host/encoder.h"
#include "ed/host/frame_source.h"

namespace ed::host::testing {

// Acts as if AcquireNextFrame had reported DXGI_ERROR_ACCESS_LOST.
void loseDuplication(IFrameSource& source);
// Makes the open encoder fail on the next encode().
void failNextEncode(IEncoder& encoder);

}  // namespace ed::host::testing
