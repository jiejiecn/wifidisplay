// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>

#include "ed/ui/tray_icon.h"
#include "ed/ui/window.h"
#include "host_pages.h"
#include "pair_dialog.h"
#include "sidebar.h"

namespace ed::host {

class HostWindow : public ed::ui::Window {
 public:
  explicit HostWindow(IHostViewModel& vm);

  void showPage(PageId id);
  PageId currentPage() const { return current_; }
  void setExpandMore(bool on);
  void setPendingMbps(float mbps);
  // Re-reads the view model into the sidebar and all pages.
  void onModelChanged();
  // With an icon the user's close hides the window instead of ending the program.
  void setTray(ed::ui::TrayIcon* tray) { tray_ = tray; }
  // Shows the window again (hidden or minimized) and brings it to the front.
  void open();

 protected:
  void layoutContent(const ed::ui::Rect& area) override;
  void onUserClose() override;

 private:
  // Opens or closes the code dialog as the view model says.
  void syncDialog();

  IHostViewModel& vm_;
  ed::ui::TrayIcon* tray_ = nullptr;
  PairDialog* dialog_ = nullptr;
  HIMC imc_ = nullptr;  // the input method, put aside while digits are typed
  HostServices svc_;
  Sidebar* sidebar_ = nullptr;
  std::array<ed::ui::NavItem*, 4> nav_{};
  std::array<HostPage*, 4> pages_{};
  PageId current_ = PageId::Screens;
};

}  // namespace ed::host
