// SPDX-License-Identifier: GPL-3.0-only
#include "host_dialog.h"

#include <algorithm>
#include <cmath>

namespace ed::host {

using namespace ed::ui;
using cosmos::cut;
using cosmos::ts;

namespace {
constexpr float kWidth = 460.0f, kFooter = 52.0f;
constexpr float kMargin = 4.0f;  // below a dialog that fills the window
}  // namespace

class HostDialog::Body : public Page {
 public:
  explicit Body(HostDialog& d) : dialog_(d) {}
  void paintSelf(Canvas& c) override { dialog_.paintBody(c, origin_, bounds.w); }

 protected:
  float doLayout(const Rect& area, float scrollY) override {
    origin_ = {area.x, area.y - dialog_.header_ - scrollY};
    return dialog_.layoutBody(origin_, area.w) - dialog_.header_;
  }

 private:
  HostDialog& dialog_;
  Point origin_;
};

HostDialog::HostDialog(Window& window, float height, float header, Callback dismissed)
    : win_(window), height_(height), header_(header), dismissed_(std::move(dismissed)) {
  setOwner(&window);
  body_ = add<Body>(*this);
  close_ = add<cosmos::CloseButton>();
  close_->onClicked = [this] { close(); };
}

Widget& HostDialog::body() { return *body_; }
Widget& HostDialog::closeButton() { return *close_; }
float HostDialog::scrollY() const { return body_->scrollY(); }

Button* HostDialog::addButton(const wchar_t* text, ButtonKind kind) {
  Button* b = add<Button>(text, kind);
  b->fontSize = 13;
  b->height = 32;
  b->paddingX = 20;
  if (kind == ButtonKind::Primary) b->outline = 0;
  return b;
}

Rect HostDialog::card() const {
  const Size size = win_.logicalSize();
  // Never under the title bar, where the ✕ could not be clicked.
  const float top = theme::titleBarHeight + 1;
  const float h = std::min(height_, size.h - top - kMargin);
  return {std::round((size.w - kWidth) * 0.5f), std::max(top, std::round((size.h - h) * 0.5f)), kWidth, h};
}

void HostDialog::layout() {
  const Size size = win_.logicalSize();
  bounds = {0, 0, size.w, size.h};
  const Rect k = card().inset(1);
  const float footer = k.bottom() - kFooter;
  body_->bounds = {k.x, k.y + header_, k.w, footer - k.y - header_};
  close_->bounds = {k.right() - 41, k.y + 8, 32, 32};
  layoutFooter(k, footer);
}

void HostDialog::paintSelf(Canvas& c) {
  cosmos::drawShade(c, bounds);
  const Rect card = this->card(), k = card.inset(1);
  cosmos::drawDialog(c, card);
  const float footer = k.bottom() - kFooter;
  cosmos::drawDialogFooter(c, k, footer);
  c.text(title_, Rect{k.x + 20, k.y + titleTop_, k.w - 70, 48}, cut(ts(16, theme::text, true)));
  if (!subtitle_.empty()) c.text(subtitle_, Rect{k.x + 20, k.y + 36, k.w - 40, 16}, cut(ts(12, cosmos::note)));
  paintFooter(c, k, footer);
}

void HostDialog::onDismissed() {
  if (dismissed_) dismissed_();
}

}  // namespace ed::host
