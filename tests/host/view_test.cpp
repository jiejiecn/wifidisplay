// SPDX-License-Identifier: GPL-3.0-only
// The Host's main view, 添加屏幕 and dialogs. Windows are not shown; the view model is a fake.
#include <gtest/gtest.h>

#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "../ui/uia_client.h"
#include "host_window.h"
#include "mock_host_view_model.h"
#include "radar.h"

namespace ed::host {
namespace {

using namespace ed::ui;

class FakeViewModel : public MockHostViewModel {
 public:
  explicit FakeViewModel(const MockOptions& options = {}) : MockHostViewModel(options) {
    list = MockHostViewModel::screens();
    driver = MockHostViewModel::driverCard();
  }
  std::vector<ScreenInfo> screens() const override { return list; }
  void updateScreen(const ScreenInfo& s) override {
    for (auto& e : list)
      if (e.id == s.id) e = s;
    ++updates;
  }
  void connect(int id) override { calls.push_back(L"connect " + std::to_wstring(id)); }
  void disconnect(int id) override { calls.push_back(L"disconnect " + std::to_wstring(id)); }
  void remove(int id) override {
    std::erase_if(list, [id](const ScreenInfo& s) { return s.id == id; });
    if (onChanged) onChanged();
  }
  PairDialogState pairDialog() const override { return pair; }
  void closePairDialog() override {
    pair.open = false;
    if (onChanged) onChanged();
  }
  bool live() const override { return isLive; }
  ConnectStatus connectStatus() const override { return status; }
  void cancelConnect() override { calls.push_back(L"cancel"); }
  bool autostart() const override { return autostartOn; }
  void setAutostart(bool on) override {
    if (!refuseAutostart) autostartOn = on;
  }
  DriverCardState driverCard() const override { return driver; }
  bool lowLatencyAvailable() const override { return lowOffered; }
  bool lowLatency() const override { return lowOn; }
  void setLowLatency(bool on) override {
    if (!refuseLow) lowOn = on;
    calls.push_back(on ? L"low on" : L"low off");
  }
  void installDriver() override { calls.push_back(L"install"); }

  std::vector<ScreenInfo> list;
  std::vector<std::wstring> calls;
  PairDialogState pair;
  ConnectStatus status;
  DriverCardState driver;
  bool isLive = false, autostartOn = false, refuseAutostart = false;
  int updates = 0;
  bool lowOffered = true, lowOn = false, refuseLow = false;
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
std::vector<Button*> buttons(Widget& w, const std::wstring& text) {
  std::vector<Button*> out;
  for (Button* b : all<Button>(w))
    if (b->text == text) out.push_back(b);
  return out;
}
std::vector<std::wstring> statuses(Widget& w) {
  std::vector<std::wstring> out;
  for (auto* s : all<cosmos::StatusLine>(w)) out.push_back(s->text);
  return out;
}

struct HostViewTest : ::testing::Test {
  HostViewTest() : win(vm) {
    EXPECT_TRUE(win.create(GetModuleHandleW(nullptr)));
    vm.onChanged = [this] { win.onModelChanged(); };
  }
  void click(const Widget& w) {
    const float s = win.dpiScale();
    const LPARAM at = MAKELPARAM(static_cast<int>(w.bounds.cx() * s), static_cast<int>(w.bounds.cy() * s));
    SendMessageW(win.hwnd(), WM_MOUSEMOVE, 0, at);
    SendMessageW(win.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, at);
    SendMessageW(win.hwnd(), WM_LBUTTONUP, 0, at);
  }
  void escape() { SendMessageW(win.hwnd(), WM_KEYDOWN, VK_ESCAPE, 0); }
  Button& button(const std::wstring& text) {
    Widget& layer = win.hasOverlay() ? *win.topOverlay() : win.root();
    const auto found = buttons(layer, text);
    EXPECT_FALSE(found.empty());
    return *found.at(0);
  }
  bool has(const std::wstring& text) {
    return !buttons(win.hasOverlay() ? *win.topOverlay() : win.root(), text).empty();
  }
  // Dropdowns of the screen dialog: 分辨率 流畅度 使用显卡 编码器.
  Dropdown& dropdown(int i) { return *all<Dropdown>(*win.topOverlay()).at(static_cast<std::size_t>(i)); }

  FakeViewModel vm;
  HostWindow win;
};

TEST_F(HostViewTest, RowsSayWhatTheScreenIsDoing) {
  EXPECT_EQ(statuses(win.root()), (std::vector<std::wstring>{L"1 台屏幕已连接", L"已连接", L"未连接 · 上次连接 昨天 22:14"}));
  click(button(L"断开连接"));
  click(button(L"连接"));
  EXPECT_EQ(vm.calls, (std::vector<std::wstring>{L"disconnect 1", L"connect 2"}));

  vm.list[0].state = ScreenState::Connecting;
  vm.list[1].subtitle = L"192.168.1.30";
  vm.list[1].needsPairing = true;
  win.onModelChanged();
  EXPECT_EQ(statuses(win.root()),
            (std::vector<std::wstring>{L"没有连接屏幕", L"正在连接…", L"未连接 · 192.168.1.30"}));
  EXPECT_TRUE(has(L"取消"));
  EXPECT_TRUE(has(L"配对"));
  vm.list[0].state = ScreenState::Reconnecting;
  vm.list[1].subtitle = L"已配对";
  win.onModelChanged();
  EXPECT_EQ(statuses(win.root()), (std::vector<std::wstring>{L"没有连接屏幕", L"正在重新连接", L"未连接"}));
  EXPECT_TRUE(has(L"断开连接"));
}

TEST_F(HostViewTest, TheDialogKeepsChangesOnlyWithApply) {
  win.openScreen(1);
  EXPECT_TRUE(has(L"完成"));
  EXPECT_FALSE(has(L"应用更改"));
  EXPECT_FALSE(has(L"删除这台屏幕"));
  win.setPendingMbps(14);
  EXPECT_FALSE(has(L"完成"));
  EXPECT_TRUE(has(L"取消"));

  click(*all<cosmos::CloseButton>(*win.topOverlay()).at(0));
  EXPECT_FALSE(win.hasOverlay());
  EXPECT_EQ(vm.updates, 0);

  win.openScreen(1);
  win.setPendingMbps(14);
  dropdown(1).setSelected(0, true);
  click(button(L"应用更改"));
  EXPECT_FALSE(win.hasOverlay());
  EXPECT_EQ(vm.list[0].mbps, 14.0f);
  EXPECT_EQ(vm.list[0].fps, ed::codec::kFrameRates[0]);

  // Back to the stored value: nothing to apply.
  win.openScreen(1);
  win.setPendingMbps(12);
  win.setPendingMbps(14);
  EXPECT_TRUE(has(L"完成"));
  escape();
  EXPECT_FALSE(win.hasOverlay());
  EXPECT_EQ(vm.updates, 1);
}

TEST_F(HostViewTest, AStatusUpdateKeepsTheChoiceNotYetApplied) {
  win.openScreen(1);
  dropdown(0).setSelected(3, true);
  vm.list[0].state = ScreenState::Reconnecting;
  vm.list[0].subtitle = L"已配对 · 上次连接 刚刚";
  vm.list[0].removable = true;
  win.onModelChanged();
  EXPECT_EQ(dropdown(0).selected, 3);
  EXPECT_TRUE(has(L"应用更改"));
  EXPECT_TRUE(has(L"删除这台屏幕"));
}

TEST_F(HostViewTest, SoftwareEncodingGreysTheGpu) {
  win.openScreen(1);
  EXPECT_TRUE(dropdown(2).enabled);
  dropdown(3).setSelected(static_cast<int>(dropdown(3).items.size()) - 1, true);
  EXPECT_FALSE(dropdown(2).enabled);
  dropdown(3).setSelected(0, true);
  EXPECT_TRUE(dropdown(2).enabled);
}

TEST_F(HostViewTest, ARemovedScreenTakesItsDialogAlong) {
  win.openScreen(1);
  click(dropdown(0));  // its popup is on top
  vm.remove(1);
  EXPECT_FALSE(win.hasOverlay());
  SendMessageW(win.hwnd(), WM_MOUSEMOVE, 0, 0);  // destroys the closed layers
  win.onModelChanged();

  vm.list[0].removable = true;
  win.onModelChanged();
  win.openScreen(2);
  click(button(L"删除这台屏幕"));
  EXPECT_FALSE(win.hasOverlay());
  EXPECT_TRUE(vm.list.empty());
  EXPECT_TRUE(has(L"添加屏幕"));
  win.openScreen(2);  // gone: nothing opens
  EXPECT_FALSE(win.hasOverlay());
}

TEST_F(HostViewTest, TheCodeDialogReplacesTheSettingsDialogs) {
  for (const bool screen : {true, false}) {
    if (screen)
      win.openScreen(1);
    else
      win.openSettings();
    vm.pair = {true, L"客厅电视"};
    win.onModelChanged();
    ASSERT_NE(dynamic_cast<PairDialog*>(win.topOverlay()), nullptr);
    SendMessageW(win.hwnd(), WM_MOUSEMOVE, 0, 0);
    win.onModelChanged();
    win.closeDialogs();  // the tray's jump leaves the code dialog
    win.showPage(PageId::Connect);
    EXPECT_NE(dynamic_cast<PairDialog*>(win.topOverlay()), nullptr);
    click(button(L"取消"));
    EXPECT_FALSE(vm.pair.open);
    EXPECT_FALSE(win.hasOverlay());
    win.showPage(PageId::Screens);
  }
}

TEST_F(HostViewTest, BackAndEscapeReturnToTheMainView) {
  click(button(L"添加屏幕"));
  EXPECT_EQ(win.currentPage(), PageId::Connect);
  click(button(L"返回"));
  EXPECT_EQ(win.currentPage(), PageId::Screens);
  click(button(L"调整屏幕位置"));
  EXPECT_EQ(win.currentPage(), PageId::Arrange);
  escape();
  EXPECT_EQ(win.currentPage(), PageId::Screens);

  win.showPage(PageId::Connect);
  const HWND edit = all<TextField>(win.root()).at(0)->nativeHandle();
  ASSERT_NE(edit, nullptr);
  SendMessageW(edit, WM_KEYDOWN, VK_ESCAPE, 0);
  EXPECT_EQ(win.currentPage(), PageId::Screens);

  click(button(L"设置"));
  EXPECT_TRUE(win.hasOverlay());
  click(button(L"完成"));
  EXPECT_FALSE(win.hasOverlay());
}

Label* label(Widget& w, const std::wstring& text) {
  for (Label* l : all<Label>(w))
    if (l->text == text) return l;
  return nullptr;
}

TEST_F(HostViewTest, AddScreenAlwaysSaysItIsSearching) {
  win.showPage(PageId::Connect);
  EXPECT_NE(label(win.root(), L"正在查找附近的屏幕…"), nullptr);
}

TEST_F(HostViewTest, WhileConnectingTheButtonCancels) {
  win.showPage(PageId::Connect);
  vm.status = {true, false, L"正在连接…"};
  win.onModelChanged();
  click(button(L"取消"));
  EXPECT_EQ(vm.calls, std::vector<std::wstring>{L"cancel"});
}

TEST_F(HostViewTest, ARefusedAutostartShowsTheRealState) {
  vm.refuseAutostart = true;
  win.openSettings();
  Toggle& toggle = *all<Toggle>(*win.topOverlay()).at(0);
  click(toggle);
  EXPECT_FALSE(toggle.value);
  vm.refuseAutostart = false;
  click(toggle);
  EXPECT_TRUE(toggle.value);
}

TEST_F(HostViewTest, TheDriverCardButton) {
  vm.driver = {true, L"标题", L"正文", L"安装"};
  win.onModelChanged();
  click(button(L"安装"));
  EXPECT_EQ(vm.calls, std::vector<std::wstring>{L"install"});

  vm.driver.button = L"正在安装…";
  vm.driver.busy = true;
  win.onModelChanged();
  EXPECT_FALSE(button(L"正在安装…").enabled);
  click(button(L"正在安装…"));
  EXPECT_EQ(vm.calls.size(), 1u);

  vm.driver.button.clear();  // restart needed
  win.onModelChanged();
  EXPECT_NE(label(win.root(), L"正文"), nullptr);
  EXPECT_FALSE(has(L"安装"));
  EXPECT_FALSE(has(L"正在安装…"));
}

TEST_F(HostViewTest, AnErrorIsRedAndANoteIsNot) {
  vm.list[0].note = L"说明";
  vm.list[1].error = L"错误";
  win.onModelChanged();
  const auto same = [](Color a, Color b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; };
  ASSERT_NE(label(win.root(), L"说明"), nullptr);
  ASSERT_NE(label(win.root(), L"错误"), nullptr);
  EXPECT_TRUE(same(label(win.root(), L"说明")->style.color, theme::muted));
  EXPECT_TRUE(same(label(win.root(), L"错误")->style.color, theme::danger));
}

// Under a dialog the native EDIT is hidden; the field then paints what was typed.
TEST_F(HostViewTest, AHiddenEditLeavesItsTextVisible) {
  win.showPage(PageId::Connect);
  TextField& field = *all<TextField>(win.root()).at(0);
  const std::filesystem::path png = std::filesystem::temp_directory_path() / L"ed_host_field_test.png";
  const auto rendered = [&](const wchar_t* text) {
    field.setText(text);
    EXPECT_TRUE(win.renderToPng(png.wstring()));
    std::ifstream file(png, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), {});
  };
  EXPECT_TRUE(rendered(L"10.0.0.1") == rendered(L"192.168.100.200"));  // the EDIT is on top
  win.setOverlay(std::make_unique<Widget>());  // a layer that paints nothing over it
  EXPECT_TRUE(rendered(L"10.0.0.1") != rendered(L"192.168.100.200"));
  // Cut off at the edge of the field: what would be beyond it makes no difference.
  const std::wstring tooLong(60, L'8');
  EXPECT_TRUE(rendered((tooLong + L"1").c_str()) == rendered((tooLong + L"2222").c_str()));
  std::error_code ignored;
  std::filesystem::remove(png, ignored);
}

// ------------------------------------------------------------------------------ 设置
struct SettingsDialogTest : HostViewTest {
  SettingsDialog& open() {
    win.openSettings();
    return dialog();
  }
  SettingsDialog& dialog() { return dynamic_cast<SettingsDialog&>(*win.topOverlay()); }
  LPARAM at(Point p) const {
    const float s = win.dpiScale();
    return MAKELPARAM(static_cast<int>(p.x * s), static_cast<int>(p.y * s));
  }
  void move(Point p) { SendMessageW(win.hwnd(), WM_MOUSEMOVE, 0, at(p)); }
  void move(const Widget& w) { move({w.bounds.cx(), w.bounds.cy()}); }
  void tab(bool back = false) {
    BYTE keys[256]{};
    if (back) keys[VK_SHIFT] = 0x80;
    SetKeyboardState(keys);
    SendMessageW(win.hwnd(), WM_KEYDOWN, VK_TAB, 0);
    BYTE none[256]{};
    SetKeyboardState(none);
  }
  void key(UINT vk, LPARAM lp = 0) { SendMessageW(win.hwnd(), WM_KEYDOWN, vk, lp); }
  std::vector<Toggle*> switches() { return all<Toggle>(*win.topOverlay()); }
  Toggle& lowSwitch() { return *switches().at(1); }
  // The controls by name, in Tab order.
  std::vector<std::wstring> stops() {
    std::vector<std::wstring> out;
    for (const Widget* w : win.tabStops()) out.push_back(w->name());
    return out;
  }
  Widget& icon() { return *win.tabStops().at(1); }
  // The bubble is what the dialog paints last.
  Widget& bubble() { return *dialog().children().back(); }
  std::wstring focusName() const { return win.keyFocus() ? win.keyFocus()->name() : L""; }

  const std::wstring kBubble = L"专门针对 Intel 显卡。使用 Intel 显卡编码时，画面延迟更低。用其他显卡或软件编码时不起作用。";
};

TEST_F(SettingsDialogTest, TwoHeightsAndTheWholeGroupGoes) {
  EXPECT_EQ(open().card().h, 424.0f);
  auto rows = all<cosmos::SettingsRow>(dialog());
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[1]->title, L"低延迟模式");
  EXPECT_EQ(rows[1]->sub, L"画面延迟更低，可能更耗电");
  EXPECT_EQ(stops(), (std::vector<std::wstring>{L"开机自动启动", kBubble, L"低延迟模式", L"关闭", L"完成"}));
  escape();

  vm.lowOffered = false;
  EXPECT_EQ(open().card().h, 344.0f);
  EXPECT_EQ(all<cosmos::SettingsRow>(dialog()).size(), 1u);
  EXPECT_EQ(switches().size(), 1u);
  EXPECT_EQ(stops(), (std::vector<std::wstring>{L"开机自动启动", L"关闭", L"完成"}));
}

TEST_F(SettingsDialogTest, TheGroupDoesNotComeOrGoWhileOpen) {
  vm.lowOffered = false;
  open();
  vm.lowOffered = true;  // the detection finished
  win.onModelChanged();
  EXPECT_EQ(dialog().card().h, 344.0f);
  EXPECT_EQ(switches().size(), 1u);
  escape();
  EXPECT_EQ(open().card().h, 424.0f);
  vm.lowOffered = false;
  win.onModelChanged();
  EXPECT_EQ(dialog().card().h, 424.0f);
  EXPECT_EQ(switches().size(), 2u);
}

TEST_F(SettingsDialogTest, TheSwitchIsWrittenAndReadBack) {
  vm.lowOn = true;
  open();
  EXPECT_TRUE(lowSwitch().value);
  click(lowSwitch());
  EXPECT_FALSE(vm.lowOn);
  EXPECT_FALSE(lowSwitch().value);
  click(lowSwitch());
  EXPECT_TRUE(vm.lowOn);
  EXPECT_EQ(vm.calls, (std::vector<std::wstring>{L"low off", L"low on"}));
  vm.refuseLow = true;
  click(lowSwitch());
  EXPECT_TRUE(lowSwitch().value);
}

TEST_F(SettingsDialogTest, TheBubbleWaitsForTheRestingPointerAndGoesWithIt) {
  open();
  EXPECT_FALSE(bubble().visible());
  EXPECT_EQ(icon().bounds.w, 22.0f);
  EXPECT_EQ(icon().bounds.h, 22.0f);
  move(icon());
  EXPECT_EQ(SettingsDialog::kTipDelayMs, 300u);
  EXPECT_TRUE(dialog().tipPending());
  EXPECT_FALSE(bubble().visible());
  move(Point{300, 300});  // left before the wait is over
  EXPECT_FALSE(dialog().tipPending());
  dialog().elapseTipDelay();
  EXPECT_FALSE(bubble().visible());

  move(icon());
  dialog().elapseTipDelay();
  EXPECT_TRUE(bubble().visible());
  EXPECT_EQ(bubble().bounds.w, 250.0f);
  // Through it: the pointer meets what is underneath.
  EXPECT_NE(dialog().hitTest({bubble().bounds.cx(), bubble().bounds.cy()}, false), &bubble());
  move(Point{300, 300});
  EXPECT_FALSE(bubble().visible());
  EXPECT_EQ(win.keyFocus(), nullptr);

  click(icon());  // a click shows it at once and gives no focus
  EXPECT_TRUE(bubble().visible());
  EXPECT_EQ(win.keyFocus(), nullptr);
  SendMessageW(win.hwnd(), WM_MOUSELEAVE, 0, 0);
  EXPECT_FALSE(bubble().visible());
}

TEST_F(SettingsDialogTest, TheFirstEscapeClosesTheBubbleOnly) {
  open();
  move(icon());
  dialog().elapseTipDelay();
  escape();
  ASSERT_TRUE(win.hasOverlay());
  EXPECT_FALSE(bubble().visible());
  move({icon().bounds.cx() + 1, icon().bounds.cy()});  // still on it: not a new visit
  EXPECT_FALSE(dialog().tipPending());
  escape();
  EXPECT_FALSE(win.hasOverlay());
}

TEST_F(SettingsDialogTest, TheKeyboardShowsTheBubbleAtOnce) {
  open();
  EXPECT_EQ(win.keyFocus(), nullptr);
  tab();
  tab();
  EXPECT_EQ(focusName(), kBubble);
  EXPECT_TRUE(bubble().visible());
  EXPECT_FALSE(dialog().tipPending());
  // The pointer passing over changes nothing.
  move(icon());
  move(Point{300, 300});
  EXPECT_TRUE(bubble().visible());
  tab();
  EXPECT_EQ(focusName(), L"低延迟模式");
  EXPECT_FALSE(bubble().visible());
  tab(true);
  EXPECT_TRUE(bubble().visible());
  escape();
  EXPECT_FALSE(bubble().visible());
  EXPECT_EQ(focusName(), kBubble);
  key(VK_RETURN);  // pressed again
  EXPECT_TRUE(bubble().visible());
  escape();
  escape();
  EXPECT_FALSE(win.hasOverlay());
}

TEST_F(SettingsDialogTest, LosingTheActiveWindowClosesTheBubbleForGood) {
  open();
  tab();
  tab();
  SendMessageW(win.hwnd(), WM_NCACTIVATE, FALSE, 0);
  EXPECT_FALSE(bubble().visible());
  SendMessageW(win.hwnd(), WM_NCACTIVATE, TRUE, 0);
  EXPECT_FALSE(bubble().visible());
  move(icon());
  SendMessageW(win.hwnd(), WM_NCACTIVATE, FALSE, 0);
  EXPECT_FALSE(dialog().tipPending());
}

TEST_F(SettingsDialogTest, TabGoesRoundAndSpaceAndEnterPress) {
  open();
  const std::vector<std::wstring> order = stops();
  for (int i = 0; i < 6; ++i) {
    tab();
    EXPECT_EQ(focusName(), order[static_cast<std::size_t>(i) % 5]) << i;
  }
  tab(true);
  EXPECT_EQ(focusName(), L"完成");
  click(*switches().at(0));  // the pointer takes the focus away
  EXPECT_EQ(win.keyFocus(), nullptr);
  EXPECT_TRUE(vm.autostartOn);
  tab();
  key(VK_SPACE);
  EXPECT_FALSE(vm.autostartOn);
  key(VK_RETURN, 1L << 30);  // held down: not again
  EXPECT_FALSE(vm.autostartOn);
  tab();
  tab();
  key(VK_RETURN);
  EXPECT_TRUE(vm.lowOn);
  tab();
  tab();
  key(VK_SPACE);
  EXPECT_FALSE(win.hasOverlay());
  EXPECT_EQ(win.keyFocus(), nullptr);
}

TEST_F(SettingsDialogTest, OtherDialogsTakeNoKeyboardFocus) {
  win.openScreen(1);
  EXPECT_TRUE(win.tabStops().empty());
  tab();
  EXPECT_EQ(win.keyFocus(), nullptr);
}

TEST_F(SettingsDialogTest, InAnyWindowTheBubbleStaysInsideAndOffItsSwitch) {
  const std::filesystem::path png = std::filesystem::temp_directory_path() / L"ed_host_bubble_test.png";
  for (const Size size : {Size{896, 560}, Size{853, 453}, Size{768, 408}, Size{768, 260}, Size{640, 200}}) {
    SCOPED_TRACE(testing::Message() << size.w << "x" << size.h);
    FakeViewModel fake;
    HostWindow other(fake);
    other.setRenderSize(size.w, size.h);
    other.openSettings();
    auto& d = dynamic_cast<SettingsDialog&>(*other.topOverlay());
    d.showTip();
    ASSERT_TRUE(other.renderToPng(png.wstring()));
    const Widget& tip = *d.children().back();
    ASSERT_TRUE(tip.visible());
    EXPECT_GE(tip.bounds.x, 0.0f);
    EXPECT_GE(tip.bounds.y, 0.0f);
    EXPECT_LE(tip.bounds.right(), size.w);
    EXPECT_LE(tip.bounds.bottom(), size.h);
    const Rect off = all<Toggle>(d).at(1)->bounds;
    EXPECT_TRUE(tip.bounds.right() <= off.x || tip.bounds.x >= off.right());
  }
  std::error_code ignored;
  std::filesystem::remove(png, ignored);
}

TEST_F(SettingsDialogTest, InALowWindowTheFocusIsScrolledToAndScrollingClosesTheBubble) {
  const std::filesystem::path png = std::filesystem::temp_directory_path() / L"ed_host_scroll_test.png";
  win.setRenderSize(768, 260);
  open();
  ASSERT_TRUE(win.renderToPng(png.wstring()));
  auto* page = all<Page>(dialog()).at(0);
  const auto inView = [&](const Widget& w) {
    return w.bounds.y >= page->bounds.y && w.bounds.bottom() <= page->bounds.bottom();
  };
  ASSERT_GT(page->contentHeight(), page->bounds.h);
  EXPECT_FALSE(inView(lowSwitch()));
  tab();
  tab();
  EXPECT_TRUE(inView(icon()));
  EXPECT_TRUE(bubble().visible());  // scrolled first, then shown
  page->scrollTo(0);
  EXPECT_FALSE(bubble().visible());
  tab();
  EXPECT_TRUE(inView(lowSwitch()));
  std::error_code ignored;
  std::filesystem::remove(png, ignored);
}

TEST_F(SettingsDialogTest, TheBubbleComesAfterARealWait) {
  open();
  move(icon());
  const ULONGLONG from = GetTickCount64();
  while (!bubble().visible() && GetTickCount64() - from < 5000) {
    MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
      // The window is not under the real pointer, so Windows reports it gone at once.
      if (msg.message != WM_MOUSELEAVE) DispatchMessageW(&msg);
  }
  EXPECT_TRUE(bubble().visible());
  EXPECT_GE(GetTickCount64() - from, 250u);  // 0.3 s, less the granularity of the clock
  EXPECT_FALSE(dialog().tipPending());
}

// Counts the changes of state a client hears of, by the name of the control.
class Toggles : public IUIAutomationPropertyChangedEventHandler {
 public:
  std::atomic<int> low{0}, start{0};
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
    if (iid != __uuidof(IUnknown) && iid != __uuidof(IUIAutomationPropertyChangedEventHandler))
      return *out = nullptr, E_NOINTERFACE;
    *out = this;
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
  ULONG STDMETHODCALLTYPE Release() override { return 1; }
  HRESULT STDMETHODCALLTYPE HandlePropertyChangedEvent(IUIAutomationElement* from, PROPERTYID, VARIANT) override {
    const std::wstring name = ed::ui::uitest::UiaClient::name(from);
    if (name == L"低延迟模式") ++low;
    if (name == L"开机自动启动") ++start;
    return S_OK;
  }
};

TEST_F(SettingsDialogTest, AClientFromBeforeTheDialogFindsItsControls) {
  using ed::ui::uitest::UiaClient;
  const HWND hwnd = win.hwnd();
  Toggles toggles;
  std::vector<std::wstring> before, during, after;
  int refused = -1;
  UiaClient::run([&](UiaClient& client) {
    IUIAutomation* automation = client.automation.Get();
    Microsoft::WRL::ComPtr<IUIAutomationElement> top;
    ASSERT_EQ(automation->ElementFromHandle(hwnd, &top), S_OK);
    const auto names = [&] {
      std::vector<std::wstring> out;
      for (const auto& e : client.children(top.Get())) out.push_back(client.name(e.Get()));
      return out;
    };
    before = names();
    client.onUi([&] { win.openSettings(); });
    during = names();

    PROPERTYID property = UIA_ToggleToggleStatePropertyId;
    ASSERT_EQ(automation->AddPropertyChangedEventHandlerNativeArray(top.Get(), TreeScope_Subtree, nullptr, &toggles,
                                                                    &property, 1),
              S_OK);
    const auto press = [&](int which) {
      client.onUi([&] { click(*switches().at(static_cast<std::size_t>(which))); });
    };
    // Refused: the switch is back where it was, which is no change. The other one, after it, is one.
    client.onUi([&] { vm.refuseLow = true; });
    press(1);
    press(0);
    client.waitFor([&] { return toggles.start >= 1; });
    Sleep(200);
    refused = toggles.low;
    client.onUi([&] { vm.refuseLow = false; });
    press(1);
    client.waitFor([&] { return toggles.low >= 1; });
    Sleep(200);  // anything sent twice has arrived by now
    automation->RemoveAllEventHandlers();
    client.onUi([&] { escape(); });
    after = names();
  });
  EXPECT_EQ(std::count(before.begin(), before.end(), L"低延迟模式"), 0);
  EXPECT_EQ(std::count(during.begin(), during.end(), L"低延迟模式"), 1);
  EXPECT_EQ(std::count(during.begin(), during.end(), L"开机自动启动"), 1);
  EXPECT_EQ(std::count(after.begin(), after.end(), L"低延迟模式"), 0);
  EXPECT_EQ(std::count(after.begin(), after.end(), L"完成"), 0);
  EXPECT_EQ(refused, 0);
  // A client in the provider's own process is told of one change twice (one outside it, once): what counts is
  // that the refused press added nothing.
  EXPECT_GE(toggles.start, 1);
  EXPECT_EQ(toggles.low, toggles.start);
}

// The native EDIT of 添加屏幕 stays what it is to a client, inside the window that now answers itself.
TEST_F(HostViewTest, AClientCanStillTypeIntoTheAddressField) {
  using ed::ui::uitest::UiaClient;
  SetWindowPos(win.hwnd(), nullptr, -20000, -20000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
  ShowWindow(win.hwnd(), SW_SHOWNOACTIVATE);
  win.showPage(PageId::Connect);
  auto* field = all<TextField>(win.root()).at(0);
  ASSERT_NE(field->nativeHandle(), nullptr);
  const HWND hwnd = win.hwnd();
  UiaClient::run([&](UiaClient& client) {
    IUIAutomation* automation = client.automation.Get();
    Microsoft::WRL::ComPtr<IUIAutomationElement> top, edit;
    ASSERT_EQ(automation->ElementFromHandle(hwnd, &top), S_OK);
    VARIANT type;
    VariantInit(&type);
    type.vt = VT_I4;
    type.lVal = UIA_EditControlTypeId;
    Microsoft::WRL::ComPtr<IUIAutomationCondition> isEdit;
    ASSERT_EQ(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, type, &isEdit), S_OK);
    ASSERT_EQ(top->FindFirst(TreeScope_Descendants, isEdit.Get(), &edit), S_OK);
    ASSERT_TRUE(edit);
    Microsoft::WRL::ComPtr<IUIAutomationValuePattern> value;
    ASSERT_EQ(edit->GetCurrentPatternAs(UIA_ValuePatternId, IID_PPV_ARGS(&value)), S_OK);
    ASSERT_TRUE(value);
    BSTR text = SysAllocString(L"192.168.1.7");
    EXPECT_EQ(value->SetValue(text), S_OK);
    SysFreeString(text);
  });
  EXPECT_EQ(field->text(), L"192.168.1.7");
}

// ------------------------------------------------------------------------------ radar
TEST(Radar, ASpeckGlowsAfterTheEdgePassesAndFades) {
  const Point right{316, 216};  // at 3 o'clock: the edge, at 46 degrees in the still picture, is there after 44
  for (const Point speck : kRadarSpecks) EXPECT_EQ(speckGlow(0, speck), 0.0f);
  EXPECT_EQ(speckGlow(43.9, right), 0.0f);
  EXPECT_NEAR(speckGlow(44.001, right), 1.0f, 0.001f);
  EXPECT_GT(speckGlow(60, right), speckGlow(80, right));
  EXPECT_GT(speckGlow(80, right), 0.0f);
  EXPECT_EQ(speckGlow(105, right), 0.0f);
  EXPECT_NEAR(speckGlow(360 * 3 + 44.001, right), 1.0f, 0.001f);
  // Just before 12 o'clock the edge of the still picture has passed it, but not in this run.
  const Point passed{191, 67};
  EXPECT_EQ(speckGlow(1, passed), 0.0f);
  EXPECT_GT(speckGlow(320, passed), 0.0f);
}

TEST(Radar, TheGlowSitsOnItsSpeckInAnyWindow) {
  // Of the speck at (367, 282) of the picture, 151 right of and 66 below its centre.
  const struct {
    Size window;
    Point at;
  } cases[] = {{{896, 560}, {392.0f, 374.0f}}, {{896, 485}, {371.8f, 323.9f}},
               {{853, 453}, {342.2f, 302.5f}}, {{780, 416}, {296.7f, 277.8f}}};
  for (const auto& c : cases) {
    const Point at = speckPlace(c.window, kRadarSpecks[1]);
    EXPECT_NEAR(at.x, c.at.x, 0.1f) << c.window.w << "x" << c.window.h;
    EXPECT_NEAR(at.y, c.at.y, 0.1f) << c.window.w << "x" << c.window.h;
  }
}

// The test's window is never shown: what the sweep asks about it is set here.
class RadarWindow : public HostWindow {
 public:
  using HostWindow::HostWindow;
  bool shown = true, animations = true;
  void paint() { SendMessageW(hwnd(), WM_PAINT, 0, 0); }
  // Runs the message loop (the sweep's timer) for that long.
  void run(DWORD ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    while (GetTickCount64() < end) {
      MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
  }

 protected:
  bool onScreen() const override { return shown; }
  bool animationsOn() const override { return animations; }
};

struct RadarTest : ::testing::Test {
  RadarTest() : win(vm) {
    EXPECT_TRUE(win.create(GetModuleHandleW(nullptr)));
    vm.onChanged = [this] { win.onModelChanged(); };
    win.showPage(PageId::Connect);
    win.paint();
  }
  FakeViewModel vm;
  RadarWindow win;
};

TEST_F(RadarTest, TurnsOnlyOnAddScreen) {
  EXPECT_TRUE(win.radarRunning());
  win.run(150);
  win.paint();
  EXPECT_GT(win.radarSwept(), 5.0);
  win.showPage(PageId::Screens);
  win.paint();
  EXPECT_FALSE(win.radarRunning());
  win.showPage(PageId::Connect);
  win.paint();
  EXPECT_TRUE(win.radarRunning());
}

TEST_F(RadarTest, AStallDoesNotMakeItJump) {
  const double before = win.radarSwept();
  Sleep(500);  // no messages, as with a busy UI thread
  win.paint();
  EXPECT_LE(win.radarSwept() - before, 0.1 * kRadarDegreesPerSecond + 0.001);
}

TEST_F(RadarTest, StopsUnderADialog) {
  vm.pair = {true, L"客厅电视"};
  win.onModelChanged();
  win.paint();
  EXPECT_FALSE(win.radarRunning());
  vm.closePairDialog();
  win.paint();
  EXPECT_TRUE(win.radarRunning());
  win.openSettings();
  win.paint();
  EXPECT_FALSE(win.radarRunning());
  SendMessageW(win.hwnd(), WM_KEYDOWN, VK_ESCAPE, 0);
  win.paint();
  EXPECT_TRUE(win.radarRunning());
}

TEST_F(RadarTest, AHiddenWindowStopsItAndItResumesWhereItWas) {
  win.run(100);
  win.shown = false;
  win.run(100);  // no paint: the timer notices
  EXPECT_FALSE(win.radarRunning());
  const double held = win.radarSwept();
  win.run(300);
  win.shown = true;
  win.paint();
  EXPECT_TRUE(win.radarRunning());
  EXPECT_EQ(win.radarSwept(), held);
}

TEST_F(RadarTest, StandsStillWithoutAnimations) {
  win.run(100);
  win.animations = false;
  win.paint();
  EXPECT_FALSE(win.radarRunning());
  EXPECT_EQ(win.radarSwept(), 0.0);
  win.animations = true;
  SendMessageW(win.hwnd(), WM_SETTINGCHANGE, SPI_SETCLIENTAREAANIMATION, 0);
  win.paint();
  EXPECT_TRUE(win.radarRunning());
}

// ------------------------------------------------------------------------------ layout
bool overlap(const Rect& a, const Rect& b) {
  return a.x < b.right() - 0.5f && b.x < a.right() - 0.5f && a.y < b.bottom() - 0.5f && b.y < a.bottom() - 0.5f;
}

// Visible widgets stay within their parents (up and down except in a list that really scrolls), siblings do not
// overlap, texts fit their boxes.
void checkLayout(Widget& w) {
  std::vector<Widget*> shown;
  for (const auto& c : w.children())
    if (c->visible()) shown.push_back(c.get());
  const auto* page = dynamic_cast<Page*>(&w);
  const bool scrolls = page && page->contentHeight() > page->bounds.h + 0.5f;
  for (std::size_t i = 0; i < shown.size(); ++i) {
    const Rect& r = shown[i]->bounds;
    EXPECT_GT(r.w, 0.0f);
    EXPECT_GE(r.h, 0.0f);
    EXPECT_GE(r.x, w.bounds.x - 0.5f) << r.x << "," << r.y;
    EXPECT_LE(r.right(), w.bounds.right() + 0.5f) << r.x << "," << r.y << " " << r.w;
    if (!scrolls) {
      EXPECT_GE(r.y, w.bounds.y - 0.5f) << r.x << "," << r.y;
      EXPECT_LE(r.bottom(), w.bounds.bottom() + 0.5f) << r.x << "," << r.y << " " << r.h;
    }
    for (std::size_t j = i + 1; j < shown.size(); ++j)
      EXPECT_FALSE(overlap(r, shown[j]->bounds)) << "overlap at " << r.x << "," << r.y;
    if (const auto* label = dynamic_cast<Label*>(shown[i])) {
      const Size size = measureText(label->text, label->style, label->style.wrap ? r.w : 1.0e6f);
      EXPECT_LE(size.h, r.h + 1);
      if (!label->style.ellipsis) EXPECT_LE(size.w, r.w + 1);
    }
    checkLayout(*shown[i]);
  }
}

// ------------------------------------------------------------------------------ 在线屏幕提示
// The state line of every row and of the head, top to bottom.
std::vector<cosmos::StatusLine*> linesInView(Widget& w) {
  auto lines = all<cosmos::StatusLine>(w);
  std::sort(lines.begin(), lines.end(), [](const auto* a, const auto* b) { return a->bounds.y < b->bounds.y; });
  return lines;
}
std::vector<std::wstring> textsInView(Widget& w) {
  std::vector<std::wstring> out;
  for (const auto* line : linesInView(w)) out.push_back(line->text);
  return out;
}
std::vector<Button*> buttonsInView(Widget& w, const std::wstring& text) {
  auto found = buttons(w, text);
  std::sort(found.begin(), found.end(), [](const auto* a, const auto* b) { return a->bounds.y < b->bounds.y; });
  return found;
}
// The row of the screen with this name.
Widget* rowOf(Widget& root, const std::wstring& name) {
  Label* l = label(root, name);
  return l ? l->parent() : nullptr;
}

// The window is never shown and the real pointer is not asked: what the rows depend on is set here.
class MotionWindow : public RadarWindow {
 public:
  using RadarWindow::RadarWindow;
  std::optional<Point> at;
  // The pointer goes there, or out of the window.
  void move(std::optional<Point> to) {
    at = to;
    if (to)
      SendMessageW(hwnd(), WM_MOUSEMOVE, 0, 0);  // where pointer() says, not the message
    else
      SendMessageW(hwnd(), WM_MOUSELEAVE, 0, 0);
  }

 protected:
  std::optional<Point> pointer() const override { return at; }
};

struct OnlineTest : ::testing::Test {
  OnlineTest() : vm({.state = L"online"}), win(vm) {
    EXPECT_TRUE(win.create(GetModuleHandleW(nullptr)));
    vm.onChanged = [this] { win.onModelChanged(); };
    // The projector is first as saved; nothing is ready yet.
    for (auto& s : vm.list) s.ready = false;
    win.onModelChanged();
    win.run(300);  // any slide of the setup is over
  }
  void ready(std::size_t index, bool on = true) {
    vm.list[index].ready = on;
    win.onModelChanged();
  }
  float top(const std::wstring& name) { return rowOf(win.root(), name)->bounds.y; }
  Point onRows() {
    const Rect r = rowOf(win.root(), L"客厅投影仪")->bounds;
    return {r.cx(), r.cy()};
  }
  const std::wstring projector = L"客厅投影仪", desktop = L"DESKTOP-T00NS16";
  FakeViewModel vm;
  MotionWindow win;
};

TEST_F(OnlineTest, AReadyScreenSaysSoAndHasTheFilledButton) {
  EXPECT_EQ(textsInView(win.root()).at(0), L"没有连接屏幕");
  for (const Button* b : buttons(win.root(), L"连接")) EXPECT_EQ(b->kind, ButtonKind::Default);
  ready(1);
  win.run(300);
  const auto lines = linesInView(win.root());
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_EQ(lines[0]->text, L"1 台屏幕在线，可以连接");
  EXPECT_TRUE(lines[0]->hollow);
  EXPECT_EQ(lines[1]->text, L"在线，可以直接连接");
  EXPECT_TRUE(lines[1]->hollow);
  EXPECT_FALSE(lines[2]->hollow);
  const auto connect = buttonsInView(win.root(), L"连接");
  ASSERT_EQ(connect.size(), 2u);
  EXPECT_EQ(connect[0]->kind, ButtonKind::Primary);
  EXPECT_EQ(connect[1]->kind, ButtonKind::Default);

  vm.list[1].error = L"错误";
  win.onModelChanged();
  EXPECT_EQ(textsInView(win.root()).at(1), L"在线");

  // Pairing anew stays the filled button, ready or not.
  vm.list[0].needsPairing = true;
  win.onModelChanged();
  EXPECT_EQ(buttons(win.root(), L"配对").at(0)->kind, ButtonKind::Primary);
}

TEST_F(OnlineTest, AConnectedScreenHasTheHeadToItself) {
  vm.list[0].state = ScreenState::Connected;
  ready(1);
  EXPECT_EQ(textsInView(win.root()).at(0), L"1 台屏幕已连接");
  EXPECT_FALSE(linesInView(win.root()).at(0)->hollow);
}

TEST_F(OnlineTest, ReadyRowsGoFirstAndSlideThere) {
  EXPECT_LT(top(projector), top(desktop));
  const float from = top(desktop);
  ready(1);
  EXPECT_TRUE(win.motionRunning());
  EXPECT_NEAR(top(desktop), from, 6.0f);  // still where it was
  win.run(400);
  EXPECT_LT(top(desktop), top(projector));
  EXPECT_TRUE(win.motionRunning());  // the ring spreads on
  const auto line = [this] { return linesInView(win.root()).at(1); };
  EXPECT_GT(line()->ringScale, 1.0f);
  win.run(6000);
  EXPECT_FALSE(win.motionRunning());
  EXPECT_EQ(line()->ringOpacity, 0.0f);
}

TEST_F(OnlineTest, RowsStayWhileThePointerIsOnThem) {
  win.move(onRows());
  ready(1);
  win.run(300);
  EXPECT_LT(top(projector), top(desktop));
  EXPECT_EQ(linesInView(win.root()).at(2)->text, L"在线，可以直接连接");  // restyled where it is

  // A screen that comes follows the others, ready or not.
  ScreenInfo added = vm.list[1];
  added.id = 3;
  added.name = L"新屏幕";
  vm.list.push_back(added);
  win.onModelChanged();
  EXPECT_GT(top(L"新屏幕"), top(desktop));

  win.move(Point{5, 300});  // beside the list
  win.run(400);
  EXPECT_LT(top(desktop), top(projector));
  EXPECT_LT(top(L"新屏幕"), top(projector));
}

TEST_F(OnlineTest, LeavingTheWindowSortsToo) {
  win.move(onRows());
  ready(1);
  EXPECT_LT(top(projector), top(desktop));
  win.move(std::nullopt);
  win.run(400);
  EXPECT_LT(top(desktop), top(projector));
}

TEST_F(OnlineTest, WithoutAnimationsRowsJumpAndNoTimerRuns) {
  win.animations = false;
  ready(1);
  EXPECT_FALSE(win.motionRunning());
  EXPECT_LT(top(desktop), top(projector));
  EXPECT_EQ(linesInView(win.root()).at(1)->ringOpacity, 0.0f);
}

TEST_F(OnlineTest, AHiddenWindowTakesTheNewOrderAtOnce) {
  win.move(onRows());
  win.shown = false;
  ready(1);
  EXPECT_FALSE(win.motionRunning());
  EXPECT_LT(top(desktop), top(projector));
}

TEST_F(OnlineTest, HidingEndsWhatMoves) {
  ready(1);
  ASSERT_TRUE(win.motionRunning());
  win.shown = false;
  win.run(100);  // no paint: the timer notices
  EXPECT_FALSE(win.motionRunning());
  const float settled = top(desktop);
  win.shown = true;
  win.onModelChanged();
  EXPECT_EQ(top(desktop), settled);
  EXPECT_FALSE(win.motionRunning());
}

TEST_F(OnlineTest, ADialogPausesTheRows) {
  ready(1);
  win.openSettings();
  win.paint();
  EXPECT_FALSE(win.motionRunning());
  SendMessageW(win.hwnd(), WM_KEYDOWN, VK_ESCAPE, 0);
  win.paint();
  EXPECT_TRUE(win.motionRunning());
}

TEST_F(OnlineTest, ASlidingRowIsClickedWhereItIsDrawn) {
  ready(1);
  win.run(50);  // on the way
  const auto connect = buttons(*rowOf(win.root(), desktop), L"连接");
  ASSERT_EQ(connect.size(), 1u);
  const float s = win.dpiScale();
  const LPARAM where = MAKELPARAM(static_cast<int>(connect[0]->bounds.cx() * s),
                                  static_cast<int>(connect[0]->bounds.cy() * s));
  SendMessageW(win.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, where);
  SendMessageW(win.hwnd(), WM_LBUTTONUP, 0, where);
  EXPECT_EQ(vm.calls, std::vector<std::wstring>{L"connect 2"});
}

TEST(HostLayout, ReadyRowsWithTheDriverCardDoNotOverlap) {
  const std::filesystem::path png = std::filesystem::temp_directory_path() / L"ed_host_ready_test.png";
  for (const Size size : {Size{896, 560}, Size{853, 453}, Size{780, 416}, Size{768, 408}}) {
    SCOPED_TRACE(testing::Message() << size.w << "x" << size.h);
    FakeViewModel vm({.state = L"mixed", .driver = L"missing"});
    for (auto& s : vm.list) {
      s.state = ScreenState::Disconnected;
      s.ready = true;
    }
    HostWindow win(vm);
    win.setRenderSize(size.w, size.h);
    ASSERT_TRUE(win.renderToPng(png.wstring()));
    checkLayout(win.root());
    // 4 free above and below each fill.
    auto lines = linesInView(win.root());
    ASSERT_EQ(lines.size(), 4u);
    for (std::size_t i = 2; i < lines.size(); ++i)
      EXPECT_GE(lines[i]->parent()->bounds.y - lines[i - 1]->parent()->bounds.bottom(), 1.0f);
  }
  std::error_code ignored;
  std::filesystem::remove(png, ignored);
}

TEST(HostLayout, LongNamesAndManyScreensInAnySize) {
  const std::filesystem::path png = std::filesystem::temp_directory_path() / L"ed_host_view_test.png";
  for (const int count : {0, 2, 12})
    for (const Size size : {Size{896, 560}, Size{853, 453}, Size{822, 480}, Size{780, 416}, Size{768, 408}}) {
      SCOPED_TRACE(testing::Message() << count << " screens, " << size.w << "x" << size.h);
      FakeViewModel vm({.state = L"error", .driver = L"missing", .allNearby = true});
      const ScreenInfo sample = vm.list[1];
      vm.list.clear();
      for (int i = 0; i < count; ++i) {
        ScreenInfo s = sample;
        s.id = i + 1;
        s.name = std::wstring(60, L'屏');
        s.typeLabel = std::wstring(60, L'W');
        s.removable = true;
        vm.list.push_back(s);
      }
      HostWindow win(vm);
      win.setRenderSize(size.w, size.h);
      for (const PageId page : {PageId::Screens, PageId::Arrange, PageId::Connect}) {
        SCOPED_TRACE(static_cast<int>(page));
        win.showPage(page);
        ASSERT_TRUE(win.renderToPng(png.wstring()));
        if (page == PageId::Screens) {
          EXPECT_NE(label(win.root(), L"还差一步：安装扩展屏组件"), nullptr);
        }
        checkLayout(win.root());
      }
      win.showPage(PageId::Screens);
      win.openSettings();
      for (int dialog = 0; dialog < 2; ++dialog) {
        if (dialog == 1) {
          if (!count) break;
          win.openScreen(1);
          win.setPendingMbps(14);
        }
        ASSERT_TRUE(win.renderToPng(png.wstring()));
        Widget& layer = *win.topOverlay();
        checkLayout(layer);
        // The buttons are inside the window, below the title bar.
        std::vector<Widget*> must;
        for (auto* c : all<cosmos::CloseButton>(layer)) must.push_back(c);
        for (const wchar_t* text : {L"完成", L"取消", L"应用更改"})
          for (Button* b : buttons(layer, text)) must.push_back(b);
        EXPECT_GE(must.size(), 2u);
        for (const Widget* w : must) {
          EXPECT_GE(w->bounds.y, theme::titleBarHeight);
          EXPECT_LE(w->bounds.bottom(), size.h);
        }
      }
    }
  std::error_code ignored;
  std::filesystem::remove(png, ignored);
}

}  // namespace
}  // namespace ed::host
