// SPDX-License-Identifier: GPL-3.0-only
#include "confirm_dialog.h"

#include <algorithm>
#include <cmath>

#include "ed/ui/cosmos.h"

namespace ed::display {

using namespace ed::ui;

namespace {
constexpr float kWidth = 360.0f, kPad = 21.0f, kBtnH = 32.0f, kBtnGap = 8.0f;  // kPad includes the border

TextStyle buttonStyle(Color color) {
  TextStyle s;
  s.size = 13;
  s.color = color;
  s.h = HAlign::Center;
  return s;
}

TextStyle titleStyle() {
  TextStyle s;
  s.size = 16;
  s.ellipsis = true;
  s.bold = true;
  s.color = theme::text;
  s.v = VAlign::Top;
  return s;
}
TextStyle bodyStyle() {
  TextStyle s;
  s.size = 12.5f;
  s.color = theme::muted;
  s.v = VAlign::Top;
  s.wrap = true;
  s.lineHeight = 19.0f;
  return s;
}
}  // namespace

ConfirmDialog::ConfirmDialog(Window& w, std::wstring title, std::wstring body, std::wstring cancelText,
                             std::wstring confirmText, std::function<void()> onConfirm)
    : win_(w),
      title_(std::move(title)),
      body_(std::move(body)),
      cancelText_(std::move(cancelText)),
      confirmText_(std::move(confirmText)),
      onConfirm_(std::move(onConfirm)) {
  Size sz = w.logicalSize();
  bounds = {0, 0, sz.w, sz.h};
}

ConfirmDialog::Geometry ConfirmDialog::geometry() const {
  Geometry g;
  float bodyW = kWidth - 2 * kPad;
  float bodyH = std::ceil(measureTextEx(body_, bodyStyle(), bodyW).height);
  const float h = bodyH + 135;  // 154 with one line of body text
  g.card = {std::round(bounds.cx() - kWidth * 0.5f), std::round(bounds.cy() - h * 0.5f), kWidth, h};
  g.titleY = g.card.y + 19;
  g.bodyY = g.titleY + 22 + 8;
  g.bodyH = bodyH;
  const float by = g.bodyY + bodyH + 18;
  const float wCancel = std::ceil(measureText(cancelText_, buttonStyle(theme::text)).w) + 32 + 2;
  const float wConfirm = std::ceil(measureText(confirmText_, buttonStyle(theme::text)).w) + 32 + 2;
  g.confirm = {g.card.right() - kPad - wConfirm, by, wConfirm, kBtnH};
  g.cancel = {g.confirm.x - kBtnGap - wCancel, by, wCancel, kBtnH};
  return g;
}

int ConfirmDialog::buttonAt(Point p) const {
  Geometry g = geometry();
  if (g.cancel.contains(p)) return 0;
  if (g.confirm.contains(p)) return 1;
  return -1;
}

void ConfirmDialog::paintSelf(Canvas& c) {
  Size sz = win_.logicalSize();
  bounds = {0, 0, sz.w, sz.h};
  cosmos::drawShade(c, bounds);
  Geometry g = geometry();
  cosmos::drawDialog(c, g.card);
  c.text(title_, Rect{g.card.x + kPad, g.titleY, g.card.w - 2 * kPad, 22}, titleStyle());
  c.text(body_, Rect{g.card.x + kPad, g.bodyY, g.card.w - 2 * kPad, g.bodyH + 2}, bodyStyle());

  const auto button = [&](const Rect& r, int index, const std::wstring& label, Color fill, Color hovered,
                          Color pressed, Color line, Color text) {
    const bool hov = hover_ == index, pr = down_ == index && hov;
    c.fillRRect(r, theme::buttonRadius, pr ? pressed : hov ? hovered : fill);
    c.strokeRRect(r, theme::buttonRadius, line);
    c.text(label, r, buttonStyle(text));
  };
  button(g.cancel, 0, cancelText_, theme::buttonFill, theme::buttonHover, theme::buttonPressed,
         hover_ == 0 ? theme::buttonLineHover : theme::buttonLine, theme::buttonText);
  button(g.confirm, 1, confirmText_, theme::dangerFill, theme::dangerHover, theme::dangerPressed,
         theme::danger.withAlpha(hover_ == 1 ? 0.5f : 0.35f), theme::danger);
}

void ConfirmDialog::onMouseMove(Point p) {
  int b = buttonAt(p);
  if (b != hover_) {
    hover_ = b;
    invalidate();
  }
}

void ConfirmDialog::onMouseDown(Point p) {
  down_ = buttonAt(p);
  invalidate();
}

void ConfirmDialog::onMouseUp(Point p) {
  int b = buttonAt(p);
  int d = down_;
  down_ = -1;
  if (b < 0 || b != d) {
    invalidate();
    return;
  }
  auto cb = b == 1 ? onConfirm_ : std::function<void()>();
  win_.closeOverlay();  // this object moves to the graveyard; do not touch members afterwards
  if (cb) cb();
}

const wchar_t* ConfirmDialog::cursor() const { return hover_ >= 0 ? IDC_HAND : nullptr; }

}  // namespace ed::display
