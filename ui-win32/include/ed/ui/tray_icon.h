// SPDX-License-Identifier: GPL-3.0-only
// The program's icon in the notification area (系统栏) and its native popup menu (docs/02-architecture.md 3.3).
// UI thread only. Windows 7 SP1 compatible.
#pragma once
#include <windows.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ed::ui {

struct MenuItem {
  std::wstring text;              // plain text: & is shown as it is
  std::function<void()> onClick;  // empty: nothing happens
  bool enabled = true;
  bool checked = false;
  bool isDefault = false;  // bold
  bool separator = false;  // everything else is ignored
  std::vector<MenuItem> submenu;
};

// A popup menu of `items`. A command id n means actions[n - 1]; items that cannot be clicked have id 0.
// The caller destroys the menu (DestroyMenu), which takes the submenus with it.
HMENU buildMenu(const std::vector<MenuItem>& items, std::vector<std::function<void()>>& actions);

class TrayIcon {
 public:
  // Adds the icon (icon resource 1 of `instance`); while that fails it is tried again every 2 s, and again
  // whenever the task bar is created anew.
  TrayIcon(HINSTANCE instance, std::wstring tooltip);
  ~TrayIcon();
  TrayIcon(const TrayIcon&) = delete;
  TrayIcon& operator=(const TrayIcon&) = delete;

  // True when the icon is there, adding it first if it is not.
  bool add();
  bool added() const { return added_; }

  // What the user's close does: hides the window and says so once per run. Without an icon the window is only
  // minimized, so that it can never get lost. True when hidden.
  bool hideWindow(HWND window);
  // Shows a hidden or minimized window and brings it to the front.
  static void showWindow(HWND window);

  void balloon(const std::wstring& title, const std::wstring& text, std::function<void()> onClick = {});

  std::function<void()> onOpen;                   // left click, double click, Enter
  std::function<std::vector<MenuItem>()> onMenu;  // asked anew at every right click

 private:
  static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
  void message(UINT message, WPARAM w, LPARAM l);
  void loadIcon();
  void showMenu(POINT at);

  HINSTANCE instance_;
  std::wstring tooltip_;
  HWND hwnd_ = nullptr;  // hidden, top level: a message-only window would miss TaskbarCreated
  HICON icon_ = nullptr;
  bool ownsIcon_ = false;
  UINT taskbarCreated_ = 0;
  bool added_ = false, menuOpen_ = false, told_ = false;
  ULONGLONG openedAt_ = 0;
  std::function<void()> balloonClick_;
  std::shared_ptr<int> alive_ = std::make_shared<int>(0);  // expires with the object
};

}  // namespace ed::ui
