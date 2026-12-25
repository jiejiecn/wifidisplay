// SPDX-License-Identifier: GPL-3.0-only
#include <windows.h>

#include <algorithm>

#include "ed/ui/widget.h"
#include "ed/ui/window.h"

namespace ed::ui {

Widget::Widget() {
  static unsigned next = 0;  // widgets are made on the UI thread only
  id_ = ++next;
}

Widget::~Widget() {
  // Only the pointers the window keeps: the derived part of this widget is already gone.
  if (hovered_ || pressed_ || focused_)
    if (Window* w = window()) w->forget(this);
}

void Widget::attach(std::unique_ptr<Widget> child) {
  child->parent_ = this;
  children_.push_back(std::move(child));
}

Window* Widget::window() const {
  const Widget* w = this;
  while (w->parent_) w = w->parent_;
  return w->owner_;
}

void Widget::invalidate() {
  if (Window* w = window()) w->invalidate();
}

void Widget::setVisible(bool v) {
  if (visible_ == v) return;
  visible_ = v;
  std::function<void(Widget&)> notify = [&](Widget& w) {
    w.onVisibilityChanged();
    for (auto& c : w.children_) notify(*c);
  };
  notify(*this);
  if (!v)
    if (Window* w = window()) w->dropHiddenFocus();
  invalidate();
}

bool Widget::visibleInTree() const {
  for (const Widget* w = this; w; w = w->parent_)
    if (!w->visible_) return false;
  return true;
}

void Widget::layoutAll() {
  layout();
  for (auto& c : children_) c->layoutAll();
}

void Widget::paint(Canvas& c) {
  if (!visible_) return;
  paintSelf(c);
  paintChildren(c);
  // Focus is only ever given by the keyboard or a screen reader, so having it is showing it.
  if (focused_) {
    const Rect ring = focusRing();
    c.strokeRRect(ring, ring.h * 0.5f, theme::accent, 2.0f);
  }
}

void Widget::paintChildren(Canvas& c) {
  for (auto& ch : children_) ch->paint(c);
}

Widget* Widget::hitTest(Point p, bool interactiveOnly) {
  if (!visible_ || !bounds.contains(p)) return nullptr;
  for (auto it = children_.rbegin(); it != children_.rend(); ++it)
    if (Widget* h = (*it)->hitTest(p, interactiveOnly)) return h;
  if (!interactiveOnly || interactive()) return this;
  return nullptr;
}

const wchar_t* Widget::cursor() const { return nullptr; }

void Widget::syncNative() {
  for (auto& c : children_) c->syncNative();
}

// -------------------------------------------------------------------- Page
void Page::layout() {
  contentH_ = doLayout(bounds, scrollY_);
  float maxScroll = std::max(0.0f, contentH_ - bounds.h);
  if (scrollY_ > maxScroll) {
    scrollY_ = maxScroll;
    contentH_ = doLayout(bounds, scrollY_);
  }
}

void Page::paint(Canvas& c) {
  if (!visible()) return;
  c.pushClip(bounds);
  paintSelf(c);
  paintChildren(c);
  // Thin scroll indicator when content overflows.
  float maxScroll = contentH_ - bounds.h;
  if (maxScroll > 1.0f) {
    float trackH = bounds.h - 8;
    float thumbH = std::max(30.0f, trackH * bounds.h / contentH_);
    float y = bounds.y + 4 + (trackH - thumbH) * (scrollY_ / maxScroll);
    c.fillRRect(Rect{bounds.right() - 7, y, 4, thumbH}, 2, Color::rgb(0xffffff, 0.18f));
  }
  c.popClip();
}

void Page::scrollTo(float y) {
  float maxScroll = std::max(0.0f, contentH_ - bounds.h);
  scrollY_ = std::clamp(y, 0.0f, maxScroll);
  layoutAll();
  syncNative();
  invalidate();
}

bool Page::onWheel(Point, float notches) {
  if (contentH_ <= bounds.h) return false;
  scrollTo(scrollY_ - notches * 60.0f);
  return true;
}

}  // namespace ed::ui
