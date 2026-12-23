// SPDX-License-Identifier: GPL-3.0-only
#include "host_window.h"

#include <shellapi.h>

#include <imm.h>

#include <algorithm>

#include "radar.h"

namespace ed::host {

using namespace ed::ui;

namespace {
constexpr UINT kRadarFrameMs = 30;  // about 32 frames a second with the usual timer resolution
// The most one frame advances the sweep: after a stall or sleep it carries on instead of jumping.
constexpr double kRadarMaxStepSeconds = 0.1;

Window::Config makeConfig() {
  Window::Config c;
  c.title = L"无线扩展屏 · 电脑端";
  c.caption = L"无线扩展屏";
  c.width = 896;
  c.height = 560;
  c.resizable = false;
  return c;
}
}  // namespace

HostWindow::HostWindow(IHostViewModel& vm) : Window(makeConfig()), vm_(vm) {
  svc_.vm = &vm_;
  svc_.navigate = [this](PageId id) { showPage(id); };
  svc_.openDisplaySettings = [] {
    ShellExecuteW(nullptr, L"open", L"ms-settings:display", nullptr, nullptr, SW_SHOWNORMAL);
  };
  svc_.openSettings = [this] { openSettings(); };
  svc_.openScreen = [this](int id) { openScreen(id); };
  svc_.changed = [this] { onModelChanged(); };

  auto addPage = [&](PageId id, std::unique_ptr<HostPage> p) {
    HostPage* raw = p.get();
    root().attach(std::move(p));
    pages_[static_cast<size_t>(id)] = raw;
  };
  addPage(PageId::Screens, makeScreensPage(svc_));
  addPage(PageId::Arrange, makeArrangePage(svc_));
  addPage(PageId::Connect, makeConnectPage(svc_));
  onModelChanged();
  showPage(PageId::Screens);
}

void HostWindow::onModelChanged() {
  for (auto* p : pages_) p->refresh();
  if (screen_) screen_->refresh();  // closes itself when its screen is gone
  if (settings_) settings_->refresh();
  relayout();
  syncDialog();
  invalidate();
}

void HostWindow::syncDialog() {
  const bool wanted = vm_.pairDialog().open;
  if (wanted && !dialog_) {
    auto dialog = std::make_unique<PairDialog>(*this, vm_);
    dialog_ = dialog.get();
    setOverlay(std::move(dialog));
    if (hwnd()) {
      SetFocus(hwnd());  // the keyboard works at once
      imc_ = ImmAssociateContext(hwnd(), nullptr);
    }
  } else if (!wanted && dialog_) {
    const PairDialog* gone = dialog_;
    dialog_ = nullptr;
    closeOverlay(gone);
    if (hwnd()) ImmAssociateContext(hwnd(), imc_);
  }
}

void HostWindow::showPage(PageId id) {
  if (id != current_) closeDialogs();
  current_ = id;
  for (size_t i = 0; i < pages_.size(); ++i) pages_[i]->setVisible(i == static_cast<size_t>(id));
  vm_.setConnectPageVisible(id == PageId::Connect);
  pages_[static_cast<size_t>(id)]->refresh();
  relayout();
  invalidate();
}

void HostWindow::openSettings() {
  auto dialog = std::make_unique<SettingsDialog>(*this, vm_, [this] { settings_ = nullptr; });
  SettingsDialog* raw = dialog.get();
  setOverlay(std::move(dialog));
  settings_ = raw;
}

void HostWindow::openScreen(int screenId) {
  bool there = false;
  for (const auto& s : vm_.screens()) there = there || s.id == screenId;
  if (!there) return;
  auto dialog = std::make_unique<ScreenDialog>(*this, svc_, screenId, [this] { screen_ = nullptr; });
  ScreenDialog* raw = dialog.get();
  setOverlay(std::move(dialog));
  screen_ = raw;
}

void HostWindow::openFirstScreen() {
  const auto screens = vm_.screens();
  if (!screens.empty()) openScreen(screens.front().id);
}

void HostWindow::closeDialogs() {
  if (screen_) closeOverlay(screen_);
  if (settings_) closeOverlay(settings_);
}

void HostWindow::setPendingMbps(float mbps) {
  if (!screen_) openFirstScreen();
  if (screen_) screen_->setPendingMbps(mbps);
}

void HostWindow::onUserClose() {
  if (!tray_) return Window::onUserClose();
  // Nobody looks at 添加屏幕 in a hidden window.
  if (tray_->hideWindow(hwnd())) vm_.setConnectPageVisible(false);
}

void HostWindow::open() {
  if (!hwnd()) return;
  ed::ui::TrayIcon::showWindow(hwnd());
  if (current_ == PageId::Connect) vm_.setConnectPageVisible(true);
  if (dialog_) SetFocus(hwnd());
  invalidate();  // painting starts the sweep again
}

bool HostWindow::onScreen() const { return hwnd() && IsWindowVisible(hwnd()) && !IsIconic(hwnd()); }

bool HostWindow::animationsOn() const {
  BOOL on = TRUE;
  SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
  return on != FALSE;
}

bool HostWindow::radarWanted() const {
  return current_ == PageId::Connect && !hasOverlay() && onScreen() && animationsOn();
}

void HostWindow::syncRadar() {
  if (!animationsOn()) radarSwept_ = 0;  // the still picture
  if (!radarWanted()) return stopRadar();
  const auto now = std::chrono::steady_clock::now();
  if (radarTimer_) {
    const double step = std::chrono::duration<double>(now - radarAt_).count();
    radarSwept_ += std::min(step, kRadarMaxStepSeconds) * kRadarDegreesPerSecond;
  } else {
    // A hidden or minimized window is not painted, so the tick is what notices it.
    radarTimer_ = setTimer(kRadarFrameMs, [this] {
      if (radarWanted())
        invalidate(radarArea(logicalSize()));
      else
        stopRadar();
    });
  }
  radarAt_ = now;
}

void HostWindow::stopRadar() {
  if (!radarTimer_) return;
  killTimer(radarTimer_);
  radarTimer_ = 0;
}

void HostWindow::layoutContent(const Rect& area) {
  for (auto* p : pages_) p->bounds = area;
}

void HostWindow::paintBackground(Canvas& c) {
  Window::paintBackground(c);
  if (current_ == PageId::Screens) cosmos::drawArt(c, logicalSize(), cosmos::kOrbit);
  // Offscreen (--screenshot) is always the still picture.
  if (c.bitmaps()) syncRadar();
  if (current_ == PageId::Connect) drawRadar(c, logicalSize(), c.bitmaps() ? radarSwept_ : 0.0);
}

bool HostWindow::onKeyDown(UINT vk) {
  if (vk != VK_ESCAPE || current_ == PageId::Screens) return false;
  showPage(PageId::Screens);
  return true;
}

}  // namespace ed::host
