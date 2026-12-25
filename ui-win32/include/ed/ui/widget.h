// SPDX-License-Identifier: GPL-3.0-only
// Minimal retained widget tree. Coordinates are absolute window coordinates in logical (96 DPI) px.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "ed/ui/canvas.h"

namespace ed::ui {

class Window;

// What a screen reader is told a control that takes the keyboard is.
enum class Role { Button, Switch };

class Widget {
 public:
  Widget();
  virtual ~Widget();
  Widget(const Widget&) = delete;
  Widget& operator=(const Widget&) = delete;

  Rect bounds{};
  bool enabled = true;
  // Keyboard focus and UI Automation are opted into per control: a layer without such controls handles keys as ever.
  bool tabStop = false;
  std::wstring accessibleName, accessibleDescription;

  bool visible() const { return visible_; }
  void setVisible(bool v);
  bool visibleInTree() const;

  Widget* parent() const { return parent_; }
  const std::vector<std::unique_ptr<Widget>>& children() const { return children_; }
  template <class T, class... A>
  T* add(A&&... a) {
    auto p = std::make_unique<T>(std::forward<A>(a)...);
    T* raw = p.get();
    attach(std::move(p));
    return raw;
  }
  void attach(std::unique_ptr<Widget> child);

  Window* window() const;
  void setOwner(Window* w) { owner_ = w; }
  void invalidate();

  bool hovered() const { return hovered_; }
  bool pressed() const { return pressed_; }
  bool focused() const { return focused_; }
  // Never reused: what outlives a widget refers to it by this instead of by pointer.
  unsigned id() const { return id_; }

  virtual Role role() const { return Role::Button; }
  virtual std::wstring name() const { return accessibleName; }
  virtual bool toggledOn() const { return false; }
  // Space, Enter, or a screen reader's action.
  virtual void onActivate() { onClick(); }
  virtual void onFocusChanged(bool /*focused*/) {}
  // Called on every overlay when the window stops being the active one.
  virtual void onWindowDeactivated() {}
  // Where the ring of the keyboard focus is drawn (a pill or a circle).
  virtual Rect focusRing() const { return bounds.inset(-4); }

  // Lays out this widget's children (top-down; layoutAll() visits the subtree).
  virtual void layout() {}
  void layoutAll();
  virtual void paint(Canvas& c);
  virtual void paintSelf(Canvas&) {}
  virtual void paintChildren(Canvas& c);
  // Deepest visible widget under p (interactive ones only when interactiveOnly).
  virtual Widget* hitTest(Point p, bool interactiveOnly);
  virtual bool interactive() const { return false; }
  virtual const wchar_t* cursor() const;  // IDC_* resource, nullptr = arrow

  virtual void onMouseEnter() {}
  virtual void onMouseLeave() {}
  virtual void onMouseDown(Point) {}
  virtual void onMouseMove(Point) {}
  virtual void onMouseUp(Point) {}
  virtual void onClick() {}
  virtual bool onWheel(Point, float /*notches*/) { return false; }
  // Called on an overlay just before the window closes it.
  virtual void onDismissed() {}
  // True on an overlay that leaves the title bar buttons working.
  virtual bool titleBarUsable() const { return false; }
  // Only the window's top overlay gets keys (virtual key code); true when handled, Escape included.
  virtual bool onKeyDown(unsigned /*vk*/) { return false; }
  // Position/show/hide native child windows (EDIT) after layout or scroll.
  virtual void syncNative();
  virtual void onVisibilityChanged() {}

 private:
  friend class Window;
  Widget* parent_ = nullptr;
  Window* owner_ = nullptr;
  bool visible_ = true;
  bool hovered_ = false;
  bool pressed_ = false;
  bool focused_ = false;
  unsigned id_ = 0;
  std::vector<std::unique_ptr<Widget>> children_;
};

// A scrollable content page. Derived classes place their children in doLayout().
class Page : public Widget {
 public:
  void layout() override;
  void paint(Canvas& c) override;
  bool onWheel(Point p, float notches) override;
  void scrollTo(float y);
  float scrollY() const { return scrollY_; }
  float contentHeight() const { return contentH_; }

 protected:
  // Place children inside `area` (== bounds), shifted up by scrollY. Return total content height.
  virtual float doLayout(const Rect& area, float scrollY) = 0;

 private:
  float scrollY_ = 0.0f;
  float contentH_ = 0.0f;
};

}  // namespace ed::ui
