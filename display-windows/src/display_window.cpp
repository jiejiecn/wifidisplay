// SPDX-License-Identifier: GPL-3.0-only
#include "display_window.h"

#include "confirm_dialog.h"
#include "ed/ui/cosmos.h"
#include "settings_dialog.h"

namespace ed::display {

using namespace ed::ui;

namespace {
Window::Config makeConfig(const std::wstring& deviceName) {
  Window::Config c;
  c.caption = L"无线扩展屏";
  c.title = L"无线扩展屏 · 显示端 — " + deviceName;
  c.width = 896;
  c.height = 560;
  c.resizable = false;
  return c;
}
}  // namespace

DisplayWindow::DisplayWindow(IDisplayViewModel& vm) : Window(makeConfig(vm.settings().deviceName)), vm_(vm) {
  svc_.vm = &vm_;
  svc_.confirmUnpair = [this] { openUnpairConfirm(); };
  svc_.openSettings = [this] { openSettings(); };
  svc_.settingsChanged = [this] { refresh(); };
  svc_.returnToPicture = [this] { enterRuntime(); };
  config_ = root().add<ConfigView>(svc_);
  runtime_ = root().add<RuntimeView>(svc_);
  showView(View::Config);
}

void DisplayWindow::updateTitle() { setTitle(L"无线扩展屏 · 显示端 — " + vm_.settings().deviceName); }

void DisplayWindow::refresh() {
  config_->refresh();
  if (settings_) settings_->refresh();
  updateTitle();
  invalidate();
}

void DisplayWindow::showView(View v) {
  closeAllOverlays();  // dialogs and popups of the view being left
  view_ = v;
  config_->setVisible(v == View::Config);
  runtime_->setVisible(v == View::Runtime);
  if (v == View::Config) {
    config_->refresh();
  } else {
    runtime_->onEnter(live_);
  }
  relayout();
  invalidate();
}

void DisplayWindow::enterRuntime() {
  showView(View::Runtime);
  if (hwnd() && !windowed_ && vm_.settings().fullscreen) setFullscreen(true);
  runtime_->setWindowed(!fullscreen());
  relayout();
}

void DisplayWindow::leaveRuntime() {
  if (hwnd() && fullscreen()) setFullscreen(false);
  showView(View::Config);
}

void DisplayWindow::openUnpairConfirm() {
  std::wstring host = vm_.hasPairedHost() ? vm_.pairedHost().name : L"书房电脑";
  setOverlay(std::make_unique<ConfirmDialog>(
      *this, L"取消与“" + host + L"”的配对？", L"取消后，这台电脑需要重新输入配对码才能连接。", L"取消",
      L"确定取消配对", [this] {
        vm_.unpairHost();
        config_->refresh();
        invalidate();
      }));
}

void DisplayWindow::openSettings() {
  auto dialog = std::make_unique<SettingsDialog>(*this, svc_, [this] { settings_ = nullptr; });
  SettingsDialog* raw = dialog.get();
  setOverlay(std::move(dialog));
  settings_ = raw;
}

void DisplayWindow::startLive() {
  live_ = true;
  setTimer(1000, [this] {
    vm_.tickPairing();
    if (view_ == View::Config) refresh();
    invalidate();
  });
  setTimer(500, [this] {
    if (view_ != View::Runtime) return;
    vm_.tickRuntime();
    runtime_->onTick();
    invalidate();
  });
}

void DisplayWindow::paintBackground(Canvas& c) {
  Window::paintBackground(c);
  if (view_ == View::Config) cosmos::drawArt(c, logicalSize(), cosmos::kOrbit);
}

void DisplayWindow::layoutContent(const Rect& area) {
  config_->bounds = area;
  runtime_->bounds = area;
  videoArea_ = area;
  if (onLayout) onLayout();
}

void DisplayWindow::onCloseRequested() {
  closing_ = true;
  if (onClosing && !onClosing()) return;
  Window::onCloseRequested();
}

void DisplayWindow::onUserClose() {
  if (!tray_) return Window::onUserClose();
  if (closing_) return;
  if (view_ == View::Runtime) leaveRuntime();
  tray_->hideWindow(hwnd());
}

void DisplayWindow::open() {
  if (closing_ || !hwnd()) return;
  ed::ui::TrayIcon::showWindow(hwnd());
  const auto live = vm_.live();
  if (view_ != View::Runtime && live && live->state == LiveInfo::State::Connected) enterRuntime();
}

bool DisplayWindow::onRegisteredMessage(UINT message) {
  if (!showMessage_ || message != showMessage_) return false;
  open();
  return true;
}

bool DisplayWindow::onKeyDown(UINT vk) {
  if (view_ == View::Config) {
    if (vm_.live()) return false;
    // Hidden shortcut: demo connect (no real connection in the UI shell).
    if (vk == 'D' && (GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_SHIFT) & 0x8000)) {
      enterRuntime();
      return true;
    }
    return false;
  }
  if (vk == VK_ESCAPE) {
    leaveRuntime();
    return true;
  }
  if (vk == VK_F1) {
    DisplaySettings s = vm_.settings();
    s.showDebug = !s.showDebug;
    vm_.setSettings(s);
    invalidate();
    return true;
  }
  return false;
}

}  // namespace ed::display
