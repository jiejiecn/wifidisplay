// SPDX-License-Identifier: GPL-3.0-only
// What the windows of both applications share of "星轨" beyond the tokens of theme.h (docs/mockups v6 and v7): the
// backdrop and the illustrations, the column beside them, dialogs and a few small widgets.
#pragma once
#include <string>

#include "ed/ui/widgets.h"

namespace ed::ui::cosmos {

// Colours the tokens have no name for.
inline constexpr Color hint = Color::rgb(0xaab6d1);
inline constexpr Color lit = Color::rgb(0x54f4d4);
inline constexpr Color note = Color::rgb(0x8793ab);
inline constexpr Color code = Color::rgb(0x87ffe6);
inline constexpr Color glyph = Color::rgb(0xc3cbd9);

// ---- text
TextStyle ts(float size, Color color, bool bold = false, bool mono = false);
TextStyle cut(TextStyle s);  // trimmed with an ellipsis
// Left aligned text that wraps.
TextStyle wrapped(float size, Color color, float lineHeight, bool bold = false);
float textWidth(const std::wstring& text, const TextStyle& st);  // whole px
float textHeight(const std::wstring& text, const TextStyle& st, float width);
// prefix + name + suffix, the name giving way so that the sentence stays whole.
std::wstring fitName(const std::wstring& prefix, std::wstring name, const std::wstring& suffix, const TextStyle& st,
                     float width);

// ---- the window
// The gradient behind everything.
void drawBackdrop(Canvas& c, Size window);

// An illustration (RCDATA of the exe), placed by its size and centre in the 896x560 window.
struct Art {
  int resource;
  float width, height, centreX, centreY;
};
inline constexpr Art kOrbit{101, 484, 500, 231, 289};  // res/orbit.png
// The radar of 添加屏幕 in three layers (host-windows/res/radar*.png): base, sweep (turns about the centre), top.
inline constexpr Art kRadar{102, 432, 432, 241, 308};
inline constexpr Art kRadarSweep{103, 432, 432, 241, 308};
inline constexpr Art kRadarTop{104, 432, 432, 241, 308};
// In a window below 896x560 the illustration is smaller and further left: where the point (x, y) of the full window
// goes, and by what factor sizes shrink.
struct ArtPlace {
  float x, y, scale;
};
ArtPlace artPlace(Size window, float x, float y);
// Turned clockwise about its centre by `degrees`. Nothing when the exe has no such resource.
void drawArt(Canvas& c, Size window, const Art& art, float degrees = 0);

// The column beside the illustration, x 495..850 of the 896x560 window, for a view filling the window below the title
// bar. In a narrower one it keeps its width and moves left, over the space of the illustration.
inline constexpr float kColumnWidth = 355.0f;
inline constexpr float kRounding = 1.0f;  // a fractional scale (110 %) leaves the window a fraction short of its size
Rect column(const Rect& view);            // x and w; y and h are the view's
// A view lower than in the 896x560 window has less room above and below.
bool lowView(const Rect& view);

// ---- dialogs
// The shade behind a modal dialog, over the whole window.
void drawShade(Canvas& c, const Rect& window);
// The dialog itself (radius 22).
void drawDialog(Canvas& c, const Rect& card);
// The band of the buttons, from `top` to the bottom of `inner` (the card inside its border).
void drawDialogFooter(Canvas& c, const Rect& inner, float top);

// ---- widgets
// Icon, title, optional note, and a control on the right (placed by the dialog).
class SettingsRow : public Widget {
 public:
  SettingsRow(Icon i, std::wstring t, std::wstring s, bool border)
      : icon(i), title(std::move(t)), sub(std::move(s)), topBorder(border) {}
  Icon icon;
  std::wstring title, sub;
  bool topBorder;
  void paintSelf(Canvas& c) override;
};

// Right aligned in `row`, as wide as the selected text, up to `maxWidth`.
void placeDropdown(Dropdown& d, const Rect& row, float maxWidth);

// The ✕ of a dialog.
class CloseButton : public Widget {
 public:
  Callback onClicked;
  void paintSelf(Canvas& c) override;
  bool interactive() const override { return true; }
  const wchar_t* cursor() const override;
  void onClick() override {
    if (onClicked) onClicked();
  }
};

// Dot and one line: connected (lit), in between (warning colour) or neither; or a hollow lit dot (online, can be
// connected to), from which a ring may spread.
class StatusLine : public Widget {
 public:
  std::wstring text;
  bool on = false;
  bool busy = false;
  bool hollow = false;
  float ringScale = 1.0f, ringOpacity = 0.0f;  // the ring, relative to the hollow dot; none while transparent
  // What the ring covers at its widest, for repainting only that.
  Rect ringArea() const { return {bounds.x - 9.5f, bounds.cy() - 12.5f, 26.0f, 26.0f}; }
  void paintSelf(Canvas& c) override;
};

// The top of the column: this device's name, its state and 设置.
class HeadBar : public Widget {
 public:
  HeadBar(Icon icon, Callback openSettings);
  void paintSelf(Canvas& c) override;
  void layout() override;
  Icon icon;
  Label* name;
  StatusLine* status;
  Button* settings;
};

}  // namespace ed::ui::cosmos
