// SPDX-License-Identifier: GPL-3.0-only
// Reusable controls of the v3 (compact Fluent Light) look.
#pragma once
#include <deque>
#include <optional>
#include <string>

#include "ed/ui/icons.h"
#include "ed/ui/widget.h"

namespace ed::ui {

using Callback = std::function<void()>;

// ---- Card: white rounded surface with border and soft shadow. Children placed by the owner.
class Card : public Widget {
 public:
  bool clipChildren = false;
  float radius = theme::cardRadius;
  Color fill = theme::surface;
  bool shadowOn = true;
  void paintSelf(Canvas& c) override;
  void paintChildren(Canvas& c) override;
};

// ---- Label
class Label : public Widget {
 public:
  Label() = default;
  Label(std::wstring t, TextStyle st) : text(std::move(t)), style(st) {}
  std::wstring text;
  TextStyle style;
  void paintSelf(Canvas& c) override { c.text(text, bounds, style); }
  float preferredWidth() const { return measureText(text, style).w; }
};

// ---- Inline runs (baseline aligned), vertically centred in bounds.
class RunsLabel : public Widget {
 public:
  std::vector<Run> runs;
  void paintSelf(Canvas& c) override { c.runsMiddle(runs, bounds.x, bounds.cy()); }
};

// ---- Button
enum class ButtonKind { Default, Primary, Ghost, Danger };
class Button : public Widget {
 public:
  Button(std::wstring t, ButtonKind k = ButtonKind::Default, bool smallSize = false)
      : text(std::move(t)), kind(k), small_(smallSize) {}
  std::wstring text;
  ButtonKind kind;
  bool small_;
  Callback onClicked;
  std::optional<Icon> icon;  // drawn before the text
  // 0 = the size of the kind (small or not).
  float fontSize = 0, height = 0, paddingX = 0;
  float textSize() const { return fontSize > 0 ? fontSize : small_ ? 12.0f : 12.5f; }
  float preferredWidth() const;
  float preferredHeight() const { return height > 0 ? height : small_ ? 28.0f : 30.0f; }
  void paintSelf(Canvas& c) override;
  bool interactive() const override { return enabled; }
  const wchar_t* cursor() const override;
  void onClick() override {
    if (onClicked) onClicked();
  }
};

// ---- Text link (accent coloured; optional chevron / underline on hover)
class TextLink : public Widget {
 public:
  explicit TextLink(std::wstring t, float size = 12.5f, bool chevron = false)
      : text(std::move(t)), size(size), chevron(chevron) {}
  std::wstring text;
  float size;
  bool chevron;
  bool chevronDown = true;
  bool bold = false;
  Callback onClicked;
  float preferredWidth() const;
  void paintSelf(Canvas& c) override;
  bool interactive() const override { return true; }
  const wchar_t* cursor() const override;
  void onClick() override {
    if (onClicked) onClicked();
  }
};

// ---- Toggle switch 36x20
class Toggle : public Widget {
 public:
  static constexpr float kWidth = 36.0f, kHeight = 20.0f;
  bool value = false;
  std::function<void(bool)> onChanged;
  void paintSelf(Canvas& c) override;
  bool interactive() const override { return enabled; }
  const wchar_t* cursor() const override;
  void onClick() override;
};

// ---- Slider with a caption at each end. The owner shows the value (valueText()).
class Slider : public Widget {
 public:
  float minValue = 2, maxValue = 20, step = 0.5f, value = 8;
  std::wstring unit = L"Mbps";
  std::wstring captionLeft, captionRight;
  std::function<void(float)> onChanged;
  void setValue(float v);
  std::wstring valueText() const;
  void paintSelf(Canvas& c) override;
  bool interactive() const override { return enabled; }
  const wchar_t* cursor() const override;
  void onMouseDown(Point p) override { dragTo(p.x); }
  void onMouseMove(Point p) override {
    if (pressed()) dragTo(p.x);
  }

 private:
  Rect track() const;  // track rectangle (centre line of the row)
  void dragTo(float x);
};

// ---- Dropdown select. Height 30 (or 28 when `compact`).
class Dropdown : public Widget {
 public:
  std::vector<std::wstring> items;
  int selected = 0;
  bool dim = false;       // greyed (device offline) look
  bool compact = false;   // smaller font / height
  bool readOnly = false;  // shows value, no popup, no chevron
  bool ellipsis = false;  // trim long values/items with an ellipsis instead of overflowing
  float popupMinWidth = 0.0f;       // popup list is at least this wide (0 = anchor width, min 120)
  bool popupAlignRight = false;     // when the popup is wider than the control, align it to the right edge
  std::function<void(int)> onChanged;
  void setSelected(int i, bool notify);
  void paintSelf(Canvas& c) override;
  bool interactive() const override { return enabled; }
  const wchar_t* cursor() const override;
  void onClick() override;
};

// ---- Tag (small rounded text chip next to a device name)
class Tag : public Widget {
 public:
  explicit Tag(std::wstring t) : text(std::move(t)) {}
  std::wstring text;
  float preferredWidth() const;
  void paintSelf(Canvas& c) override;
};

// ---- Status pill
enum class PillKind { Ok, Idle };
class Pill : public Widget {
 public:
  Pill(std::wstring t, PillKind k) : text(std::move(t)), kind(k) {}
  std::wstring text;
  PillKind kind;
  float preferredWidth() const;
  void paintSelf(Canvas& c) override;
};

// ---- Sidebar navigation item
class NavItem : public Widget {
 public:
  NavItem(Icon icon, std::wstring t) : icon(icon), text(std::move(t)) {}
  Icon icon;
  std::wstring text;
  int badge = 0;  // 0 = none
  bool active = false;
  Callback onClicked;
  void paintSelf(Canvas& c) override;
  bool interactive() const override { return true; }
  const wchar_t* cursor() const override;
  void onClick() override {
    if (onClicked) onClicked();
  }
};

// ---- Progress ring (e.g. pairing code countdown). fraction 0..1 of the ring that is filled.
class ProgressRing : public Widget {
 public:
  float fraction = 0.85f;
  void paintSelf(Canvas& c) override;
};

// ---- Row of pairing code digit boxes, grouped 3 + 3 (66x84 boxes, 11 gap)
class CodeBoxes : public Widget {
 public:
  std::wstring digits = L"000000";
  static constexpr float boxW = 66, boxH = 84, gap = 11, groupGap = 15;  // groupGap: extra, after the third
  static float totalWidth(int n) { return n * boxW + (n - 1) * gap + (n > 3 ? groupGap : 0.0f); }
  void paintSelf(Canvas& c) override;
};

// ---- Single-line text field. Uses a native EDIT child when the window is interactive.
class TextField : public Widget {
 public:
  TextField();
  ~TextField() override;
  std::wstring placeholder;
  std::wstring text() const;
  void setText(const std::wstring& t);
  HWND nativeHandle() const;  // the EDIT, once it exists
  Callback onSubmit;  // Enter pressed in the field
  void paintSelf(Canvas& c) override;
  bool interactive() const override { return true; }
  const wchar_t* cursor() const override;
  void syncNative() override;
  void onVisibilityChanged() override { syncNative(); }
  void onClick() override;

 private:
  struct Native;
  std::unique_ptr<Native> native_;
  std::wstring text_;
};

}  // namespace ed::ui
