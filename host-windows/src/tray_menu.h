// SPDX-License-Identifier: GPL-3.0-only
// The menu of the Host's tray icon (docs/02-architecture.md section 3.3).
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "ed/ui/tray_icon.h"
#include "host_view_model.h"

namespace ed::host {

std::vector<ed::ui::MenuItem> hostTrayMenu(const std::vector<OnlineDisplay>& displays, std::function<void()> open,
                                           std::function<void(const std::wstring& id)> connect,
                                           std::function<void()> exit);

}  // namespace ed::host
