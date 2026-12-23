// SPDX-License-Identifier: GPL-3.0-only
#include "pair_dialog.h"

#include <cmath>

#include "ed/ui/cosmos.h"

namespace ed::host {

using namespace ed::ui;

namespace {
constexpr float kWidth = 420.0f, kHeight = 228.0f;
constexpr float kBoxW = 46.0f, kBoxH = 58.0f, kBoxGap = 8.0f, kGroupGap = 14.0f;  // 3 + 3
constexpr std::size_t kDigits = 6;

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
  cancel_ = add<Button>(L"取消");
  cancel_->height = 32;
  cancel_->paddingX = 20;
  cancel_->onClicked = [this] { vm_.closePairDialog(); };  // the window closes the overlay
  layout();
}

void PairDialog::sync(const PairDialogState& state) {
  if (state.serial == serial_) return;
  serial_ = state.serial;
  digits_ = state.digits;
}

Rect PairDialog::card() const {
  const Size size = win_.logicalSize();
  return {std::round((size.w - kWidth) * 0.5f), std::round((size.h - kHeight) * 0.5f), kWidth, kHeight};
}

void PairDialog::layout() {
  const Size size = win_.logicalSize();
  bounds = {0, 0, size.w, size.h};
  const Rect k = card().inset(1);
  const float w = cancel_->preferredWidth();
  cancel_->bounds = {k.right() - 20 - w, k.bottom() - 18 - cancel_->preferredHeight(), w, cancel_->preferredHeight()};
}

void PairDialog::paintSelf(Canvas& c) {
  const PairDialogState state = vm_.pairDialog();
  sync(state);
  cosmos::drawShade(c, bounds);
  const Rect outer = card(), k = outer.inset(1);
  cosmos::drawDialog(c, outer);

  TextStyle title = cosmos::cut(cosmos::ts(16, theme::text, true));
  title.h = HAlign::Center;
  const float room = k.w - 40;
  // A long name gives way, the sentence stays whole.
  const std::wstring heading =
      state.name.empty() ? std::wstring(L"输入屏幕上显示的 6 位数字")
                         : cosmos::fitName(L"输入“", state.name, L"”上显示的 6 位数字", title, room);
  c.text(heading, Rect{k.x + 20, k.y + 22, room, 22}, title);

  float x = k.x + 44;
  TextStyle digit = cosmos::ts(27, state.busy ? theme::muted : theme::text);
  digit.semibold = true;
  digit.h = HAlign::Center;
  for (std::size_t i = 0; i < kDigits; ++i, x += kBoxW + kBoxGap) {
    if (i == kDigits / 2) x += kGroupGap;
    const Rect box{x, k.y + 66, kBoxW, kBoxH};
    const bool active = !state.busy && i == digits_.size();
    c.fillRRect(box, 14, active ? theme::accent.withAlpha(0.07f) : theme::buttonFill);
    c.strokeRRect(box, 14, active ? theme::accent : Color::rgb(0xffffff, 0.16f), active ? 2.0f : 1.0f);
    if (i < digits_.size())
      c.text(digits_.substr(i, 1), box, digit);
    else if (active)
      c.fillRect(Rect{box.cx() - 0.75f, box.cy() - 13, 1.5f, 26}, theme::accent);
  }

  TextStyle status = cosmos::wrapped(12.5f, !state.error.empty() ? theme::danger : theme::muted, 18.0f);
  status.h = HAlign::Center;
  c.text(state.busy ? std::wstring(L"正在配对…") : state.error, Rect{k.x + 20, k.y + 136, room, 36}, status);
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

}  // namespace ed::host
