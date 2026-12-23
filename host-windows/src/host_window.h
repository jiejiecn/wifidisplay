// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>

#include "ed/ui/tray_icon.h"
#include "ed/ui/window.h"
#include "host_pages.h"
#include "pair_dialog.h"
#include "screen_dialog.h"
#include "settings_dialog.h"

namespace ed::host {

class HostWindow : public ed::ui::Window {
 public:
  explicit HostWindow(IHostViewModel& vm);

  // Leaving a page closes the dialogs over it.
  void showPage(PageId id);
  PageId currentPage() const { return current_; }
  // The 设置 dialog and that of a screen (nothing when there is no such screen).
  void openSettings();
  void openScreen(int screenId);
  void openFirstScreen();
  void closeDialogs();  // those two; the code dialog stays
  void setPendingMbps(float mbps);  // moves the first screen's slider without applying
  // Re-reads the view model into all pages and dialogs.
  void onModelChanged();
  // With an icon the user's close hides the window instead of ending the program.
  void setTray(ed::ui::TrayIcon* tray) { tray_ = tray; }
  // Shows the window again (hidden or minimized) and brings it to the front.
  void open();

 protected:
  void layoutContent(const ed::ui::Rect& area) override;
  void paintBackground(ed::ui::Canvas& c) override;
  bool onKeyDown(UINT vk) override;
  void onUserClose() override;

 private:
  // Opens or closes the code dialog as the view model says.
  void syncDialog();

  IHostViewModel& vm_;
  ed::ui::TrayIcon* tray_ = nullptr;
  PairDialog* dialog_ = nullptr;
  HIMC imc_ = nullptr;  // the input method, put aside while digits are typed
  HostServices svc_;
  ScreenDialog* screen_ = nullptr;  // while the dialog is open
  SettingsDialog* settings_ = nullptr;
  std::array<HostPage*, 3> pages_{};
  PageId current_ = PageId::Screens;
};

}  // namespace ed::host
