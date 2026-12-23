// SPDX-License-Identifier: GPL-3.0-only
// The native popup menu built from MenuItem, without showing it.
#include <gtest/gtest.h>

#include <string>

#include "ed/ui/tray_icon.h"

namespace ed::ui {
namespace {

struct Read {
  std::wstring text;
  UINT type = 0, state = 0, id = 0;
  HMENU submenu = nullptr;
};

Read read(HMENU menu, UINT position) {
  wchar_t text[128]{};
  MENUITEMINFOW info{};
  info.cbSize = sizeof info;
  info.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_STRING;
  info.dwTypeData = text;
  info.cch = 128;
  EXPECT_TRUE(GetMenuItemInfoW(menu, position, TRUE, &info));
  return {text, info.fType, info.fState, info.wID, info.hSubMenu};
}

TEST(TrayMenu, TextsStatesSubmenusAndClicks) {
  int clicked = 0;
  const std::vector<MenuItem> items{
      {.text = L"open", .onClick = [&clicked] { clicked = 1; }, .isDefault = true},
      {.separator = true},
      {.text = L"screens",
       .submenu = {{.text = L"R&D && co", .onClick = [&clicked] { clicked = 2; }},
                   {.text = L"busy", .onClick = [&clicked] { clicked = 3; }, .enabled = false, .checked = true}}},
      {.text = L"exit", .onClick = [&clicked] { clicked = 4; }}};
  std::vector<std::function<void()>> actions;
  const HMENU menu = buildMenu(items, actions);
  ASSERT_NE(menu, nullptr);
  ASSERT_EQ(GetMenuItemCount(menu), 4);
  EXPECT_EQ(read(menu, 0).text, L"open");
  EXPECT_TRUE(read(menu, 0).state & MFS_DEFAULT);
  EXPECT_TRUE(read(menu, 1).type & MFT_SEPARATOR);
  const HMENU sub = read(menu, 2).submenu;
  ASSERT_NE(sub, nullptr);
  ASSERT_EQ(GetMenuItemCount(sub), 2);
  EXPECT_EQ(read(sub, 0).text, L"R&&D &&&& co");
  EXPECT_FALSE(read(sub, 0).state & MFS_DISABLED);
  EXPECT_TRUE(read(sub, 1).state & MFS_DISABLED);
  EXPECT_TRUE(read(sub, 1).state & MFS_CHECKED);
  EXPECT_EQ(read(sub, 1).id, 0u);  // cannot be picked

  ASSERT_EQ(actions.size(), 3u);
  const auto run = [&actions](UINT id) { actions.at(id - 1)(); };
  run(read(menu, 0).id);
  EXPECT_EQ(clicked, 1);
  run(read(sub, 0).id);
  EXPECT_EQ(clicked, 2);
  run(read(menu, 3).id);
  EXPECT_EQ(clicked, 4);
  DestroyMenu(menu);
}

TEST(TrayMenu, EmptyList) {
  std::vector<std::function<void()>> actions;
  const HMENU menu = buildMenu({}, actions);
  ASSERT_NE(menu, nullptr);
  EXPECT_EQ(GetMenuItemCount(menu), 0);
  EXPECT_TRUE(actions.empty());
  DestroyMenu(menu);
}

}  // namespace
}  // namespace ed::ui
