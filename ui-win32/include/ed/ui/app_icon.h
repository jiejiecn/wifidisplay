// SPDX-License-Identifier: GPL-3.0-only
// The program's own icon: icon resource 1 of the running exe.
#pragma once
#include <windows.h>

namespace ed::ui {

// Icon resource 1 of `module` at size x size physical pixels; a missing frame is scaled down from the next larger one.
// nullptr when the module has no such resource. The caller destroys the icon (DestroyIcon).
HICON loadAppIcon(HINSTANCE module, int size);

}  // namespace ed::ui
