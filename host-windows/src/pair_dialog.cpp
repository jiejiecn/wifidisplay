// SPDX-License-Identifier: GPL-3.0-only
#include "pair_dialog.h"

#include <cmath>

namespace ed::host {

using namespace ed::ui;

namespace {
constexpr float kWidth = 380.0f, kPad = 20.0f, kBtnH = 30.0f;
constexpr float kBoxW = 44.0f, kBoxH = 56.0f, kBoxGap = 8.0f;
constexpr std::size_t kDigits = 6;

TextStyle style(float size, Color color, bool bold = false) {
  TextStyle s;
  s.size = size;
  s.color = color;
  s.bold = bold;
  return s;
}

std::wstring clipboardText(HWND owner) {
  std::wstring text;
  if (!OpenClipboard(owner)) return text;
  if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
    if (const auto* chars = static_cast<const wchar_t*>(GlobalLock(data))) {
      text.assign(chars, wcsnlen(chars, GlobalSize(data) / sizeof(wchar_t)));
      GlobalUnlock(data);
    }
  }
  CloseClipboard();
  return text;
}
}  // namespace

PairDialog::PairDialog(Window& window, IHostViewModel& vm) : win_(window), vm_(vm) {
  const PairDialogState state = vm_.pairDialog();
  serial_ = state.serial;
  digits_ = state.digits;
  const Size size = window.logicalSize();
  bounds = {0, 0, size.w, size.h};
}

void PairDialog::sync(const PairDialogState& state) {
  if (state.serial == serial_) return;
  serial_ = state.serial;
  digits_ = state.digits;
}

PairDialog::Geometry PairDialog::geometry() const {
  Geometry g;
  const float h = 18 + 22 + 16 + kBoxH + 10 + 34 + 8 + kBtnH + 16;
  g.card = {std::round(bounds.cx() - kWidth * 0.5f), std::round(bounds.cy() - h * 0.5f), kWidth, h};
  g.titleY = g.card.y + 18;
  g.boxesY = g.titleY + 22 + 16;
  g.statusY = g.boxesY + kBoxH + 10;
  const float w = std::ceil(measureText(L"取消", style(12.5f, theme::text)).w) + 28;
  g.cancel = {g.card.right() - kPad - w, g.card.bottom() - 16 - kBtnH, w, kBtnH};
  return g;
}

void PairDialog::paintSelf(Canvas& c) {
  const Size size = win_.logicalSize();
  bounds = {0, 0, size.w, size.h};
  const PairDialogState state = vm_.pairDialog();
  sync(state);
  c.fillRect(bounds, Color::rgb(0x101828, 0.38f));
  const Geometry g = geometry();
  c.shadow(g.card, 12, 18, 48, Color::rgb(0x101828, 0.30f));
  c.fillRRect(g.card, 12, theme::surface);
  c.strokeRRect(g.card, 12, theme::border2);

  TextStyle title = style(15, theme::textStrong, true);
  title.ellipsis = true;
  title.h = HAlign::Center;
  const std::wstring who = state.name.empty() ? L"屏幕上" : L"“" + state.name + L"”上";
  std::wstring heading = L"输入" + who + L"显示的 6 位数字";
  // A long name gives way, the sentence stays whole.
  std::wstring name = state.name;
  while (!name.empty() && measureText(heading, title).w > kWidth - 2 * kPad) {
    name.pop_back();
    heading = L"输入“" + name + L"…”上显示的 6 位数字";
  }
  c.text(heading, Rect{g.card.x + kPad, g.titleY, kWidth - 2 * kPad, 22}, title);

  const float total = kDigits * kBoxW + (kDigits - 1) * kBoxGap;
  float x = std::round(g.card.cx() - total * 0.5f);
  TextStyle digit = style(24, state.busy ? theme::muted : theme::textStrong, true);
  digit.mono = true;
  digit.h = HAlign::Center;
  for (std::size_t i = 0; i < kDigits; ++i, x += kBoxW + kBoxGap) {
    const Rect box{x, g.boxesY, kBoxW, kBoxH};
    const bool active = !state.busy && i == digits_.size();
    c.fillRRect(box, 8, state.busy ? theme::surface2 : theme::surface);
    c.strokeRRect(box, 8, active ? theme::accent : theme::border2, active ? 2.0f : 1.0f);
    if (i < digits_.size())
      c.text(digits_.substr(i, 1), box, digit);
    else if (active)
      c.fillRect(Rect{box.cx() - 0.75f, box.cy() - 12, 1.5f, 24}, theme::accent);
  }

  TextStyle status = style(12, !state.error.empty() ? theme::danger : theme::muted);
  status.h = HAlign::Center;
  status.wrap = true;
  status.v = VAlign::Top;
  const std::wstring line = state.busy ? L"正在配对…" : state.error;
  c.text(line, Rect{g.card.x + kPad, g.statusY, kWidth - 2 * kPad, 34}, status);

  const Color bg = down_ && hover_ ? Color::rgb(0xe9edf2) : hover_ ? Color::rgb(0xf5f7fa) : theme::surface;
  c.fillRRect(g.cancel, theme::controlRadius, bg);
  c.strokeRRect(g.cancel, theme::controlRadius, hover_ ? Color::rgb(0x000000, 0.2f) : theme::border2);
  TextStyle button = style(12.5f, Color::rgb(0x22272e));
  button.h = HAlign::Center;
  c.text(L"取消", g.cancel, button);
}

void PairDialog::onMouseMove(Point p) {
  const bool over = geometry().cancel.contains(p);
  if (over != hover_) {
    hover_ = over;
    invalidate();
  }
}

void PairDialog::onMouseDown(Point p) {
  down_ = geometry().cancel.contains(p);
  invalidate();
}

void PairDialog::onMouseUp(Point p) {
  const bool clicked = down_ && geometry().cancel.contains(p);
  down_ = false;
  invalidate();
  if (clicked) vm_.closePairDialog();  // the window closes the overlay; no member access afterwards
}

void PairDialog::append(const std::wstring& text) {
  for (wchar_t ch : text) {
    if (ch >= L'０' && ch <= L'９') ch = static_cast<wchar_t>(ch - L'０' + L'0');  // full width
    if (ch >= L'0' && ch <= L'9' && digits_.size() < kDigits) digits_.push_back(ch);
  }
  invalidate();
  if (digits_.size() == kDigits) vm_.submitCode(digits_);
}

bool PairDialog::onKeyDown(unsigned vk) {
  if (vk == VK_ESCAPE) {
    vm_.closePairDialog();
    return true;
  }
  const PairDialogState state = vm_.pairDialog();
  sync(state);
  if (state.busy) return true;
  const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
  if ((ctrl && vk == 'V') || (shift && vk == VK_INSERT)) {
    const std::wstring text = clipboardText(win_.hwnd());
    // A pasted code replaces what was typed.
    if (text.find_first_of(L"0123456789０１２３４５６７８９") != std::wstring::npos) digits_.clear();
    append(text);
  } else if (vk == VK_BACK) {
    if (!digits_.empty()) digits_.pop_back();
    invalidate();
  } else if (!ctrl && !shift && vk >= '0' && vk <= '9') {
    append(std::wstring(1, static_cast<wchar_t>(vk)));
  } else if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
    append(std::wstring(1, static_cast<wchar_t>(L'0' + (vk - VK_NUMPAD0))));
  }
  return true;
}

const wchar_t* PairDialog::cursor() const { return hover_ ? IDC_HAND : nullptr; }

}  // namespace ed::host
