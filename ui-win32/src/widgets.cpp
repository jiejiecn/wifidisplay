// SPDX-License-Identifier: GPL-3.0-only
#include "ed/ui/widgets.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "ed/ui/window.h"

namespace ed::ui {

namespace {

TextStyle ts(float size, Color color, bool bold = false, bool mono = false) {
  TextStyle s;
  s.size = size;
  s.color = color;
  s.bold = bold;
  s.mono = mono;
  return s;
}

const wchar_t* handCursor() { return IDC_HAND; }

// ------------------------------------------------------------ dropdown popup
class DropdownPopup : public Widget {
 public:
  DropdownPopup(Window* w, Dropdown* src, Rect anchor) : src_(src), anchor_(anchor) {
    setOwner(w);
    Size sz = w->logicalSize();
    bounds = {0, 0, sz.w, sz.h};
    float h = static_cast<float>(src->items.size()) * kItemH + 8.0f;
    // Below the control; above it when there is no room; in any case inside the window.
    float y = anchor.bottom() + 4.0f;
    if (y + h > sz.h - 4.0f) {
      y = anchor.y - 4.0f - h;
      if (y < 4.0f) y = std::max(4.0f, sz.h - 4.0f - h);
    }
    float lw = std::max({anchor.w, 120.0f, src->popupMinWidth});
    float lx = (src->popupAlignRight && lw > anchor.w) ? anchor.right() - lw : anchor.x;
    lx = std::max(4.0f, std::min(lx, sz.w - 4.0f - lw));
    list_ = {lx, y, lw, h};
    hoverIdx_ = src->selected;
  }
  bool interactive() const override { return true; }
  Widget* hitTest(Point p, bool) override { return bounds.contains(p) ? this : nullptr; }

  void paintSelf(Canvas& c) override {
    c.shadow(list_, 8, 6, 18, Color::rgb(0x101828, 0.14f));
    c.fillRRect(list_, 8, theme::surface);
    c.strokeRRect(list_, 8, theme::border2);
    for (size_t i = 0; i < src_->items.size(); ++i) {
      Rect r = itemRect(static_cast<int>(i));
      bool sel = static_cast<int>(i) == src_->selected;
      if (static_cast<int>(i) == hoverIdx_) c.fillRRect(r, 5, theme::accentSoft);
      if (sel) c.fillRRect(Rect{r.x, r.y + 9, 3, r.h - 18}, 1.5f, theme::accent);
      TextStyle st = ts(13, sel ? theme::accent2 : Color::rgb(0x1e232a), sel);
      st.ellipsis = src_->ellipsis;
      c.text(src_->items[i], r.inset(0, 0, 8, 0).inset(12, 0, 0, 0), st);
    }
  }
  void onMouseMove(Point p) override { hoverIdx_ = indexAt(p); invalidate(); }
  void onMouseUp(Point p) override {
    int idx = indexAt(p);
    Window* w = window();
    if (idx >= 0) {
      src_->setSelected(idx, true);
      if (w) w->closeOverlay(this);  // the change may have closed the layers already
    } else if (!list_.contains(p) && w) {
      w->closeOverlay(this);
    }
  }
  const wchar_t* cursor() const override { return handCursor(); }

 private:
  static constexpr float kItemH = 32.0f;
  Rect itemRect(int i) const { return {list_.x + 4, list_.y + 4 + i * kItemH, list_.w - 8, kItemH}; }
  int indexAt(Point p) const {
    for (size_t i = 0; i < src_->items.size(); ++i)
      if (itemRect(static_cast<int>(i)).contains(p)) return static_cast<int>(i);
    return -1;
  }
  Dropdown* src_;
  Rect anchor_;
  Rect list_;
  int hoverIdx_ = -1;
};

std::wstring formatNumber(float v) {
  wchar_t buf[32];
  if (std::fabs(v - std::round(v)) < 0.001f)
    std::swprintf(buf, 32, L"%d", static_cast<int>(std::lround(v)));
  else
    std::swprintf(buf, 32, L"%.1f", static_cast<double>(v));
  return buf;
}

}  // namespace

// --------------------------------------------------------------------- Card
void Card::paintSelf(Canvas& c) {
  if (shadowOn) {
    c.shadow(bounds, radius, 1, 2, Color::rgb(0x101828, 0.04f));
    c.shadow(bounds, radius, 6, 18, Color::rgb(0x101828, 0.04f));
  }
  c.fillRRect(bounds, radius, fill);
  c.strokeRRect(bounds, radius, theme::border);
}

void Card::paintChildren(Canvas& c) {
  if (clipChildren) c.pushClipRRect(bounds, radius);
  Widget::paintChildren(c);
  if (clipChildren) c.popClip();
}

// ------------------------------------------------------------------- Button
namespace {
constexpr float kButtonIcon = 15.0f, kButtonIconGap = 7.0f;
}  // namespace

float Button::preferredWidth() const {
  TextStyle st = ts(textSize(), theme::text, kind == ButtonKind::Primary);
  const float pad = paddingX > 0 ? paddingX : small_ ? 11.0f : 13.0f;
  return std::ceil(measureText(text, st).w) + 2.0f * pad + 2.0f + (icon ? kButtonIcon + kButtonIconGap : 0.0f);
}

const wchar_t* Button::cursor() const { return handCursor(); }

void Button::paintSelf(Canvas& c) {
  bool hov = hovered(), pr = pressed();
  Color bg = theme::surface, border = theme::border2, fg = Color::rgb(0x22272e);
  float alpha = enabled ? 1.0f : 0.5f;
  switch (kind) {
    case ButtonKind::Default:
      c.shadow(bounds, 6, 1, 2, Color::rgb(0x000000, 0.04f));
      bg = pr ? Color::rgb(0xe9edf2) : hov ? Color::rgb(0xf5f7fa) : theme::surface;
      border = hov ? Color::rgb(0x000000, 0.2f) : theme::border2;
      break;
    case ButtonKind::Primary:
      c.shadow(bounds, 6, 2, 6, theme::accent.withAlpha(0.25f));
      bg = pr ? Color::rgb(0x0c4f8a) : hov ? theme::accent2 : theme::accent;
      border = bg;
      fg = theme::white;
      break;
    case ButtonKind::Ghost:
      bg = pr ? Color::rgb(0xd5e6f6) : hov ? theme::accentSoft : Color::rgb(0xffffff, 0.0f);
      border = Color::rgb(0xffffff, 0.0f);
      fg = theme::accent;
      break;
    case ButtonKind::Danger:
      bg = pr ? Color::rgb(0xfbe3e0) : hov ? Color::rgb(0xfdf3f2) : theme::surface;
      border = theme::danger.withAlpha(0.25f);
      fg = theme::danger;
      break;
  }
  c.fillRRect(bounds, theme::controlRadius, bg.scaledAlpha(alpha));
  if (border.a > 0.0f) c.strokeRRect(bounds, theme::controlRadius, border.scaledAlpha(alpha));
  TextStyle st = ts(textSize(), fg.scaledAlpha(alpha), kind == ButtonKind::Primary);
  if (!icon) {
    st.h = HAlign::Center;
    c.text(text, bounds, st);
    return;
  }
  const float tw = std::ceil(measureText(text, st).w);
  const float x = std::round(bounds.cx() - (kButtonIcon + kButtonIconGap + tw) * 0.5f);
  drawIcon(c, *icon, {x, bounds.cy() - kButtonIcon * 0.5f}, kButtonIcon, st.color);
  c.text(text, Rect{x + kButtonIcon + kButtonIconGap, bounds.y, tw + 2, bounds.h}, st);
}

// ----------------------------------------------------------------- TextLink
float TextLink::preferredWidth() const {
  TextStyle st = ts(size, theme::accent, bold);
  return std::ceil(measureText(text, st).w) + (chevron ? 14.0f : 0.0f);
}

const wchar_t* TextLink::cursor() const { return handCursor(); }

void TextLink::paintSelf(Canvas& c) {
  TextStyle st = ts(size, hovered() ? theme::accent2 : theme::accent, bold);
  c.text(text, bounds, st);
  float tw = std::ceil(measureText(text, st).w);
  if (hovered()) {
    float y = std::round(bounds.cy() + size * 0.62f) + 0.5f;
    c.line({bounds.x, y}, {bounds.x + tw, y}, st.color, 1.0f);
  }
  if (chevron) drawChevron(c, {bounds.x + tw + 8.0f, bounds.cy() + 0.5f}, chevronDown, st.color, 3.6f, 1.4f);
}

// ------------------------------------------------------------------- Toggle
const wchar_t* Toggle::cursor() const { return handCursor(); }

void Toggle::onClick() {
  value = !value;
  if (onChanged) onChanged(value);
  invalidate();
}

void Toggle::paintSelf(Canvas& c) {
  Rect r{bounds.x, bounds.y, kWidth, kHeight};
  const float onX = r.x + kWidth - 17.0f, offX = r.x + 3.0f;  // left edge of the 14 px knob
  if (!enabled) {
    c.fillRRect(r, 11, value ? theme::accent.withAlpha(0.35f) : Color::rgb(0xe6e9ee));
    c.strokeRRect(r, 11, Color::rgb(0x000000, 0.08f));
    c.fillEllipse({(value ? onX : offX) + 7.0f, r.y + 10.0f}, 7.0f, 7.0f, Color::rgb(0xf8f9fb));
    return;
  }
  if (value) {
    c.fillRRect(r, 11, hovered() ? theme::accent2 : theme::accent);
  } else {
    c.fillRRect(r, 11, hovered() ? Color::rgb(0xbfc5ce) : Color::rgb(0xc9ced6));
    c.strokeRRect(r, 11, Color::rgb(0x000000, 0.08f));
  }
  float kx = value ? onX : offX;
  c.fillEllipse({kx + 7.0f, r.y + 10.0f + 0.5f}, 7.5f, 7.5f, Color::rgb(0x000000, 0.10f));
  c.fillEllipse({kx + 7.0f, r.y + 10.0f}, 7.0f, 7.0f, theme::white);
}

// ------------------------------------------------------------------- Slider
const wchar_t* Slider::cursor() const { return handCursor(); }

namespace {
constexpr float kCaptionGap = 9.0f;
float captionWidth(const std::wstring& t) { return t.empty() ? 0.0f : std::ceil(measureText(t, ts(11, theme::dim)).w); }
}  // namespace

Rect Slider::track() const {
  const float l = captionLeft.empty() ? 0.0f : captionWidth(captionLeft) + kCaptionGap;
  const float r = captionRight.empty() ? 0.0f : captionWidth(captionRight) + kCaptionGap;
  return {bounds.x + l, bounds.cy(), bounds.w - l - r, 0.0f};
}

std::wstring Slider::valueText() const { return formatNumber(value) + L" " + unit; }

void Slider::setValue(float v) {
  v = std::clamp(v, minValue, maxValue);
  if (step > 0) v = minValue + std::round((v - minValue) / step) * step;
  v = std::clamp(v, minValue, maxValue);
  if (v == value) return;
  value = v;
  if (onChanged) onChanged(value);
  invalidate();
}

void Slider::dragTo(float x) {
  Rect t = track();
  const float r = 8.0f;
  float f = (x - (t.x + r)) / std::max(1.0f, t.w - 2 * r);
  f = std::clamp(f, 0.0f, 1.0f);
  setValue(minValue + f * (maxValue - minValue));
}

void Slider::paintSelf(Canvas& c) {
  Rect t = track();
  const float r = 8.0f;
  float frac = (value - minValue) / (maxValue - minValue);
  float cx = t.x + r + (t.w - 2 * r) * frac;
  float cy = t.y;
  c.fillRRect(Rect{t.x, cy - 1.5f, t.w, 3.0f}, 1.5f, Color::rgb(0xcdd2d8));
  c.fillRRect(Rect{t.x, cy - 1.5f, cx - t.x, 3.0f}, 1.5f, theme::accent);
  c.fillEllipse({cx, cy + 0.5f}, 7.5f, 7.5f, Color::rgb(0x000000, 0.10f));
  c.fillEllipse({cx, cy}, 7.0f, 7.0f, theme::accent);
  if (hovered() || pressed()) c.fillEllipse({cx, cy}, 3.0f, 3.0f, theme::white);

  TextStyle cs = ts(11, theme::dim);
  c.text(captionLeft, Rect{bounds.x, bounds.y, captionWidth(captionLeft) + 2, bounds.h}, cs);
  const float rw = captionWidth(captionRight);
  c.text(captionRight, Rect{bounds.right() - rw, bounds.y, rw + 2, bounds.h}, cs);
}

// ----------------------------------------------------------------- Dropdown
const wchar_t* Dropdown::cursor() const { return readOnly ? nullptr : handCursor(); }

void Dropdown::setSelected(int i, bool notify) {
  if (i < 0 || i >= static_cast<int>(items.size())) return;
  bool changed = i != selected;
  selected = i;
  if (changed && notify && onChanged) onChanged(i);
  invalidate();
}

void Dropdown::onClick() {
  if (readOnly || items.empty()) return;
  Window* w = window();
  if (w) w->pushOverlay(std::make_unique<DropdownPopup>(w, this, bounds));
}

void Dropdown::paintSelf(Canvas& c) {
  Color bg = (dim || readOnly) ? theme::surface2 : theme::surface3;
  if (compact) bg = theme::surface;
  if (!enabled) bg = theme::surface2;
  c.fillRRect(bounds, theme::controlRadius, bg);
  Color border = (hovered() && !readOnly) ? Color::rgb(0x000000, 0.24f) : theme::border2;
  c.strokeRRect(bounds, theme::controlRadius, border);
  Color fg = (dim || readOnly) ? theme::muted : Color::rgb(0x1e232a);
  if (!enabled) fg = theme::dim;
  TextStyle st = ts(compact ? 12.0f : 12.5f, fg);
  st.ellipsis = ellipsis;
  std::wstring label = (selected >= 0 && selected < static_cast<int>(items.size())) ? items[selected] : L"";
  c.text(label, Rect{bounds.x + 10.0f, bounds.y, bounds.w - 10.0f - (readOnly ? 10.0f : 28.0f), bounds.h}, st);
  if (!readOnly) drawChevron(c, {bounds.right() - 14.0f, bounds.cy() + 0.5f}, true,
                             enabled ? Color::rgb(0x6b7480) : theme::dim, 3.6f, 1.4f);
}

// ---------------------------------------------------------------------- Tag
float Tag::preferredWidth() const { return std::ceil(measureText(text, ts(10.5f, theme::muted)).w) + 14.0f + 2.0f; }

void Tag::paintSelf(Canvas& c) {
  c.fillRRect(bounds, 8.5f, theme::surface3);
  c.strokeRRect(bounds, 8.5f, theme::border2);
  TextStyle st = ts(10.5f, theme::muted);
  st.h = HAlign::Center;
  c.text(text, bounds, st);
}

// --------------------------------------------------------------------- Pill
float Pill::preferredWidth() const { return std::ceil(measureText(text, ts(11.5f, theme::muted)).w) + 8 + 7 + 6 + 10 + 2; }

void Pill::paintSelf(Canvas& c) {
  bool ok = kind == PillKind::Ok;
  Color bg = ok ? theme::okSoft : Color::rgb(0xf1f3f6);
  Color bd = ok ? theme::okLine : theme::border;
  Color fg = ok ? theme::ok : Color::rgb(0x5c6470);
  Color dot = ok ? theme::dotGreen : Color::rgb(0x9aa2ad);
  c.fillRRect(bounds, 11.0f, bg);
  c.strokeRRect(bounds, 11.0f, bd);
  c.fillEllipse({bounds.x + 1 + 8 + 3.5f, bounds.cy()}, 3.5f, 3.5f, dot);
  c.text(text, Rect{bounds.x + 1 + 8 + 7 + 6, bounds.y, bounds.w, bounds.h}, ts(11.5f, fg));
}

// ------------------------------------------------------------------ NavItem
const wchar_t* NavItem::cursor() const { return handCursor(); }

void NavItem::paintSelf(Canvas& c) {
  Color fg = active ? theme::accent2 : Color::rgb(0x3a424d);
  if (active) {
    c.fillRRect(bounds, 6, theme::accentSoft);
    c.fillRRect(Rect{bounds.x, bounds.y + 8, 3, bounds.h - 16}, 2, theme::accent);
  } else if (pressed()) {
    c.fillRRect(bounds, 6, Color::rgb(0x000000, 0.07f));
  } else if (hovered()) {
    c.fillRRect(bounds, 6, Color::rgb(0x000000, 0.04f));
  }
  drawIcon(c, icon, {bounds.x + 9, bounds.cy() - 8.0f}, 16.0f, fg.scaledAlpha(0.75f));
  c.text(text, Rect{bounds.x + 33, bounds.y, bounds.w - 33, bounds.h}, ts(13, fg, active));
  if (badge > 0) {
    std::wstring b = std::to_wstring(badge);
    TextStyle bs = ts(11, theme::accent, false, true);
    float tw = std::ceil(measureText(b, bs).w);
    float w = tw + 14 + 2, h = 18;
    Rect r{bounds.right() - 9 - w, bounds.cy() - h * 0.5f, w, h};
    c.fillRRect(r, 9, theme::white);
    c.strokeRRect(r, 9, theme::accentLine);
    bs.h = HAlign::Center;
    c.text(b, r, bs);
  }
}

// ------------------------------------------------------------- ProgressRing
void ProgressRing::paintSelf(Canvas& c) {
  float size = std::min(bounds.w, bounds.h);
  float s = size / 36.0f;
  Point ctr{bounds.x + size * 0.5f, bounds.y + size * 0.5f};
  float r = 15.0f * s, w = 2.5f * s;
  c.strokeEllipse(ctr, r, r, Color::rgb(0xe4e9f0), w);
  float f = std::clamp(fraction, 0.0f, 1.0f);
  if (f >= 0.999f) {
    c.strokeEllipse(ctr, r, r, theme::accent, w);
  } else if (f > 0.0f) {
    const float pi = 3.14159265f;
    float a = f * 2.0f * pi - pi * 0.5f;
    Point end{ctr.x + r * std::cos(a), ctr.y + r * std::sin(a)};
    c.strokePath(
        [&](ID2D1GeometrySink* sink) {
          sink->BeginFigure(D2D1::Point2F(ctr.x, ctr.y - r), D2D1_FIGURE_BEGIN_HOLLOW);
          D2D1_ARC_SEGMENT arc{};
          arc.point = D2D1::Point2F(end.x, end.y);
          arc.size = D2D1::SizeF(r, r);
          arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
          arc.arcSize = f > 0.5f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
          sink->AddArc(arc);
          sink->EndFigure(D2D1_FIGURE_END_OPEN);
        },
        theme::accent, w);
  }
}

// ---------------------------------------------------------------- CodeBoxes
void CodeBoxes::paintSelf(Canvas& c) {
  int n = static_cast<int>(digits.size());
  for (int i = 0; i < n; ++i) {
    Rect r{bounds.x + i * (boxW + gap) + (i >= 3 ? groupGap : 0.0f), bounds.y, boxW, boxH};
    c.shadow(r, 11, 1, 2, Color::rgb(0x101828, 0.05f));
    c.shadow(r, 11, 8, 18, Color::rgb(0x101828, 0.06f));
    c.fillRRect(r, 11, theme::surface3);
    c.strokeRRect(r, 11, theme::border2);
    TextStyle st = ts(40, theme::textStrong, true, true);
    st.h = HAlign::Center;
    c.text(std::wstring(1, digits[static_cast<size_t>(i)]), r, st);
  }
}

// ---------------------------------------------------------------- TextField
struct TextField::Native {
  HWND edit = nullptr;
  HFONT font = nullptr;
  float fontScale = 0;
  WNDPROC original = nullptr;
  TextField* owner = nullptr;

  // Single-line EDIT controls beep on Enter and give it to nobody else.
  static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<Native*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!self || !self->original) return DefWindowProcW(h, m, w, l);
    if (m == WM_CHAR && w == VK_RETURN) return 0;
    if (m == WM_KEYDOWN && w == VK_RETURN) {
      if (self->owner->onSubmit) self->owner->onSubmit();
      return 0;
    }
    return CallWindowProcW(self->original, h, m, w, l);
  }
};

TextField::TextField() : native_(std::make_unique<Native>()) {}

TextField::~TextField() {
  if (native_->edit) DestroyWindow(native_->edit);
  if (native_->font) DeleteObject(native_->font);
}

std::wstring TextField::text() const {
  if (native_->edit) {
    int n = GetWindowTextLengthW(native_->edit);
    std::wstring s(static_cast<size_t>(n) + 1, L'\0');
    GetWindowTextW(native_->edit, s.data(), n + 1);
    s.resize(static_cast<size_t>(n));
    return s;
  }
  return text_;
}

void TextField::setText(const std::wstring& t) {
  text_ = t;
  if (native_->edit) SetWindowTextW(native_->edit, t.c_str());
  invalidate();
}

HWND TextField::nativeHandle() const { return native_->edit; }

const wchar_t* TextField::cursor() const { return IDC_IBEAM; }

void TextField::onClick() {
  if (native_->edit) SetFocus(native_->edit);
}

void TextField::syncNative() {
  Window* w = window();
  HWND parentWnd = w ? w->hwnd() : nullptr;
  if (!parentWnd) return;
  float s = w->dpiScale();
  bool show = visibleInTree() && w->inTopLayer(*this);
  if (show) {
    // Hide when scrolled out of the page viewport.
    for (Widget* p = parent(); p; p = p->parent())
      if (dynamic_cast<Page*>(p)) {
        const Rect& pb = p->bounds;
        show = bounds.y >= pb.y && bounds.bottom() <= pb.bottom();
        break;
      }
  }
  if (!native_->edit) {
    if (!show) return;
    native_->edit = CreateWindowExW(0, L"EDIT", text_.c_str(), WS_CHILD | ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 10, 10,
                                    parentWnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!native_->edit) return;
    native_->owner = this;
    SetWindowLongPtrW(native_->edit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(native_.get()));
    native_->original = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(native_->edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Native::proc)));
    SendMessageW(native_->edit, 0x1501 /*EM_SETCUEBANNER*/, TRUE, reinterpret_cast<LPARAM>(placeholder.c_str()));
  }
  if (native_->fontScale != s) {
    if (native_->font) DeleteObject(native_->font);
    native_->font = CreateFontW(-static_cast<int>(std::lround(13.0f * s)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                DEFAULT_PITCH | FF_DONTCARE, font::ui);
    native_->fontScale = s;
    SendMessageW(native_->edit, WM_SETFONT, reinterpret_cast<WPARAM>(native_->font), TRUE);
  }
  int lineH = static_cast<int>(std::lround(18.0f * s));
  int x = static_cast<int>(std::lround((bounds.x + 11.0f) * s));
  int y = static_cast<int>(std::lround((bounds.cy() - 9.0f) * s));
  int ww = static_cast<int>(std::lround((bounds.w - 22.0f) * s));
  SetWindowPos(native_->edit, nullptr, x, y, ww, lineH, SWP_NOZORDER | SWP_NOACTIVATE);
  ShowWindow(native_->edit, show ? SW_SHOWNA : SW_HIDE);
  if (!show && GetFocus() == native_->edit) SetFocus(parentWnd);
}

void TextField::paintSelf(Canvas& c) {
  c.fillRRect(bounds, theme::controlRadius, theme::surface);
  c.strokeRRect(bounds, theme::controlRadius, hovered() ? Color::rgb(0x000000, 0.24f) : theme::border2);
  if (!native_->edit) {
    std::wstring t = text_.empty() ? placeholder : text_;
    c.text(t, Rect{bounds.x + 11, bounds.y, bounds.w - 22, bounds.h},
           ts(13, text_.empty() ? theme::dim : Color::rgb(0x1e232a)));
  }
}

}  // namespace ed::ui
