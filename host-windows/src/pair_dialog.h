// SPDX-License-Identifier: GPL-3.0-only
// The dialog that asks for the 6 digits a display shows (docs/02-architecture.md section 3.3), shown through
// Window::setOverlay(). It reads its state from the view model on every paint; typing, Backspace, paste and
// Escape arrive as key codes.
#pragma once
#include <string>

#include "ed/ui/widget.h"
#include "ed/ui/window.h"
#include "host_view_model.h"

namespace ed::host {

class PairDialog : public ed::ui::Widget {
 public:
  PairDialog(ed::ui::Window& window, IHostViewModel& vm);

  bool interactive() const override { return true; }
  ed::ui::Widget* hitTest(ed::ui::Point p, bool) override { return bounds.contains(p) ? this : nullptr; }
  void paintSelf(ed::ui::Canvas& c) override;
  void onMouseMove(ed::ui::Point p) override;
  void onMouseDown(ed::ui::Point p) override;
  void onMouseUp(ed::ui::Point p) override;
  bool onKeyDown(unsigned vk) override;
  const wchar_t* cursor() const override;

 private:
  struct Geometry {
    ed::ui::Rect card, cancel;
    float titleY = 0, boxesY = 0, statusY = 0;
  };
  Geometry geometry() const;
  void sync(const PairDialogState& state);  // takes over a new serial
  void append(const std::wstring& text);    // the digits of `text`; submits at six

  ed::ui::Window& win_;
  IHostViewModel& vm_;
  std::wstring digits_;
  unsigned serial_ = 0;
  bool hover_ = false, down_ = false;
};

}  // namespace ed::host
