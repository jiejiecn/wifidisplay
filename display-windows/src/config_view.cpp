// SPDX-License-Identifier: GPL-3.0-only
// Main view of the v6 display mockups: beside the illustration (painted by the window) one column with this
// screen's state at the top, pairing or the connection in the middle, and the paired computer at the bottom.
// The settings are in SettingsDialog.
#include <algorithm>
#include <cmath>
#include <cwctype>

#include "display_views.h"
#include "ed/ui/cosmos.h"
#include "ed/ui/window.h"

namespace ed::display {

using namespace ed::ui;

namespace {

using cosmos::cut;
using cosmos::fitName;
using cosmos::textWidth;
using cosmos::ts;
using cosmos::wrapped;

constexpr float kIndent = 36.0f;  // text beside an icon
constexpr float kBleed = 9.0f;    // the middle part is this much wider: the digits and the ghost button reach out

// ------------------------------------------------------------------------------ paired computer
// "已记住"
class TrustTag : public Widget {
 public:
  std::wstring text = L"已记住";
  float preferredWidth() const { return textWidth(text, ts(10.5f, cosmos::lit)) + 14.0f + 2.0f; }
  void paintSelf(Canvas& c) override {
    c.fillRRect(bounds, 9, cosmos::lit.withAlpha(0.10f));
    c.strokeRRect(bounds, 9, cosmos::lit.withAlpha(0.25f));
    TextStyle st = ts(10.5f, cosmos::lit);
    st.h = HAlign::Center;
    c.text(text, bounds, st);
  }
};

class FootBar : public Widget {
 public:
  explicit FootBar(std::function<void()> unpairClicked) {
    name = add<Label>(L"", cut(ts(14, theme::text, true)));
    trust = add<TrustTag>();
    sub = add<Label>(L"", cut(ts(12, theme::muted)));
    unpair = add<Button>(L"取消配对", ButtonKind::Danger);
    unpair->fontSize = 12;
    unpair->height = 32;
    unpair->paddingX = 16;
    unpair->onClicked = std::move(unpairClicked);
  }

  void paintSelf(Canvas& c) override {
    c.fillRect(Rect{bounds.x, bounds.y, bounds.w, 1}, theme::border);
    drawIcon(c, Icon::Laptop, {bounds.x, bounds.y + 20}, 22, cosmos::hint, 1.8f);
  }

  void layout() override {
    const float bw = unpair->preferredWidth();
    unpair->bounds = {bounds.right() - bw, bounds.y + 15, bw, unpair->preferredHeight()};
    const float x = bounds.x + kIndent;
    const float room = unpair->bounds.x - 10 - x;
    const float tw = trust->preferredWidth();
    const float nw = std::min(textWidth(name->text, name->style) + 2, room - 7 - tw);
    name->bounds = {x, bounds.y + 13, nw, 20};
    trust->bounds = {name->bounds.right() + 5, bounds.y + 15, tw, 17};
    sub->bounds = {x, bounds.y + 34, room, 16};
  }

  Label *name, *sub;
  TrustTag* trust;
  Button* unpair;
};

// ------------------------------------------------------------------------------ middle
// The six digits, 3 + 3, with a soft glow (Direct2D 1.0 has neither letter spacing nor blur).
class PairingCode : public Widget {
 public:
  static constexpr float kSpacing = 4.0f, kGroupGap = 22.0f;
  std::wstring digits = L"000000";
  float size = 66.0f;  // of the digits
  float height() const { return std::round(size * 80.0f / 66.0f); }

  float preferredWidth() const {
    float w = kGroupGap;
    for (wchar_t d : digits) w += advance(d);
    return w;
  }

  void paintSelf(Canvas& c) override {
    float x = bounds.x;
    for (std::size_t group = 0; group < 2; ++group, x += kGroupGap) {
      float w = 0;
      for (std::size_t i = group * 3; i < group * 3 + 3 && i < digits.size(); ++i) w += advance(digits[i]);
      const Point centre{x + w * 0.5f, bounds.cy()};
      c.fillRadial(Rect{x - 30, bounds.y - 20, w + 60, bounds.h + 40}, centre, w * 0.5f + 30, 56,
                   Color::rgb(0x40ffca, 0.09f), 1.0f);
      for (std::size_t i = group * 3; i < group * 3 + 3 && i < digits.size(); ++i) {
        if (iswdigit(digits[i]))
          c.text(digits.substr(i, 1), Rect{x, bounds.y, advance(digits[i]) + 2, bounds.h}, style());
        else  // locked: a short dash (the font's own is as wide as a Chinese character)
          c.fillRRect(Rect{x + 7, bounds.cy() - 2.5f, advance(digits[i]) - 18, 5}, 2.5f, theme::dim);
        x += advance(digits[i]);
      }
    }
  }

 private:
  TextStyle style() const {
    TextStyle s = ts(size, cosmos::code);
    s.semibold = true;
    return s;
  }
  float advance(wchar_t d) const {
    return measureText(std::wstring(1, iswdigit(d) ? d : L'0'), style()).w + kSpacing;
  }
};

// The pairing code, or the state of the connection (docs/02-architecture.md §3.3).
class MiddleColumn : public Widget {
 public:
  MiddleColumn(IDisplayViewModel& vm, std::function<void()> back) : vm_(vm) {
    title_ = add<Label>(L"", wrapped(28, theme::text, 38.0f, true));
    sub_ = add<Label>(L"", wrapped(14, theme::muted, 23.0f));
    code_ = add<PairingCode>();
    ring_ = add<ProgressRing>();
    ring_->stroke = 3.0f;
    countdown_ = add<RunsLabel>();
    again_ = add<Button>(L"换一组数字", ButtonKind::Ghost);
    again_->icon = Icon::Refresh;
    again_->fontSize = 13;
    again_->paddingX = 8;
    again_->onClicked = [this] {
      vm_.regenerateCode();
      setPairing(vm_.pairing());
      layout();
      invalidate();
    };
    locked_ = add<Label>(L"", wrapped(12.5f, theme::warn, 20.0f, true));
    addressHint_ = add<Label>(L"找不到这台屏幕？在电脑上手动输入地址", wrapped(12.5f, theme::muted, 18.0f));
    address_ = add<Label>(L"", ts(28, theme::text, true, true));
    others_ = add<Label>(L"", wrapped(12, theme::muted, 18.0f));
    notice_ = add<Label>(L"", wrapped(12, theme::warn, 18.0f, true));
    back_ = add<Button>(L"返回画面", ButtonKind::Primary);
    back_->fontSize = 15;
    back_->height = 44;
    back_->paddingX = 27;
    back_->onClicked = std::move(back);
  }

  // `computer`: the paired computer; `paired` false shows the code while one can use it.
  void setState(const LiveInfo& info, const std::wstring& deviceName, bool paired, const std::wstring& computer) {
    info_ = info;
    device_ = deviceName;
    computer_ = computer;
    pairing_ = !paired && info.state == LiveInfo::State::Waiting;
    setPairing(vm_.pairing());
  }

  void layout() override {
    if (!arrange(false)) arrange(true);
  }

 private:
  // False when the stack does not fit in the normal sizes; `compact` uses smaller ones.
  bool arrange(bool compact) {
    using State = LiveInfo::State;
    const auto size = [](Label* l, float font, float lineHeight) {
      l->style.size = font;
      l->style.lineHeight = lineHeight;
    };
    size(title_, compact ? 22.0f : 28.0f, compact ? 30.0f : 38.0f);
    size(sub_, compact ? 12.5f : 14.0f, compact ? 19.0f : 23.0f);
    size(others_, compact ? 11.5f : 12.0f, compact ? 16.0f : 18.0f);
    size(notice_, compact ? 11.5f : 12.0f, compact ? 16.0f : 18.0f);
    code_->size = compact ? 48.0f : 66.0f;
    const bool waiting = info_.state == State::Waiting;
    const bool linked = info_.state == State::Preparing || info_.state == State::Connected;
    const bool locked = pairing_ && lockSeconds_ > 0;
    const float left = bounds.x + kBleed, room = bounds.w - 2 * kBleed;

    const TextStyle heading = title_->style;
    std::wstring title, sub;
    switch (info_.state) {
      case State::NotListening:
        title = L"暂时无法接收连接";
        sub = L"端口打不开，正在重试";
        break;
      case State::NoNetwork:
        title = L"没有连接到网络";
        sub = L"请检查网线或 Wi-Fi，连上后这里会显示本机地址";
        break;
      case State::Preparing:
        title = fitName(L"“", info_.hostName, L"”已连接", heading, room);
        sub = L"正在等待电脑传送画面…";
        break;
      case State::Connected:
        title = L"电脑已连接";
        sub = fitName(L"“", info_.hostName, L"”正在使用这台屏幕", sub_->style, room);
        break;
      case State::Waiting:
        title = pairing_ ? std::wstring(L"在电脑上输入配对码")
                         : fitName(L"等待“", computer_, L"”连接", heading, room);
        // U+200B: DirectWrite would not break a line before the quotation mark otherwise.
        sub = pairing_ ? L"在电脑上打开「无线扩展屏」，点「添加屏幕」，选择\x200B“" + device_ + L"”，再输入这 6 位数字"
                       : std::wstring(L"在那台电脑上打开「无线扩展屏」就能连接");
        break;
    }
    title_->text = title;
    sub_->text = sub;

    const bool address = waiting && !info_.addresses.empty();
    std::wstring others;
    if (address)
      for (std::size_t i = 1; i < info_.addresses.size() && i < 4; ++i)
        others += (i > 1 ? L"    " : L"连不上时再试：") + info_.addresses[i];
    others_->text = others;
    notice_->text = linked ? std::wstring() : info_.notice;

    code_->setVisible(pairing_);
    for (Widget* w : std::initializer_list<Widget*>{ring_, countdown_, again_}) w->setVisible(pairing_ && !locked);
    locked_->setVisible(locked);
    addressHint_->setVisible(address);
    address_->setVisible(address);
    others_->setVisible(!others.empty());
    notice_->setVisible(!notice_->text.empty());
    back_->setVisible(info_.state == State::Connected);

    // The stack of the mockup, centred in the height there is: {margin above, height, placement}.
    struct Item {
      float margin, height;
      std::function<void(float y)> place;
    };
    std::vector<Item> items;
    const auto text = [&](Label* l, float margin) {
      const float h = std::ceil(measureTextEx(l->text, l->style, room).height);
      items.push_back({margin, h, [l, h, left, room](float y) { l->bounds = {left, y, room, h}; }});
    };
    text(title_, 0);
    text(sub_, 8);
    if (pairing_) {
      items.push_back({12, code_->height(), [this, left](float y) {
                         code_->bounds = {left - 3, y, code_->preferredWidth(), code_->height()};
                       }});
      if (locked)
        items.push_back({8, 30, [this, left, room](float y) { locked_->bounds = {left, y + 5, room, 21}; }});
      else
        items.push_back({8, 30, [this](float y) { placeCountdown(y); }});
    }
    if (address) {
      text(addressHint_, pairing_ ? 20.0f : 24.0f);
      TextStyle& st = address_->style;
      st.size = pairing_ ? 15.0f : compact ? 20.0f : 28.0f;
      address_->text = info_.addresses.front();
      const float wide = textWidth(address_->text, st);
      if (wide > room) st.size = std::floor(st.size * room / wide);
      const float h = pairing_ ? 22.0f : compact ? 28.0f : 38.0f;
      items.push_back({0, h, [this, left, room, h](float y) {
                         address_->bounds = {left, y, std::min(room, textWidth(address_->text, address_->style) + 2), h};
                       }});
    }
    if (others_->visible()) text(others_, 6);
    if (notice_->visible()) text(notice_, 12);
    if (back_->visible())
      items.push_back({28, back_->preferredHeight(), [this, left](float y) {
                         back_->bounds = {left, y, back_->preferredWidth(), back_->preferredHeight()};
                       }});

    float heights = 0, margins = 0;
    for (const Item& i : items) {
      heights += i.height;
      margins += i.margin;
    }
    // Too much for the space: the gaps give way, down to a third; after that the sizes.
    if (!compact && heights + 0.3f * margins > bounds.h) return false;
    const float squeeze = margins > 0 ? std::clamp((bounds.h - heights) / margins, 0.0f, 1.0f) : 1.0f;
    float y = std::floor(bounds.y + std::max(0.0f, bounds.h - heights - margins * squeeze) * 0.5f);
    for (const Item& i : items) {
      y += std::floor(i.margin * squeeze);
      i.place(y);
      y += i.height;
    }
    return true;
  }

  void setPairing(const PairingInfo& p) {
    lockSeconds_ = p.lockSeconds;
    const bool locked = p.lockSeconds > 0;
    locked_->text = L"尝试次数太多，请稍候 " + std::to_wstring(p.lockSeconds) + L" 秒";
    code_->digits = locked ? L"––––––" : p.code;
    ring_->fraction = p.ringFraction;
    countdown_->runs = {{std::to_wstring(p.secondsLeft), ts(12.5f, theme::text, true), 0},
                        {L" 秒后更换 · 已试 " + std::to_wstring(p.attempts) + L" / " +
                             std::to_wstring(p.kMaxAttempts) + L" 次",
                         ts(12.5f, theme::muted), 0}};
  }

  // Ring and "118 秒后更换 · 已试 0 / 5 次" on the left, "换一组数字" on the right.
  void placeCountdown(float y) {
    const float x = bounds.x + kBleed;
    ring_->bounds = {x, y + 5, 20, 20};
    countdown_->bounds = {x + 28, y, std::ceil(runsWidth(countdown_->runs)) + 1, 30};
    const float wb = again_->preferredWidth();
    again_->bounds = {bounds.right() - kBleed + again_->paddingX + 1 - wb, y, wb, 30};
  }

  IDisplayViewModel& vm_;
  LiveInfo info_;
  std::wstring device_, computer_;
  bool pairing_ = false;
  int lockSeconds_ = 0;

  Label *title_, *sub_;
  PairingCode* code_;
  ProgressRing* ring_;
  RunsLabel* countdown_;
  Button* again_;
  Label *locked_, *addressHint_, *address_, *others_, *notice_;
  Button* back_;
};

}  // namespace

// ================================================================================================ Impl
struct ConfigView::Impl {
  DisplayServices& svc;
  cosmos::HeadBar* head = nullptr;
  MiddleColumn* middle = nullptr;
  FootBar* foot = nullptr;
};

ConfigView::ConfigView(DisplayServices& svc) : impl_(new Impl{svc}) {
  Impl& d = *impl_;
  d.head = add<cosmos::HeadBar>(Icon::Tv, [this] {
    if (impl_->svc.openSettings) impl_->svc.openSettings();
  });
  d.middle = add<MiddleColumn>(*svc.vm, [this] {
    if (impl_->svc.returnToPicture) impl_->svc.returnToPicture();
  });
  d.foot = add<FootBar>([this] {
    if (impl_->svc.confirmUnpair) impl_->svc.confirmUnpair();
  });
  refresh();
}

ConfigView::~ConfigView() = default;

void ConfigView::refresh() {
  Impl& d = *impl_;
  IDisplayViewModel& vm = *d.svc.vm;
  const DisplaySettings st = vm.settings();
  const bool paired = vm.hasPairedHost();
  // The mock (--demo) knows no connection: always waiting, at the address of the mockups.
  LiveInfo info;
  info.addresses = {L"192.168.1.23"};
  if (const auto live = vm.live()) info = *live;
  using State = LiveInfo::State;
  const bool connected = info.state == State::Connected || info.state == State::Preparing;

  d.head->name->text = st.deviceName;
  d.head->status->on = connected;
  d.head->status->text = connected                           ? L"已连接"
                         : info.state == State::NoNetwork    ? L"未联网"
                         : info.state == State::NotListening ? L"无法连接"
                                                             : L"等待连接";

  PairedHostInfo computer;
  if (paired) computer = vm.pairedHost();
  d.foot->setVisible(paired);
  d.foot->name->text = computer.name;
  d.foot->sub->text = connected                 ? L"已连接 · " + info.hostAddress
                      : computer.lastSeen.empty() ? std::wstring(L"还没有连接过")
                                                  : L"上次连接 " + computer.lastSeen;
  d.middle->setState(info, st.deviceName, paired, computer.name);

  if (Window* w = window()) w->relayout();
  invalidate();
}

void ConfigView::layout() {
  Impl& d = *impl_;
  const Rect column = cosmos::column(bounds);
  const float x = column.x, w = column.w;
  const bool low = cosmos::lowView(bounds);
  d.head->bounds = {x, bounds.y + (low ? 5.0f : 11.0f), w, 40};
  d.foot->bounds = {x, bounds.bottom() - (low ? 62.0f : 81.0f), w, 58};
  const float top = bounds.y + (low ? 49.0f : 63.0f);
  const float bottom = d.foot->visible() ? d.foot->bounds.y - (low ? 6.0f : 8.0f) : bounds.bottom() - (low ? 8.0f : 19.0f);
  d.middle->bounds = {x - kBleed, top, w + 2 * kBleed, bottom - top};
}

}  // namespace ed::display
