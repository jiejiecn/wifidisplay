// SPDX-License-Identifier: GPL-3.0-only
#include "tray_menu.h"

namespace ed::host {

std::vector<ed::ui::MenuItem> hostTrayMenu(const std::vector<OnlineDisplay>& displays, std::function<void()> open,
                                           std::function<void(const std::wstring& id)> connect,
                                           std::function<void()> exit) {
  using ed::ui::MenuItem;
  std::vector<MenuItem> screens;
  for (const OnlineDisplay& d : displays) {
    MenuItem item;
    item.text = d.name;
    switch (d.state) {
      case ScreenState::Disconnected:
        item.onClick = [connect, id = d.id] { connect(id); };
        break;
      case ScreenState::Connected:
        item.text += L"（已连接）";
        item.checked = true;
        break;
      case ScreenState::Connecting:
        item.text += L"（正在连接…）";
        break;
      case ScreenState::Reconnecting:
        item.text += L"（正在重新连接…）";
        break;
    }
    item.enabled = d.state == ScreenState::Disconnected;
    screens.push_back(std::move(item));
  }
  if (screens.empty()) screens.push_back({.text = L"没有在线的显示屏", .enabled = false});

  return {{.text = L"打开主界面", .onClick = std::move(open), .isDefault = true},
          {.separator = true},
          {.text = L"显示屏", .submenu = std::move(screens)},
          {.separator = true},
          {.text = L"退出", .onClick = std::move(exit)}};
}

}  // namespace ed::host
