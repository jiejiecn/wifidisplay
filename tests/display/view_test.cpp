// SPDX-License-Identifier: GPL-3.0-only
// The display's main view and 设置 dialog. Windows are not shown (one test shows its own off screen); nothing touches disk
// or the registry.
#include <gtest/gtest.h>

#include <windows.h>

#include <cmath>
#include <string>
#include <vector>

#include "display_window.h"
#include "live_display_view_model.h"
#include "mock_display_view_model.h"
#include "settings_dialog.h"

namespace ed::display {
namespace {

using namespace ed::ui;

// A second GPU so that 使用显卡 has a choice; 开机自动启动 can be made to fail.
class FakeViewModel : public MockDisplayViewModel {
 public:
  FakeViewModel() : MockDisplayViewModel(true) {}
  std::vector<std::wstring> gpuChoices() const override { return {L"自动选择", L"Test GPU"}; }
  std::wstring autoStartError() const override { return error; }
  void setSettings(const DisplaySettings& s) override {
    DisplaySettings next = s;
    if (failAutoStart && next.autoStart != settings().autoStart) {
      next.autoStart = settings().autoStart;
      error = L"没有改成功";
    }
    MockDisplayViewModel::setSettings(next);
  }
  bool failAutoStart = false;
  std::wstring error;
};

template <class T>
void collect(Widget& w, std::vector<T*>& out) {
  if (!w.visible()) return;
  if (T* t = dynamic_cast<T*>(&w)) out.push_back(t);
  for (const auto& c : w.children()) collect(*c, out);
}
template <class T>
std::vector<T*> all(Widget& w) {
  std::vector<T*> out;
  collect(w, out);
  return out;
}

struct SettingsTest : ::testing::Test {
  SettingsTest() : win(vm) {
    EXPECT_TRUE(win.create(GetModuleHandleW(nullptr)));
    win.setWindowed(true);  // entering the picture must not show the hidden window
    win.openSettings();
  }
  SettingsDialog& dialog() { return *dynamic_cast<SettingsDialog*>(win.topOverlay()); }
  void click(const Rect& r) {
    const float s = win.dpiScale();
    const LPARAM at = MAKELPARAM(static_cast<int>(r.cx() * s), static_cast<int>(r.cy() * s));
    SendMessageW(win.hwnd(), WM_MOUSEMOVE, 0, at);
    SendMessageW(win.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, at);
    SendMessageW(win.hwnd(), WM_LBUTTONUP, 0, at);
  }
  void escape() { SendMessageW(win.hwnd(), WM_KEYDOWN, VK_ESCAPE, 0); }
  // Toggles top to bottom: 全屏 垂直同步 调试信息 自启 自动连接. Dropdowns: 显卡 解码器 设备名称.
  Toggle& toggle(int i) { return *all<Toggle>(dialog())[static_cast<size_t>(i)]; }
  Dropdown& dropdown(int i) { return *all<Dropdown>(dialog())[static_cast<size_t>(i)]; }
  Rect done() { return all<Button>(dialog())[0]->bounds; }
  Rect closeButton() {
    const Rect k = dialog().card().inset(1);
    return {k.right() - 42, k.y + 8, 32, 32};
  }
  // Item `i` of the popup of `d`, which opens below the control or else above it.
  void choose(Dropdown& d, int i) {
    const float h = 32.0f * static_cast<float>(d.items.size()) + 8;
    float y = d.bounds.bottom() + 4;
    if (y + h > win.logicalSize().h - 4) y = d.bounds.y - 4 - h;
    const Widget* below = win.topOverlay();
    click(d.bounds);
    ASSERT_NE(win.topOverlay(), below);  // the popup
    click({d.bounds.right() - 40, y + 4 + 32.0f * static_cast<float>(i), 20, 32});
  }
  // Starts editing the name and types `text`.
  HWND edit(const wchar_t* text) {
    click(dropdown(2).bounds);
    const HWND e = all<TextField>(dialog()).at(0)->nativeHandle();
    SetWindowTextW(e, text);
    return e;
  }
  static bool shown(HWND h) { return IsWindow(h) && (GetWindowLongPtrW(h, GWL_STYLE) & WS_VISIBLE) != 0; }

  FakeViewModel vm;
  DisplayWindow win;
};

TEST_F(SettingsTest, EveryControlWritesTheViewModel) {
  const DisplaySettings before = vm.settings();
  for (int i = 0; i < 5; ++i) click(toggle(i).bounds);
  DisplaySettings s = vm.settings();
  EXPECT_NE(s.fullscreen, before.fullscreen);
  EXPECT_NE(s.vsync, before.vsync);
  EXPECT_NE(s.showDebug, before.showDebug);
  EXPECT_NE(s.autoStart, before.autoStart);
  EXPECT_NE(s.autoConnect, before.autoConnect);
  choose(dropdown(0), 1);
  EXPECT_EQ(vm.settings().gpuIndex, 1);
  const int software = static_cast<int>(dropdown(1).items.size()) - 1;
  choose(dropdown(1), software);
  EXPECT_EQ(vm.settings().decoder, ed::codec::DecoderKind::Software);
  EXPECT_FALSE(dropdown(0).enabled);
  EXPECT_EQ(vm.settings().gpuIndex, 1);  // kept while greyed
  EXPECT_TRUE(win.hasOverlay());
}

TEST_F(SettingsTest, AFailedAutoStartChangeShowsTheErrorAndTheRealValue) {
  vm.failAutoStart = true;
  const bool before = vm.settings().autoStart;
  click(toggle(3).bounds);
  EXPECT_EQ(toggle(3).value, before);
  EXPECT_FALSE(vm.error.empty());
}

TEST_F(SettingsTest, OutsideChangesAreTakenOver) {
  DisplaySettings s = vm.settings();
  s.showDebug = !s.showDebug;
  vm.setSettings(s);
  win.refresh();
  EXPECT_EQ(toggle(2).value, s.showDebug);
}

TEST_F(SettingsTest, ClickingOutsideKeepsItOpen) {
  click({20, 500, 20, 20});
  EXPECT_TRUE(win.hasOverlay());
  click(done());
  EXPECT_FALSE(win.hasOverlay());
  win.openSettings();
  click(closeButton());
  EXPECT_FALSE(win.hasOverlay());
  win.openSettings();
  escape();
  EXPECT_FALSE(win.hasOverlay());
}

TEST_F(SettingsTest, NameIsCommittedByEnterCancelledByEscapeAndNeverEmpty) {
  HWND e = edit(L"  卧室电视  ");
  EXPECT_EQ(SendMessageW(e, EM_GETLIMITTEXT, 0, 0), 24);
  win.refresh();  // the timer: the text being typed stays
  wchar_t typed[64]{};
  GetWindowTextW(e, typed, 64);
  EXPECT_STREQ(typed, L"  卧室电视  ");
  SendMessageW(e, WM_KEYDOWN, VK_RETURN, 0);
  EXPECT_EQ(vm.settings().deviceName, L"卧室电视");
  EXPECT_FALSE(shown(e));

  e = edit(L"不要");
  SendMessageW(e, WM_KEYDOWN, VK_ESCAPE, 0);
  EXPECT_EQ(vm.settings().deviceName, L"卧室电视");
  EXPECT_TRUE(win.hasOverlay());

  e = edit(L"不要");
  escape();  // through the window: ends the edit only
  EXPECT_EQ(vm.settings().deviceName, L"卧室电视");
  EXPECT_TRUE(win.hasOverlay());

  e = edit(L"   ");
  SendMessageW(e, WM_KEYDOWN, VK_RETURN, 0);
  EXPECT_EQ(vm.settings().deviceName, L"卧室电视");
}

TEST_F(SettingsTest, DoneAndCloseCommitTheNameFirst) {
  edit(L"一号");
  click(done());
  EXPECT_EQ(vm.settings().deviceName, L"一号");
  EXPECT_FALSE(win.hasOverlay());
  win.openSettings();
  const HWND e = edit(L"二号");
  click(closeButton());
  EXPECT_EQ(vm.settings().deviceName, L"二号");
  EXPECT_FALSE(shown(e));
}

TEST_F(SettingsTest, ASessionStartClosesEverything) {
  const HWND e = edit(L"三号");
  win.enterRuntime();
  EXPECT_FALSE(win.hasOverlay());
  EXPECT_FALSE(shown(e));
  EXPECT_EQ(vm.settings().deviceName, L"三号");
  win.refresh();
  SendMessageW(win.hwnd(), WM_MOUSEMOVE, 0, 0);  // destroys the closed layer
  EXPECT_FALSE(IsWindow(e));
  win.leaveRuntime();
  win.openSettings();
  choose(dropdown(1), 0);
  EXPECT_TRUE(win.hasOverlay());
}

TEST_F(SettingsTest, DestroyingTheWindowWithAnOpenEditIsSafe) {
  edit(L"四号");
  SendMessageW(win.hwnd(), WM_CLOSE, 0, 0);
  EXPECT_EQ(win.hwnd(), nullptr);
}

// ------------------------------------------------------------------------------ look
TEST_F(SettingsTest, TheWindowHasTheShortCaption) {
  EXPECT_EQ(win.config().caption, L"无线扩展屏");
  EXPECT_EQ(win.config().title, L"无线扩展屏 · 显示端 — " + vm.settings().deviceName);
}

TEST_F(SettingsTest, TheNameEditIsDark) {
  const HWND e = edit(L"名称");
  const HDC dc = GetDC(e);
  const auto brush = reinterpret_cast<HBRUSH>(
      SendMessageW(win.hwnd(), WM_CTLCOLOREDIT, reinterpret_cast<WPARAM>(dc), reinterpret_cast<LPARAM>(e)));
  LOGBRUSH log{};
  ASSERT_NE(GetObjectW(brush, sizeof log, &log), 0);
  EXPECT_EQ(log.lbColor, RGB(0x1d, 0x28, 0x3b));
  EXPECT_EQ(GetBkColor(dc), RGB(0x1d, 0x28, 0x3b));
  EXPECT_EQ(GetTextColor(dc), RGB(0xf5, 0xf9, 0xff));
  ReleaseDC(e, dc);
}

// The EDIT really paints on the dark fill, not only the brush the window hands out.
TEST_F(SettingsTest, TheNameEditPaintsDark) {
  // An EDIT paints nothing while its window is hidden: shown far off screen, not activated, no task bar button.
  SetWindowLongPtrW(win.hwnd(), GWL_EXSTYLE, WS_EX_TOOLWINDOW);
  SetWindowPos(win.hwnd(), nullptr, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
  ShowWindow(win.hwnd(), SW_SHOWNOACTIVATE);
  const HWND e = edit(L"名");
  RECT rc{};
  GetClientRect(e, &rc);
  const HDC screen = GetDC(nullptr);
  const HDC memory = CreateCompatibleDC(screen);
  BITMAPINFO info{};  // 32 bit whatever the desktop's colour depth is
  info.bmiHeader = {sizeof info.bmiHeader, rc.right, -rc.bottom, 1, 32, BI_RGB};
  void* bits = nullptr;
  const HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  ASSERT_NE(bitmap, nullptr);
  const HGDIOBJ previous = SelectObject(memory, bitmap);
  FillRect(memory, &rc, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
  SendMessageW(e, WM_PRINT, reinterpret_cast<WPARAM>(memory), PRF_CLIENT | PRF_ERASEBKGND);
  // Beside the text, which starts at the left.
  EXPECT_EQ(GetPixel(memory, rc.right - 3, rc.bottom - 3), RGB(0x1d, 0x28, 0x3b));
  EXPECT_EQ(GetPixel(memory, rc.right / 2, rc.bottom / 2), RGB(0x1d, 0x28, 0x3b));
  SelectObject(memory, previous);
  DeleteObject(bitmap);
  DeleteDC(memory);
  ReleaseDC(nullptr, screen);
}

// ------------------------------------------------------------------------------ layout
bool inside(const Rect& a, const Rect& outer) {
  return a.x >= outer.x - 0.5f && a.y >= outer.y - 0.5f && a.right() <= outer.right() + 0.5f &&
         a.bottom() <= outer.bottom() + 0.5f;
}
bool overlap(const Rect& a, const Rect& b) {
  return a.x < b.right() - 0.5f && b.x < a.right() - 0.5f && a.y < b.bottom() - 0.5f && b.y < a.bottom() - 0.5f;
}

// Visible widgets stay within their parents, siblings do not overlap, texts fit their boxes.
void checkLayout(Widget& w) {
  std::vector<Widget*> shown;
  for (const auto& c : w.children())
    if (c->visible()) shown.push_back(c.get());
  for (size_t i = 0; i < shown.size(); ++i) {
    const Rect& r = shown[i]->bounds;
    EXPECT_TRUE(inside(r, w.bounds)) << "outside: " << r.x << "," << r.y << " " << r.w << "x" << r.h;
    EXPECT_GT(r.w, 0.0f);
    for (size_t j = i + 1; j < shown.size(); ++j)
      EXPECT_FALSE(overlap(r, shown[j]->bounds)) << "overlap at " << r.x << "," << r.y;
    if (const auto* label = dynamic_cast<Label*>(shown[i])) {
      const Size size = measureText(label->text, label->style, label->style.wrap ? r.w : 1.0e6f);
      EXPECT_LE(size.h, r.h + 1);
      if (!label->style.ellipsis) EXPECT_LE(size.w, r.w + 1);
    }
    if (const auto* runs = dynamic_cast<RunsLabel*>(shown[i])) EXPECT_LE(runsWidth(runs->runs), r.w + 1);
    checkLayout(*shown[i]);
  }
}

// 896x560 at a fractional scale, rounded to whole pixels: still the layout of the full window.
TEST(MainView, AFractionShortOfTheFullSizeKeepsTheNormalLayout) {
  MockDisplayViewModel vm(true);
  DisplayWindow win(vm);
  win.relayout();
  Widget& view = *win.root().children()[0];
  const auto parts = [&view] {
    std::vector<Rect> out;
    for (const auto& c : view.children())
      if (c->visible()) out.push_back(c->bounds);
    return out;
  };
  const auto full = parts();
  view.bounds = {view.bounds.x, view.bounds.y, 895.6f - 2, 559.7f - view.bounds.y - 1};
  view.layoutAll();
  const auto rounded = parts();
  ASSERT_EQ(rounded.size(), full.size());
  for (std::size_t i = 0; i < full.size(); ++i) {
    EXPECT_FLOAT_EQ(rounded[i].x, full[i].x);
    EXPECT_NEAR(rounded[i].y, full[i].y, 0.5f);  // the bottom part follows the bottom edge
    EXPECT_FLOAT_EQ(rounded[i].w, full[i].w);
  }
}

TEST(MainView, LongNamesSeveralAddressesAndANoticeStayInside) {
  const std::wstring longName(24, L'W'), wideName(24, L'屏');
  const std::wstring longHost(80, L'电');
  const std::wstring notice = L"上一次连接中断了：网络不稳定，长时间没有收到电脑发来的画面，请检查两台设备的网络后再试一次";
  using State = LiveInfo::State;
  for (const std::wstring& device : {longName, wideName})
    for (const State state : {State::Waiting, State::Preparing, State::Connected, State::NoNetwork, State::NotListening})
      for (const bool paired : {false, true})
        for (const int lock : {0, 47}) {
          SCOPED_TRACE(testing::Message() << static_cast<int>(state) << " paired " << paired << " lock " << lock);
          LiveDisplayViewModel vm{std::filesystem::path{}};
          DisplaySettings s = vm.settings();
          s.deviceName = device;
          vm.setSettings(s);
          LiveInfo info;
          info.state = state;
          info.addresses = {L"192.168.100.123:47800", L"172.16.200.201:47800", L"10.100.100.100:47800"};
          info.hostName = longHost;
          info.hostAddress = L"192.168.100.200";
          info.notice = notice;
          vm.setLive(info);
          PairingInfo pairing;
          pairing.lockSeconds = lock;
          vm.setPairing(paired, {paired ? longHost : L"", L"23 小时 59 分前"}, pairing);
          DisplayWindow win(vm);
          win.relayout();
          Widget& view = *win.root().children()[0];
          checkLayout(view);
          // A work area smaller than the window (1366x768 at 175 %, 4K at 500 %).
          const Rect full = view.bounds;
          for (const Size size : {Size{780, 416}, Size{768, 408}}) {
            SCOPED_TRACE(testing::Message() << size.w << "x" << size.h);
            view.bounds = {full.x, full.y, size.w - 2, size.h - full.y - 1};
            view.layoutAll();
            checkLayout(view);
          }
          view.bounds = full;
          view.layoutAll();
          win.openSettings();
          checkLayout(*win.topOverlay());
        }
}

}  // namespace
}  // namespace ed::display
