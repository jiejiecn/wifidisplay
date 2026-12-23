// SPDX-License-Identifier: GPL-3.0-only
#include "host_window.h"

#include <shellapi.h>

#include <imm.h>

namespace ed::host {

using namespace ed::ui;

namespace {
Window::Config makeConfig() {
  Window::Config c;
  c.title = L"无线扩展屏 · 电脑端";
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

  // Pages first (painted below the sidebar), then the sidebar.
  auto addPage = [&](PageId id, std::unique_ptr<HostPage> p) {
    HostPage* raw = p.get();
    root().attach(std::move(p));
    pages_[static_cast<size_t>(id)] = raw;
  };
  addPage(PageId::Screens, makeScreensPage(svc_));
  addPage(PageId::Arrange, makeArrangePage(svc_));
  addPage(PageId::Connect, makeConnectPage(svc_));
  addPage(PageId::About, makeAboutPage(svc_));

  sidebar_ = root().add<Sidebar>();
  struct Item {
    PageId id;
    Icon icon;
    const wchar_t* text;
  };
  const Item items[] = {{PageId::Screens, Icon::Monitor, L"屏幕"},
                        {PageId::Arrange, Icon::Arrange, L"屏幕排列"},
                        {PageId::Connect, Icon::Wifi, L"连接"},
                        {PageId::About, Icon::Info, L"关于"}};
  for (const auto& it : items) {
    auto* n = sidebar_->add<NavItem>(it.icon, it.text);
    PageId id = it.id;
    n->onClicked = [this, id] { showPage(id); };
    nav_[static_cast<size_t>(it.id)] = n;
  }
  onModelChanged();
  showPage(PageId::Screens);
}

void HostWindow::onModelChanged() {
  const auto screens = vm_.screens();
  nav_[static_cast<size_t>(PageId::Screens)]->badge = static_cast<int>(screens.size());
  if (vm_.live()) {
    int connected = 0;
    for (const auto& s : screens) connected += s.state == ScreenState::Connected ? 1 : 0;
    sidebar_->footerOn = connected > 0;
    sidebar_->footerText = connected > 0 ? std::to_wstring(connected) + L" 台屏幕已连接" : L"没有连接屏幕";
  }
  for (auto* p : pages_) p->refresh();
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
    dialog_ = nullptr;
    closeOverlay();
    if (hwnd()) ImmAssociateContext(hwnd(), imc_);
  }
}

void HostWindow::showPage(PageId id) {
  current_ = id;
  for (size_t i = 0; i < pages_.size(); ++i) {
    bool on = i == static_cast<size_t>(id);
    pages_[i]->setVisible(on);
    nav_[i]->active = on;
  }
  vm_.setConnectPageVisible(id == PageId::Connect);
  pages_[static_cast<size_t>(id)]->refresh();
  relayout();
  invalidate();
}

void HostWindow::onUserClose() {
  if (!tray_) return Window::onUserClose();
  // Nobody looks at the 连接 page of a hidden window.
  if (tray_->hideWindow(hwnd())) vm_.setConnectPageVisible(false);
}

void HostWindow::open() {
  if (!hwnd()) return;
  ed::ui::TrayIcon::showWindow(hwnd());
  if (current_ == PageId::Connect) vm_.setConnectPageVisible(true);
  if (dialog_) SetFocus(hwnd());
}

void HostWindow::setExpandMore(bool on) {
  pages_[static_cast<size_t>(PageId::Screens)]->setExpandMore(on);
  relayout();
}

void HostWindow::setPendingMbps(float mbps) {
  pages_[static_cast<size_t>(PageId::Screens)]->setPendingMbps(mbps);
  relayout();
}

void HostWindow::layoutContent(const Rect& area) {
  sidebar_->bounds = {area.x, area.y, Sidebar::kWidth, area.h};
  Rect main{area.x + Sidebar::kWidth, area.y, area.w - Sidebar::kWidth, area.h};
  for (auto* p : pages_) p->bounds = main;
}

}  // namespace ed::host
