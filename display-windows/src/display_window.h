// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "display_views.h"
#include "ed/ui/tray_icon.h"
#include "ed/ui/window.h"

namespace ed::display {

class SettingsDialog;

class DisplayWindow : public ed::ui::Window {
 public:
  enum class View { Config, Runtime };

  explicit DisplayWindow(IDisplayViewModel& vm);

  void showView(View v);
  View view() const { return view_; }
  // Re-read the view model after it was changed from outside.
  void refresh();
  // Opens the in-window "取消配对" confirmation (also used by --page unpair-confirm).
  void openUnpairConfirm();
  // Opens the 设置 dialog (also used by --page settings).
  void openSettings();
  // Starts the 1 s (pairing countdown) and 500 ms (runtime stats) timers; interactive mode only.
  void startLive();
  // Switch to the runtime view (real fullscreen when the 全屏显示 setting is on).
  void enterRuntime();
  // Back to the main view; a running session goes on.
  void leaveRuntime();
  // Never go full screen (--windowed).
  void setWindowed(bool windowed) { windowed_ = windowed; }
  // With an icon the user's close hides the window (leaving the picture first) instead of ending the program.
  void setTray(ed::ui::TrayIcon* tray) { tray_ = tray; }
  // Shows the window again (hidden or minimized); goes back to the picture while one is being received.
  void open();
  // The message a second start sends to a hidden window.
  void setShowMessage(UINT message) { showMessage_ = message; }
  RuntimeView& runtimeView() { return *runtime_; }
  // Client area of the runtime view in logical px.
  const ed::ui::Rect& videoArea() const { return videoArea_; }

  std::function<void()> onLayout;  // after the views were (re)placed or switched
  std::function<bool()> onClosing;  // false = not ready to be destroyed yet

 protected:
  void layoutContent(const ed::ui::Rect& area) override;
  void paintBackground(ed::ui::Canvas& c) override;
  bool onKeyDown(UINT vk) override;
  void onCloseRequested() override;
  void onUserClose() override;
  bool onRegisteredMessage(UINT message) override;

 private:
  void updateTitle();

  IDisplayViewModel& vm_;
  DisplayServices svc_;
  ConfigView* config_ = nullptr;
  RuntimeView* runtime_ = nullptr;
  View view_ = View::Config;
  SettingsDialog* settings_ = nullptr;  // while the dialog is open
  ed::ui::TrayIcon* tray_ = nullptr;
  UINT showMessage_ = 0;
  bool closing_ = false;  // shutting down: the tray does nothing any more
  bool live_ = false;
  bool windowed_ = false;
  ed::ui::Rect videoArea_{};
};

}  // namespace ed::display
