// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>
#include <chrono>
#include <optional>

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
  void showLowLatencyTip();  // in the open 设置 dialog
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
  // The sweep of 添加屏幕: whether its timer runs, and how far it has turned in all.
  bool radarRunning() const { return radarTimer_ != 0; }
  double radarSwept() const { return radarSwept_; }
  // The rows of the main view: whether their timer runs.
  bool motionRunning() const { return motionTimer_ != 0; }

 protected:
  // What the animations need besides the page: a window the user can see, and animations not turned off in Windows.
  virtual bool onScreen() const;
  virtual bool animationsOn() const;
  // Where the pointer is in the window (logical px); nothing when it is elsewhere.
  virtual std::optional<ed::ui::Point> pointer() const { return pointer_; }
  void onPointer(std::optional<ed::ui::Point> at) override;
  void layoutContent(const ed::ui::Rect& area) override;
  void paintBackground(ed::ui::Canvas& c) override;
  bool onKeyDown(UINT vk) override;
  void onUserClose() override;

 private:
  // Opens or closes the code dialog as the view model says.
  void syncDialog();
  bool radarWanted() const;
  // Starts, advances or stops the sweep; each paint of the window calls it.
  void syncRadar();
  void stopRadar();
  HostPage* screensPage() const { return pages_[static_cast<size_t>(PageId::Screens)]; }
  bool motionAllowed() const;
  // Starts or stops the timer of the main view's rows.
  void syncMotion();
  void tickMotion();
  void stopMotion();

  IHostViewModel& vm_;
  ed::ui::TrayIcon* tray_ = nullptr;
  PairDialog* dialog_ = nullptr;
  HIMC imc_ = nullptr;  // the input method, put aside while digits are typed
  HostServices svc_;
  ScreenDialog* screen_ = nullptr;  // while the dialog is open
  SettingsDialog* settings_ = nullptr;
  std::array<HostPage*, 3> pages_{};
  PageId current_ = PageId::Screens;
  int radarTimer_ = 0;  // 0: stopped
  double radarSwept_ = 0;  // degrees
  std::chrono::steady_clock::time_point radarAt_;  // up to when radarSwept_ counts, while running
  std::optional<ed::ui::Point> pointer_;
  int motionTimer_ = 0;  // 0: stopped
  std::chrono::steady_clock::time_point motionAt_;  // up to when the rows have moved, while running
};

}  // namespace ed::host
