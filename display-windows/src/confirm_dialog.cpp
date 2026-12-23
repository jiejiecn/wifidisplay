// SPDX-License-Identifier: GPL-3.0-only
#include "confirm_dialog.h"

#include <algorithm>
#include <cmath>

namespace ed::display {

using namespace ed::ui;

namespace {
constexpr float kWidth = 360.0f, kPad = 20.0f, kBtnH = 30.0f, kBtnGap = 8.0f;

TextStyle titleStyle() {
  TextStyle s;
  s.size = 15;
  s.ellipsis = true;
  s.bold = true;
  s.color = theme::textStrong;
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
  float h = kPad - 2 + 20 + 8 + bodyH + 18 + kBtnH + 16;
  g.card = {std::round(bounds.cx() - kWidth * 0.5f), std::round(bounds.cy() - h * 0.5f), kWidth, h};
  g.titleY = g.card.y + kPad - 2;
  g.bodyY = g.titleY + 20 + 8;
  g.bodyH = bodyH;
  float by = g.card.bottom() - 16 - kBtnH;
  TextStyle bs;
  bs.size = 12.5f;
  float wCancel = std::ceil(measureText(cancelText_, bs).w) + 26 + 2;
  float wConfirm = std::ceil(measureText(confirmText_, bs).w) + 26 + 2;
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
  c.fillRect(bounds, Color::rgb(0x101828, 0.38f));
  Geometry g = geometry();
  c.shadow(g.card, 12, 18, 48, Color::rgb(0x101828, 0.30f));
  c.fillRRect(g.card, 12, theme::surface);
  c.strokeRRect(g.card, 12, theme::border2);
  c.text(title_, Rect{g.card.x + kPad, g.titleY, g.card.w - 2 * kPad, 20}, titleStyle());
  c.text(body_, Rect{g.card.x + kPad, g.bodyY, g.card.w - 2 * kPad, g.bodyH + 2}, bodyStyle());

  // Cancel: default button look.
  {
    bool hov = hover_ == 0, pr = down_ == 0 && hov;
    Color bg = pr ? Color::rgb(0xe9edf2) : hov ? Color::rgb(0xf5f7fa) : theme::surface;
    c.fillRRect(g.cancel, theme::controlRadius, bg);
    c.strokeRRect(g.cancel, theme::controlRadius, hov ? Color::rgb(0x000000, 0.2f) : theme::border2);
    TextStyle st;
    st.size = 12.5f;
    st.color = Color::rgb(0x22272e);
    st.h = HAlign::Center;
    c.text(cancelText_, g.cancel, st);
  }
  // Confirm: danger button look (red text on white, red outline).
  {
    bool hov = hover_ == 1, pr = down_ == 1 && hov;
    Color bg = pr ? Color::rgb(0xfbe3e0) : hov ? Color::rgb(0xfdf3f2) : theme::surface;
    c.fillRRect(g.confirm, theme::controlRadius, bg);
    c.strokeRRect(g.confirm, theme::controlRadius, theme::danger.withAlpha(hov ? 0.5f : 0.35f));
    TextStyle st;
    st.size = 12.5f;
    st.bold = true;
    st.color = theme::danger;
    st.h = HAlign::Center;
    c.text(confirmText_, g.confirm, st);
  }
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
