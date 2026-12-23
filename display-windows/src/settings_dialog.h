// SPDX-License-Identifier: GPL-3.0-only
// The "设置" dialog of the display (mockup v5/04): every setting, applied and saved at once. An overlay of the
// window; only 完成, the close button and Escape close it.
#pragma once
#include <functional>
#include <memory>

#include "display_views.h"
#include "ed/ui/window.h"

namespace ed::display {

class SettingsDialog : public ed::ui::Widget {
 public:
  // `dismissed` is called when the window closes the dialog, for whatever reason.
  SettingsDialog(ed::ui::Window& window, DisplayServices& svc, std::function<void()> dismissed);
  ~SettingsDialog() override;

  void refresh();  // re-read the view model; a name being typed is kept
  ed::ui::Rect card() const;

  void layout() override;
  void paintSelf(ed::ui::Canvas& c) override;
  bool interactive() const override { return true; }
  bool titleBarUsable() const override { return true; }
  // Clicking anywhere else while the device name is being edited ends the edit.
  ed::ui::Widget* hitTest(ed::ui::Point p, bool interactiveOnly) override;
  bool onKeyDown(unsigned vk) override;
  void onDismissed() override;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ed::display
