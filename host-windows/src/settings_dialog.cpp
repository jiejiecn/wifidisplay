// SPDX-License-Identifier: GPL-3.0-only
#include "settings_dialog.h"

#include <windows.h>

#include <algorithm>
#include <cmath>

namespace ed::host {

using namespace ed::ui;
using cosmos::SettingsRow;
using cosmos::ts;
using cosmos::wrapped;

namespace {
constexpr float kHeight = 344.0f, kHeader = 44.0f;
constexpr float kLowGroup = 80.0f;  // 画面, between 启动 and 关于
constexpr const wchar_t* kAbout =
    L"通过局域网，把另一台设备变成这台电脑的扩展屏，像普通显示器一样使用。只传画面，不传声音，也不控制这台电脑。";
constexpr const wchar_t* kLowTitle = L"低延迟模式";
constexpr const wchar_t* kTipTitle = L"专门针对 Intel 显卡";
constexpr const wchar_t* kTipBody = L"使用 Intel 显卡编码时，画面延迟更低。用其他显卡或软件编码时不起作用。";

// The bubble of the mockup: 250 wide, 13 right of the 14 px glyph.
constexpr float kTipWidth = 250.0f, kTipGap = 13.0f, kTipTextWidth = kTipWidth - 30.0f;
constexpr float kTipEdge = 4.0f;  // kept from the window's edges
constexpr Color kTipFill = Color::rgb(0x1b2942);
constexpr Color kTipLine = Color::rgb(0xffffff, 0.24f);
constexpr Color kTipText = Color::rgb(0xb9c4da);

TextStyle tipBodyStyle() { return wrapped(12.0f, kTipText, 18.0f); }
}  // namespace

// The "!" after the name: a 22 px target around a 14 px glyph.
class SettingsDialog::InfoIcon : public Widget {
 public:
  explicit InfoIcon(SettingsDialog& d) : dialog_(d) {
    tabStop = true;
    accessibleName = std::wstring(kTipTitle) + L"。" + kTipBody;
  }
  bool interactive() const override { return true; }
  void onMouseEnter() override { dialog_.iconEntered(); }
  void onMouseLeave() override { dialog_.iconLeft(); }
  void onClick() override { dialog_.iconClicked(); }
  // A screen reader's action brings the focus along, so that moving on closes the bubble again.
  void onActivate() override {
    if (Window* w = window()) w->setKeyFocus(this);
    dialog_.iconFocus(true);
  }
  void onFocusChanged(bool focused) override { dialog_.iconFocus(focused); }
  Rect focusRing() const override { return bounds; }
  void paintSelf(Canvas& c) override {
    const bool hot = hovered() || dialog_.tipByPointer_;
    if (hot) c.fillEllipse({bounds.cx(), bounds.cy()}, 11, 11, cosmos::lit.withAlpha(0.12f));
    drawIcon(c, Icon::Warn, {bounds.x + 4, bounds.y + 4}, 14, hot ? cosmos::lit : cosmos::hint, 2.0f);
  }

 private:
  SettingsDialog& dialog_;
};

// Drawn over the dialog; the pointer goes through it.
class SettingsDialog::Tip : public Widget {
 public:
  float arrowY = 0;
  Widget* hitTest(Point, bool) override { return nullptr; }
  void paintSelf(Canvas& c) override {
    c.shadow(bounds, 12, 10, 28, Color::rgb(0x020719, 0.65f));
    c.fillRRect(bounds, 12, kTipFill);
    c.strokeRRect(bounds, 12, kTipLine);
    // The pointer towards the icon: a triangle over the left border.
    const Point left{bounds.x - 6, arrowY}, top{bounds.x + 1, arrowY - 7}, bottom{bounds.x + 1, arrowY + 7};
    c.fillPath(
        [&](ID2D1GeometrySink* s) {
          s->BeginFigure(D2D1::Point2F(top.x, top.y), D2D1_FIGURE_BEGIN_FILLED);
          s->AddLine(D2D1::Point2F(left.x, left.y));
          s->AddLine(D2D1::Point2F(bottom.x, bottom.y));
          s->EndFigure(D2D1_FIGURE_END_CLOSED);
        },
        kTipFill);
    c.line(left, top, kTipLine);
    c.line(left, bottom, kTipLine);
    c.text(kTipTitle, Rect{bounds.x + 15, bounds.y + 11, kTipTextWidth, 18}, ts(12.5f, theme::text, true));
    c.text(kTipBody, Rect{bounds.x + 15, bounds.y + 32, kTipTextWidth, bounds.h - 44}, tipBodyStyle());
  }
};

SettingsDialog::SettingsDialog(Window& window, IHostViewModel& vm, Callback dismissed)
    : SettingsDialog(window, vm, std::move(dismissed), vm.lowLatencyAvailable()) {}

SettingsDialog::SettingsDialog(Window& window, IHostViewModel& vm, Callback dismissed, bool lowLatency)
    : HostDialog(window, kHeight + (lowLatency ? kLowGroup : 0), kHeader, std::move(dismissed)),
      vm_(vm),
      lowLatencyShown_(lowLatency) {
  title_ = L"设置";
  startRow_ = body().add<SettingsRow>(Icon::Power, L"开机自动启动",
                                      L"登录 Windows 后自动打开本软件，最小化在任务栏里", false);
  start_ = startRow_->add<Toggle>();
  start_->onChanged = [this](bool on) {
    vm_.setAutostart(on);
    refresh();  // shows what the system took
  };
  start_->tabStop = true;
  start_->accessibleName = startRow_->title;
  start_->accessibleDescription = startRow_->sub;
  if (lowLatencyShown_) {
    lowRow_ = body().add<SettingsRow>(Icon::Bolt, kLowTitle, L"画面延迟更低，可能更耗电", false);
    info_ = lowRow_->add<InfoIcon>(*this);  // before the switch: the Tab order is that of the tree
    low_ = lowRow_->add<Toggle>();
    low_->onChanged = [this](bool on) {
      vm_.setLowLatency(on);
      refresh();
    };
    low_->tabStop = true;
    low_->accessibleName = lowRow_->title;
    low_->accessibleDescription = lowRow_->sub;
  }
  closeButton().tabStop = true;
  closeButton().accessibleName = L"关闭";
  done_ = addButton(L"完成", ButtonKind::Primary);
  done_->onClicked = [this] { close(); };
  done_->tabStop = true;
  if (lowLatencyShown_) {
    tip_ = add<Tip>();  // last, over everything else of the dialog
    tip_->setVisible(false);
  }
  refresh();
}

SettingsDialog::~SettingsDialog() { stopTipTimer(); }

void SettingsDialog::refresh() {
  const auto show = [this](Toggle& t, bool value) {
    if (t.value == value) return;
    t.value = value;
    win_.notifyToggled(t);
  };
  show(*start_, vm_.autostart());
  if (low_) show(*low_, vm_.lowLatency());
  invalidate();
}

bool SettingsDialog::onKeyDown(unsigned vk) {
  // The first Escape closes the bubble only.
  if (vk != VK_ESCAPE || !tip_ || !tip_->visible()) return false;
  closeTip();
  return true;
}

void SettingsDialog::onDismissed() {
  stopTipTimer();
  HostDialog::onDismissed();
}

void SettingsDialog::showTip() {
  if (!tip_) return;
  stopTipTimer();
  tipByPointer_ = true;
  updateTip();
}

void SettingsDialog::iconEntered() {
  if (tipByPointer_ || tipTimer_) return;
  tipTimer_ = win_.setTimer(kTipDelayMs, [this] { elapseTipDelay(); });
}

void SettingsDialog::elapseTipDelay() {
  if (tipTimer_) showTip();
}

void SettingsDialog::iconLeft() {
  stopTipTimer();
  tipByPointer_ = false;
  updateTip();
}

void SettingsDialog::iconClicked() { showTip(); }

void SettingsDialog::iconFocus(bool focused) {
  tipByKeyboard_ = focused;
  updateTip();
}

void SettingsDialog::stopTipTimer() {
  if (!tipTimer_) return;
  win_.killTimer(tipTimer_);
  tipTimer_ = 0;
}

void SettingsDialog::closeTip() {
  stopTipTimer();
  tipByPointer_ = tipByKeyboard_ = false;
  updateTip();
}

void SettingsDialog::updateTip() {
  if (!tip_) return;
  const bool show = tipByPointer_ || tipByKeyboard_;
  if (show) {
    const float text = measureText(kTipBody, tipBodyStyle(), kTipTextWidth).h;
    const float h = std::ceil(text) + 44.0f;  // border, padding, title and the gap under it
    const Rect& icon = info_->bounds;
    const float room = win_.logicalSize().h - kTipEdge - h;
    const float y = std::max(kTipEdge, std::min(std::round(icon.cy() - 40.0f), room));
    tip_->bounds = {icon.right() - 4 + kTipGap, y, kTipWidth, h};
    tip_->arrowY = std::clamp(icon.cy(), y + 16, y + h - 16);
  }
  tip_->setVisible(show);
  invalidate();
}

float SettingsDialog::layoutBody(Point o, float width) {
  const auto place = [](const Rect& row, Toggle& t) {
    t.bounds = {row.right() - Toggle::kWidth, std::round(row.cy() - Toggle::kHeight * 0.5f), Toggle::kWidth,
                Toggle::kHeight};
  };
  startRow_->bounds = {o.x + 20, o.y + 64, width - 40, 37};
  place(startRow_->bounds, *start_);
  if (lowLatencyShown_) {
    lowRow_->bounds = {o.x + 20, o.y + 137, width - 40, 37};
    const Rect& r = lowRow_->bounds;
    place(r, *low_);
    const float name = cosmos::textWidth(kLowTitle, ts(12.5f, theme::text));
    info_->bounds = {r.x + 26 + name + 1, r.y + 1, 22, 22};  // the glyph is 5 after the name, 5 below the row's top
    if (scrollY() != tipScroll_) {
      tipScroll_ = scrollY();
      closeTip();
    } else if (tip_ && tip_->visible()) {
      updateTip();
    }
  }
  return 277.0f + (lowLatencyShown_ ? kLowGroup : 0);
}

void SettingsDialog::paintBody(Canvas& c, Point o, float width) {
  const float x = o.x + 20, w = width - 40;
  const TextStyle group = ts(11.5f, cosmos::lit, true);
  c.text(L"启动", Rect{x, o.y + 48, 200, 16}, group);
  if (lowLatencyShown_) c.text(L"画面", Rect{x, o.y + 121, 200, 16}, group);
  const float y = o.y + (lowLatencyShown_ ? kLowGroup : 0);
  c.text(L"关于", Rect{x, y + 114, 200, 16}, group);
  c.appIcon(Rect{x, y + 140, 48, 48});
  c.text(L"无线扩展屏", Rect{o.x + 82, y + 143, w - 62, 22}, ts(16, theme::text, true));
  c.text(L"电脑端 · 版本 " + vm_.appVersion(), Rect{o.x + 82, y + 168, w - 62, 17}, ts(12, cosmos::note));
  c.text(kAbout, Rect{x, y + 204, w, 42}, wrapped(12.5f, theme::muted, 20.0f));
  c.text(L"本软件以 GPL-3.0 许可证开源", Rect{x, y + 252, w, 18}, ts(12, cosmos::note));
}

void SettingsDialog::layoutFooter(const Rect& k, float top) {
  const float w = done_->preferredWidth();
  done_->bounds = {k.right() - 20 - w, top + 10, w, done_->preferredHeight()};
}

void SettingsDialog::paintFooter(Canvas& c, const Rect& k, float top) {
  c.text(L"修改后立即生效", Rect{k.x + 20, top + 1, 220, k.bottom() - top - 1}, ts(11.5f, cosmos::note));
}

}  // namespace ed::host
