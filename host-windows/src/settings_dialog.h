// SPDX-License-Identifier: GPL-3.0-only
// 设置 (mockups v9-low-latency/01-03, v7/08 without an Intel adapter): 开机自动启动, 低延迟模式 and what this program
// is. Its controls take the keyboard and are told to screen readers.
#pragma once
#include "host_dialog.h"
#include "host_view_model.h"

namespace ed::host {

class SettingsDialog : public HostDialog {
 public:
  static constexpr unsigned kTipDelayMs = 300;  // of the pointer resting on the info icon

  SettingsDialog(ed::ui::Window& window, IHostViewModel& vm, ed::ui::Callback dismissed);
  ~SettingsDialog() override;

  void refresh() override;
  bool onKeyDown(unsigned vk) override;
  void onWindowDeactivated() override { closeTip(); }
  void onDismissed() override;

  // The bubble of 低延迟模式, shown as if the pointer had rested on its icon (--low-latency tip).
  void showTip();
  // The wait before the bubble: whether it runs, and its end without waiting (tests).
  bool tipPending() const { return tipTimer_ != 0; }
  void elapseTipDelay();

 protected:
  float layoutBody(ed::ui::Point origin, float width) override;
  void paintBody(ed::ui::Canvas& c, ed::ui::Point origin, float width) override;
  void layoutFooter(const ed::ui::Rect& inner, float top) override;
  void paintFooter(ed::ui::Canvas& c, const ed::ui::Rect& inner, float top) override;

 private:
  class InfoIcon;
  class Tip;
  SettingsDialog(ed::ui::Window& window, IHostViewModel& vm, ed::ui::Callback dismissed, bool lowLatency);

  void iconEntered();
  void iconLeft();
  void iconClicked();
  void iconFocus(bool focused);
  void stopTipTimer();
  void closeTip();
  // Shows or hides the bubble, and places it beside the icon.
  void updateTip();

  IHostViewModel& vm_;
  const bool lowLatencyShown_;  // asked once: the group does not come or go while the dialog is open
  ed::ui::cosmos::SettingsRow* startRow_;
  ed::ui::Toggle* start_;
  ed::ui::cosmos::SettingsRow* lowRow_ = nullptr;  // the three below only with the group
  InfoIcon* info_ = nullptr;
  ed::ui::Toggle* low_ = nullptr;
  Tip* tip_ = nullptr;
  ed::ui::Button* done_;
  // Why the bubble shows; it goes when neither holds.
  bool tipByPointer_ = false, tipByKeyboard_ = false;
  int tipTimer_ = 0;
  float tipScroll_ = 0;
};

}  // namespace ed::host
