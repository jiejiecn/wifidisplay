// SPDX-License-Identifier: GPL-3.0-only
// In-window modal confirmation dialog (card style on a dimmed backdrop), shown through Window::setOverlay().
#pragma once
#include <functional>
#include <string>

#include "ed/ui/widget.h"
#include "ed/ui/window.h"

namespace ed::display {

class ConfirmDialog : public ed::ui::Widget {
 public:
  ConfirmDialog(ed::ui::Window& w, std::wstring title, std::wstring body, std::wstring cancelText,
                std::wstring confirmText, std::function<void()> onConfirm);

  bool interactive() const override { return true; }
  ed::ui::Widget* hitTest(ed::ui::Point p, bool) override { return bounds.contains(p) ? this : nullptr; }
  void paintSelf(ed::ui::Canvas& c) override;
  void onMouseMove(ed::ui::Point p) override;
  void onMouseDown(ed::ui::Point p) override;
  void onMouseUp(ed::ui::Point p) override;
  const wchar_t* cursor() const override;

 private:
  struct Geometry {
    ed::ui::Rect card, cancel, confirm;
    float titleY = 0, bodyY = 0, bodyH = 0;
  };
  Geometry geometry() const;
  int buttonAt(ed::ui::Point p) const;  // 0 cancel, 1 confirm, -1 none

  ed::ui::Window& win_;
  std::wstring title_, body_, cancelText_, confirmText_;
  std::function<void()> onConfirm_;
  int hover_ = -1, down_ = -1;
};

}  // namespace ed::display
