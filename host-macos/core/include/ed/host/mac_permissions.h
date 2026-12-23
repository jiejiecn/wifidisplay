// SPDX-License-Identifier: GPL-3.0-only
// What macOS lets the Host do (docs/02-architecture.md section 3.4).
#pragma once

namespace ed::host {

// "Screen Recording" in System Settings; does not ask.
bool screenCaptureAllowed();
// Shows the system's prompt (once per process); a granted permission may need a restart of the program.
void requestScreenCapture();
// The private CoreGraphics classes of the virtual screens exist on this system.
bool virtualDisplaysSupported();

}  // namespace ed::host
