// SPDX-License-Identifier: GPL-3.0-only
#pragma once

namespace ed::probe {

// Checks pointer compositing, rotation, colour conversion, Annex-B handling and the recovery paths on this
// machine. Returns the number of failures.
int runSelfTest();

}  // namespace ed::probe
