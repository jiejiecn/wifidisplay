// SPDX-License-Identifier: GPL-3.0-only
// The user's close and a plain WM_CLOSE take different ways. The window is created but never shown.
#include <gtest/gtest.h>

#include "ed/ui/theme.h"
#include "ed/ui/window.h"

namespace ed::ui {
namespace {

struct Counting : Window {
  explicit Counting(bool hides) : Window(Config{}), hides(hides) {}
  void onCloseRequested() override { ++closes; }
  void onUserClose() override {
    ++userCloses;
    if (!hides) Window::onUserClose();
  }
  bool hides;
  int closes = 0, userCloses = 0;
};

void clickCloseButton(const Counting& w) {
  RECT rc;
  GetClientRect(w.hwnd(), &rc);
  const int in = static_cast<int>(15 * w.dpiScale());
  const LPARAM at = MAKELPARAM(rc.right - in, in);
  SendMessageW(w.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, at);
  SendMessageW(w.hwnd(), WM_LBUTTONUP, 0, at);
}

TEST(WindowClose, TheUsersCloseIsNotWmClose) {
  Counting w(true);
  ASSERT_TRUE(w.create(GetModuleHandleW(nullptr)));
  SendMessageW(w.hwnd(), WM_SYSCOMMAND, SC_CLOSE, 0);
  SendMessageW(w.hwnd(), WM_SYSCOMMAND, SC_CLOSE | 2, 0);  // the low bits are Windows' own
  clickCloseButton(w);
  EXPECT_EQ(w.userCloses, 3);
  EXPECT_EQ(w.closes, 0);
  SendMessageW(w.hwnd(), WM_CLOSE, 0, 0);
  EXPECT_EQ(w.userCloses, 3);
  EXPECT_EQ(w.closes, 1);
}

TEST(WindowClose, WithoutATrayBothClose) {
  Counting w(false);
  ASSERT_TRUE(w.create(GetModuleHandleW(nullptr)));
  SendMessageW(w.hwnd(), WM_SYSCOMMAND, SC_CLOSE, 0);
  clickCloseButton(w);
  SendMessageW(w.hwnd(), WM_CLOSE, 0, 0);
  EXPECT_EQ(w.closes, 3);
}

// HTCLIENT on a title button, HTCAPTION on the bare title bar; `fromRight` in button widths.
LRESULT hitTitle(const Window& w, float fromRight) {
  RECT rc;
  GetWindowRect(w.hwnd(), &rc);
  const float s = w.dpiScale();
  const int x = rc.right - static_cast<int>((1 + theme::titleButtonWidth * fromRight) * s);
  return SendMessageW(w.hwnd(), WM_NCHITTEST, 0, MAKELPARAM(x, rc.top + static_cast<int>(20 * s)));
}

TEST(FixedSizeWindow, CannotBeResizedOrMaximized) {
  Window::Config config;
  config.resizable = false;
  Window w(config);
  ASSERT_TRUE(w.create(GetModuleHandleW(nullptr)));
  const LONG_PTR style = GetWindowLongPtrW(w.hwnd(), GWL_STYLE);
  EXPECT_EQ(style & (WS_THICKFRAME | WS_MAXIMIZEBOX), 0);
  EXPECT_NE(style & WS_MINIMIZEBOX, 0);
  RECT before, after;
  GetWindowRect(w.hwnd(), &before);
  SendMessageW(w.hwnd(), WM_SYSCOMMAND, SC_MAXIMIZE, 0);
  SendMessageW(w.hwnd(), WM_SYSCOMMAND, SC_MAXIMIZE | 2, 0);  // a double click on the title bar
  SendMessageW(w.hwnd(), WM_SYSCOMMAND, SC_SIZE, 0);
  SetWindowPos(w.hwnd(), nullptr, 0, 0, 300, 200, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  GetWindowRect(w.hwnd(), &after);
  EXPECT_FALSE(IsZoomed(w.hwnd()));
  EXPECT_FALSE(IsWindowVisible(w.hwnd()));
  EXPECT_EQ(after.right - after.left, before.right - before.left);
  EXPECT_EQ(after.bottom - after.top, before.bottom - before.top);
}

TEST(FixedSizeWindow, MinimizeSitsNextToClose) {
  Window::Config config;
  config.resizable = false;
  Window w(config);
  ASSERT_TRUE(w.create(GetModuleHandleW(nullptr)));
  EXPECT_EQ(hitTitle(w, 0.5f), HTCLIENT);   // close
  EXPECT_EQ(hitTitle(w, 1.5f), HTCLIENT);   // minimize
  EXPECT_EQ(hitTitle(w, 2.5f), HTCAPTION);  // no third button
}

}  // namespace
}  // namespace ed::ui
