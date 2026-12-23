// SPDX-License-Identifier: GPL-3.0-only
// The Host's tray menu: what the 显示屏 submenu says and what can be clicked.
#include <gtest/gtest.h>

#include "tray_menu.h"

namespace ed::host {
namespace {

TEST(HostTrayMenu, NoDisplayOnline) {
  const auto menu = hostTrayMenu({}, [] {}, [](const std::wstring&) {}, [] {});
  ASSERT_EQ(menu.size(), 5u);
  EXPECT_EQ(menu[0].text, L"打开主界面");
  EXPECT_TRUE(menu[0].isDefault);
  EXPECT_TRUE(menu[1].separator);
  EXPECT_EQ(menu[2].text, L"显示屏");
  ASSERT_EQ(menu[2].submenu.size(), 1u);
  EXPECT_EQ(menu[2].submenu[0].text, L"没有在线的显示屏");
  EXPECT_FALSE(menu[2].submenu[0].enabled);
  EXPECT_TRUE(menu[3].separator);
  EXPECT_EQ(menu[4].text, L"退出");
}

TEST(HostTrayMenu, OnlyAnUnconnectedDisplayCanBeClicked) {
  std::wstring picked;
  const auto menu = hostTrayMenu({{L"a", L"客厅电视", ScreenState::Disconnected},
                                  {L"b", L"书房平板", ScreenState::Connected},
                                  {L"c", L"投影", ScreenState::Connecting},
                                  {L"d", L"看板", ScreenState::Reconnecting}},
                                 [] {}, [&picked](const std::wstring& id) { picked = id; }, [] {});
  const auto& screens = menu[2].submenu;
  ASSERT_EQ(screens.size(), 4u);
  EXPECT_EQ(screens[0].text, L"客厅电视");
  EXPECT_TRUE(screens[0].enabled);
  EXPECT_EQ(screens[1].text, L"书房平板（已连接）");
  EXPECT_TRUE(screens[1].checked);
  EXPECT_EQ(screens[2].text, L"投影（正在连接…）");
  EXPECT_EQ(screens[3].text, L"看板（正在重新连接…）");
  for (size_t i = 1; i < screens.size(); ++i) EXPECT_FALSE(screens[i].enabled);
  screens[0].onClick();
  EXPECT_EQ(picked, L"a");
}

}  // namespace
}  // namespace ed::host
