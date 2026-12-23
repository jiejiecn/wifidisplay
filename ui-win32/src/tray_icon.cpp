// SPDX-License-Identifier: GPL-3.0-only
#include "ed/ui/tray_icon.h"

#include <shellapi.h>
#include <windowsx.h>

#include "ed/ui/app_icon.h"
#include "ed/ui/window.h"

namespace ed::ui {
namespace {

constexpr const wchar_t* kClassName = L"EdUiTrayWindow";
constexpr UINT kCallback = WM_APP + 1;
constexpr UINT kIconId = 1;
constexpr UINT_PTR kRetryTimer = 1;
constexpr UINT kRetryMs = 2000;

NOTIFYICONDATAW iconData(HWND hwnd) {
  NOTIFYICONDATAW data{};
  data.cbSize = sizeof data;
  data.hWnd = hwnd;
  data.uID = kIconId;
  return data;
}

template <size_t N>
void copy(wchar_t (&to)[N], const std::wstring& from) {
  lstrcpynW(to, from.c_str(), static_cast<int>(N));
}

}  // namespace

HMENU buildMenu(const std::vector<MenuItem>& items, std::vector<std::function<void()>>& actions) {
  HMENU menu = CreatePopupMenu();
  if (!menu) return nullptr;
  UINT position = 0;
  for (const MenuItem& item : items) {
    MENUITEMINFOW info{};
    info.cbSize = sizeof info;
    std::wstring text;
    if (item.separator) {
      info.fMask = MIIM_FTYPE;
      info.fType = MFT_SEPARATOR;
    } else {
      for (const wchar_t c : item.text) {
        text.push_back(c);
        if (c == L'&') text.push_back(c);  // not a mnemonic
      }
      info.fMask = MIIM_STRING | MIIM_STATE | MIIM_ID;
      info.dwTypeData = text.data();
      info.fState = (item.enabled ? MFS_ENABLED : MFS_DISABLED) | (item.checked ? MFS_CHECKED : MFS_UNCHECKED) |
                    (item.isDefault ? MFS_DEFAULT : 0u);
      if (!item.submenu.empty()) {
        info.fMask |= MIIM_SUBMENU;
        info.hSubMenu = buildMenu(item.submenu, actions);
      } else if (item.enabled && item.onClick) {
        actions.push_back(item.onClick);
        info.wID = static_cast<UINT>(actions.size());
      }
    }
    InsertMenuItemW(menu, position++, TRUE, &info);
  }
  return menu;
}

TrayIcon::TrayIcon(HINSTANCE instance, std::wstring tooltip) : instance_(instance), tooltip_(std::move(tooltip)) {
  WNDCLASSW wc{};
  wc.lpfnWndProc = &TrayIcon::proc;
  wc.hInstance = instance_;
  wc.lpszClassName = kClassName;
  RegisterClassW(&wc);  // fails harmlessly when registered already
  hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, kClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance_,
                          nullptr);
  if (!hwnd_) return;
  SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
  taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
  // An elevated program would not get the broadcast otherwise.
  ChangeWindowMessageFilterEx(hwnd_, taskbarCreated_, MSGFLT_ALLOW, nullptr);
  loadIcon();
  add();
}

TrayIcon::~TrayIcon() {
  if (hwnd_) {
    if (added_) {
      NOTIFYICONDATAW data = iconData(hwnd_);
      Shell_NotifyIconW(NIM_DELETE, &data);
    }
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
    DestroyWindow(hwnd_);
  }
  if (icon_ && ownsIcon_) DestroyIcon(icon_);
}

void TrayIcon::loadIcon() {
  const HICON old = ownsIcon_ ? icon_ : nullptr;
  icon_ = loadAppIcon(instance_, dpi::systemMetric(SM_CXSMICON, dpi::forWindow(hwnd_)));
  ownsIcon_ = icon_ != nullptr;
  if (!icon_) icon_ = LoadIconW(nullptr, IDI_APPLICATION);
  if (old) DestroyIcon(old);
}

bool TrayIcon::add() {
  if (!hwnd_) return false;
  NOTIFYICONDATAW data = iconData(hwnd_);
  data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
  data.uCallbackMessage = kCallback;
  data.hIcon = icon_;
  copy(data.szTip, tooltip_);
  if (added_ && Shell_NotifyIconW(NIM_MODIFY, &data)) return true;
  // NIM_ADD can report a time-out although the icon arrived.
  added_ = Shell_NotifyIconW(NIM_ADD, &data) || Shell_NotifyIconW(NIM_MODIFY, &data);
  if (added_) {
    data.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &data);
    KillTimer(hwnd_, kRetryTimer);
  } else {
    SetTimer(hwnd_, kRetryTimer, kRetryMs, nullptr);
  }
  return added_;
}

bool TrayIcon::hideWindow(HWND window) {
  if (!add()) {
    ShowWindow(window, SW_MINIMIZE);
    return false;
  }
  ShowWindow(window, SW_HIDE);
  if (!told_) {
    told_ = true;
    balloon(L"无线扩展屏还在运行", L"已隐藏到系统栏，双击图标可以重新打开；要退出请右键点图标", [this] {
      if (onOpen) onOpen();
    });
  }
  return true;
}

void TrayIcon::showWindow(HWND window) {
  if (!window) return;
  ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
  SetForegroundWindow(window);
}

void TrayIcon::balloon(const std::wstring& title, const std::wstring& text, std::function<void()> onClick) {
  if (!add()) return;
  balloonClick_ = std::move(onClick);
  NOTIFYICONDATAW data = iconData(hwnd_);
  data.uFlags = NIF_INFO | NIF_TIP | NIF_SHOWTIP;
  copy(data.szTip, tooltip_);
  copy(data.szInfoTitle, title);
  copy(data.szInfo, text);
  data.dwInfoFlags = NIIF_INFO | NIIF_RESPECT_QUIET_TIME;
  Shell_NotifyIconW(NIM_MODIFY, &data);
}

// Only locals are touched after the menu closed: its modal loop may have destroyed this object.
void TrayIcon::showMenu(POINT at) {
  if (menuOpen_ || !onMenu) return;
  std::vector<std::function<void()>> actions;
  HMENU menu = buildMenu(onMenu(), actions);
  if (!menu) return;
  menuOpen_ = true;
  const std::weak_ptr<int> alive = alive_;
  const HWND owner = hwnd_;
  SetForegroundWindow(owner);  // else the menu stays when the user clicks elsewhere
  const UINT id = static_cast<UINT>(
      TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, owner, nullptr));
  DestroyMenu(menu);
  if (alive.expired()) return;
  menuOpen_ = false;
  PostMessageW(owner, WM_NULL, 0, 0);
  if (id > 0 && id <= actions.size()) actions[id - 1]();
}

void TrayIcon::message(UINT m, WPARAM w, LPARAM l) {
  if (m == kCallback) {
    switch (LOWORD(l)) {
      case NIN_SELECT:
      case NIN_KEYSELECT: {
        // A double click selects twice, and so does the Enter key.
        const ULONGLONG now = GetTickCount64();
        if (openedAt_ && now - openedAt_ <= GetDoubleClickTime()) break;
        openedAt_ = now;
        if (const auto fn = onOpen) fn();  // a copy: it may destroy this object
        break;
      }
      case WM_CONTEXTMENU:
        showMenu({GET_X_LPARAM(w), GET_Y_LPARAM(w)});
        break;
      case NIN_BALLOONUSERCLICK:
        if (const auto fn = std::exchange(balloonClick_, {})) fn();
        break;
      default:
        break;
    }
  } else if (m == taskbarCreated_ && taskbarCreated_) {
    added_ = false;
    add();
  } else if (m == WM_TIMER && w == kRetryTimer) {
    add();
  } else if (m == WM_DPICHANGED || m == WM_DISPLAYCHANGE) {
    loadIcon();
    if (added_) add();
  }
}

LRESULT CALLBACK TrayIcon::proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_CLOSE) return 0;  // only its owner destroys it (taskkill closes every top level window)
  if (auto* self = reinterpret_cast<TrayIcon*>(GetWindowLongPtrW(h, GWLP_USERDATA))) self->message(m, w, l);
  return DefWindowProcW(h, m, w, l);
}

}  // namespace ed::ui
