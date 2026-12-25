// SPDX-License-Identifier: GPL-3.0-only
// Reusable controls; their colours are the tokens of theme.h.
#pragma once
#include <deque>
#include <optional>
#include <string>

#include "ed/ui/icons.h"
#include "ed/ui/widget.h"

namespace ed::ui {

using Callback = std::function<void()>;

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
  explicit Button(std::wstring t, ButtonKind k = ButtonKind::Default) : text(std::move(t)), kind(k) {}
  std::wstring text;
  ButtonKind kind;
  Callback onClicked;
  std::optional<Icon> icon;  // drawn before the text, or alone when there is none
  float iconSize = 15.0f, iconStroke = 1.7f, iconGap = 7.0f;
  float outline = 1.0f;  // counted in the preferred width on each side; 0 for a filled button drawn without one
  std::optional<Color> color;  // of the text and the icon, instead of the kind's
  std::optional<Color> line;   // of the outline, likewise
  // 0 = the usual size.
  float fontSize = 0, height = 0, paddingX = 0;
  float textSize() const { return fontSize > 0 ? fontSize : 12.5f; }
  float preferredWidth() const;
  float preferredHeight() const { return height > 0 ? height : 30.0f; }
  std::wstring name() const override { return accessibleName.empty() ? text : accessibleName; }
  void paintSelf(Canvas& c) override;
  bool interactive() const override { return enabled; }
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
  Role role() const override { return Role::Switch; }
  bool toggledOn() const override { return value; }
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

// ---- Dropdown select, 28 high.
class Dropdown : public Widget {
 public:
  std::vector<std::wstring> items;
  int selected = 0;
  bool dim = false;       // greyed (device offline) look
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

// ---- Progress ring (e.g. pairing code countdown). fraction 0..1 of the ring that is filled.
class ProgressRing : public Widget {
 public:
  float fraction = 0.85f;
  float stroke = 2.5f;  // in 36ths of the size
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
  Callback onEscape;
  float radius = theme::controlRadius;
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
