// SPDX-License-Identifier: GPL-3.0-only
// The dialog that asks for the 6 digits a display shows (docs/02-architecture.md section 3.3, mockup v7/06), shown
// through Window::setOverlay(). It reads its state from the view model on every paint; typing, Backspace, paste and
// Escape arrive as key codes.
#pragma once
#include <string>

#include "ed/ui/widgets.h"
#include "ed/ui/window.h"
#include "host_view_model.h"

namespace ed::host {

class PairDialog : public ed::ui::Widget {
 public:
  PairDialog(ed::ui::Window& window, IHostViewModel& vm);

  ed::ui::Rect card() const;
  void layout() override;
  bool interactive() const override { return true; }
  void paintSelf(ed::ui::Canvas& c) override;
  bool onKeyDown(unsigned vk) override;

 private:
  void sync(const PairDialogState& state);  // takes over a new serial
  void append(const std::wstring& text);    // the digits of `text`; submits at six

  ed::ui::Window& win_;
  IHostViewModel& vm_;
  ed::ui::Button* cancel_;
  std::wstring digits_;
  unsigned serial_ = 0;
};

}  // namespace ed::host
