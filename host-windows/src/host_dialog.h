// SPDX-License-Identifier: GPL-3.0-only
// The frame of the Host's two dialogs (mockups v7/04 and 08): title and ✕, a body and a band of buttons. An overlay
// of the window; clicking beside it does nothing. In a window lower than the dialog the body scrolls.
#pragma once
#include <string>

#include "ed/ui/cosmos.h"
#include "ed/ui/window.h"

namespace ed::host {

class HostDialog : public ed::ui::Widget {
 public:
  // `dismissed` is called when the window closes the dialog, for whatever reason.
  HostDialog(ed::ui::Window& window, float height, float header, ed::ui::Callback dismissed);

  ed::ui::Rect card() const;
  void close() { win_.closeOverlay(this); }
  virtual void refresh() {}  // re-read the view model

  void layout() override;
  void paintSelf(ed::ui::Canvas& c) override;
  bool interactive() const override { return true; }
  bool titleBarUsable() const override { return true; }
  void onDismissed() override;

 protected:
  // The body, which the derived dialog fills: its children go there.
  ed::ui::Widget& body();
  // Places them, `origin` being the top left inside the dialog's border (moved up when scrolled); returns where the
  // content ends below it. Offsets are those of the mockup.
  virtual float layoutBody(ed::ui::Point origin, float width) = 0;
  virtual void paintBody(ed::ui::Canvas&, ed::ui::Point /*origin*/, float /*width*/) {}
  // The buttons, in the band starting at `top` of `inner`.
  virtual void layoutFooter(const ed::ui::Rect& inner, float top) = 0;
  virtual void paintFooter(ed::ui::Canvas&, const ed::ui::Rect& /*inner*/, float /*top*/) {}
  // A button of the footer.
  ed::ui::Button* addButton(const wchar_t* text, ed::ui::ButtonKind kind);
  // The ✕, and how far the body is scrolled.
  ed::ui::Widget& closeButton();
  float scrollY() const;

  std::wstring title_, subtitle_;
  float titleTop_ = 0;  // of the 48 px line of the title

  ed::ui::Window& win_;

 private:
  class Body;
  float height_, header_;
  ed::ui::Callback dismissed_;
  Body* body_;
  ed::ui::cosmos::CloseButton* close_;
};

}  // namespace ed::host
