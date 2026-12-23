// SPDX-License-Identifier: GPL-3.0-only
// 设置 (mockup v7/08): 开机自动启动 and what this program is.
#pragma once
#include "host_dialog.h"
#include "host_view_model.h"

namespace ed::host {

class SettingsDialog : public HostDialog {
 public:
  SettingsDialog(ed::ui::Window& window, IHostViewModel& vm, ed::ui::Callback dismissed);

  void refresh() override;

 protected:
  float layoutBody(ed::ui::Point origin, float width) override;
  void paintBody(ed::ui::Canvas& c, ed::ui::Point origin, float width) override;
  void layoutFooter(const ed::ui::Rect& inner, float top) override;
  void paintFooter(ed::ui::Canvas& c, const ed::ui::Rect& inner, float top) override;

 private:
  IHostViewModel& vm_;
  ed::ui::cosmos::SettingsRow* startRow_;
  ed::ui::Toggle* start_;
  ed::ui::Button* done_;
};

}  // namespace ed::host
