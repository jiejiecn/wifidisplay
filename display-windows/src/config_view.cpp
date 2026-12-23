// SPDX-License-Identifier: GPL-3.0-only
// Main view of the v5 display mockups: status strip, one card for pairing or the connection state, and the
// paired computer at the bottom. The settings are in SettingsDialog.
#include <algorithm>
#include <cmath>

#include "display_views.h"
#include "ed/ui/icons.h"
#include "ed/ui/window.h"

namespace ed::display {

using namespace ed::ui;

namespace {

constexpr float kPad = 16.0f, kGap = 12.0f, kStripH = 58.0f;

TextStyle ts(float size, Color color, bool bold = false, bool mono = false) {
  TextStyle s;
  s.size = size;
  s.color = color;
  s.bold = bold;
  s.mono = mono;
  return s;
}

TextStyle cut(TextStyle s) {
  s.ellipsis = true;
  return s;
}

// Centred text that wraps.
TextStyle wrapped(float size, Color color, float lineHeight, bool bold = false) {
  TextStyle s = ts(size, color, bold);
  s.wrap = true;
  s.lineHeight = lineHeight;
  s.h = HAlign::Center;
  s.v = VAlign::Top;
  return s;
}

float textWidth(const std::wstring& text, const TextStyle& st) { return std::ceil(measureText(text, st).w); }

// prefix + name + suffix, the name giving way so that the sentence stays whole.
std::wstring fitName(const std::wstring& prefix, std::wstring name, const std::wstring& suffix, const TextStyle& st,
                     float width) {
  std::wstring out = prefix + name + suffix;
  while (!name.empty() && textWidth(out, st) > width) {
    name.pop_back();
    if (!name.empty() && IS_HIGH_SURROGATE(name.back())) name.pop_back();
    out = prefix + name + L"…" + suffix;
  }
  return out;
}

// Rounded tile with a centred icon (this device / the paired computer).
class IconBadge : public Widget {
 public:
  Icon icon = Icon::Monitor;
  Color fill = theme::accentSoft, line = theme::accent.withAlpha(0.2f), fg = theme::accent;
  void paintSelf(Canvas& c) override {
    c.fillRRect(bounds, 8, fill);
    c.strokeRRect(bounds, 8, line);
    drawIcon(c, icon, {bounds.cx() - 9.5f, bounds.cy() - 9.5f}, 19.0f, fg);
  }
};

// Green "已记住" tag.
class TrustTag : public Widget {
 public:
  std::wstring text = L"已记住";
  float preferredWidth() const { return textWidth(text, ts(10.5f, theme::ok)) + 16.0f + 2.0f; }
  void paintSelf(Canvas& c) override {
    c.fillRRect(bounds, 8.5f, theme::okSoft);
    c.strokeRRect(bounds, 8.5f, theme::ok.withAlpha(0.25f));
    TextStyle st = ts(10.5f, theme::ok);
    st.h = HAlign::Center;
    c.text(text, bounds, st);
  }
};

// ------------------------------------------------------------------------------ status strip
class StatusStrip : public Card {
 public:
  explicit StatusStrip(std::function<void()> openSettings) {
    avatar = add<IconBadge>();
    name = add<Label>(L"", cut(ts(14, theme::textStrong, true)));
    status = add<Label>(L"", cut(ts(11.5f, theme::muted)));
    pill = add<Pill>(L"", PillKind::Idle);
    settings = add<Button>(L"设置");
    settings->icon = Icon::Sliders;
    settings->onClicked = std::move(openSettings);
  }

  void layout() override {
    avatar->bounds = {bounds.x + 15, bounds.y + 12, 34, 34};
    const float bw = settings->preferredWidth();
    settings->bounds = {bounds.right() - 15 - bw, bounds.y + 14, bw, settings->preferredHeight()};
    const float pw = pill->preferredWidth();
    pill->bounds = {settings->bounds.x - 16 - pw, bounds.y + 18, pw, 22};
    const float x = avatar->bounds.right() + 11;
    const float w = pill->bounds.x - 11 - x;
    name->bounds = {x, bounds.y + 12, w, 18};
    status->bounds = {x, bounds.y + 31, w, 15};
  }

  IconBadge* avatar;
  Label *name, *status;
  Pill* pill;
  Button* settings;
};

// ------------------------------------------------------------------------------ paired computer
class HostStrip : public Card {
 public:
  explicit HostStrip(std::function<void()> unpairClicked) {
    auto* icon = add<IconBadge>();
    icon->icon = Icon::Laptop;
    icon->fill = theme::okSoft;
    icon->line = theme::ok.withAlpha(0.2f);
    icon->fg = theme::ok;
    avatar = icon;
    name = add<Label>(L"", cut(ts(14, theme::textStrong, true)));
    trust = add<TrustTag>();
    sub = add<Label>(L"", cut(ts(11.5f, theme::muted)));
    unpair = add<Button>(L"取消配对", ButtonKind::Danger, true);
    unpair->onClicked = std::move(unpairClicked);
  }

  void layout() override {
    avatar->bounds = {bounds.x + 15, bounds.y + 12, 34, 34};
    const float bw = unpair->preferredWidth();
    unpair->bounds = {bounds.right() - 15 - bw, bounds.y + 15, bw, unpair->preferredHeight()};
    const float x = avatar->bounds.right() + 11;
    const float room = unpair->bounds.x - 11 - x;
    const float tw = trust->preferredWidth();
    const float nw = std::min(textWidth(name->text, name->style) + 2, room - 7 - tw);
    name->bounds = {x, bounds.y + 12, nw, 18};
    trust->bounds = {name->bounds.right() + 5, bounds.y + 12.5f, tw, 17};
    sub->bounds = {x, bounds.y + 31, room, 15};
  }

  Widget* avatar;
  Label *name, *sub;
  TrustTag* trust;
  Button* unpair;
};

// ------------------------------------------------------------------------------ middle card
// The computer and this screen, joined by dots (waiting) or a line (connected).
class LinkGraphic : public Widget {
 public:
  static constexpr float kTile = 60.0f, kGapX = 14.0f, kDots = 32.0f, kLine = 44.0f;
  bool on = false;
  float width() const { return 2 * kTile + 2 * kGapX + (on ? kLine : kDots); }
  void paintSelf(Canvas& c) override {
    const Color fg = on ? theme::ok : theme::accent;
    const auto tile = [&](float x, Icon icon) {
      const Rect r{x, bounds.y, kTile, kTile};
      c.fillRRect(r, 15, on ? theme::okSoft : theme::accentSoft);
      c.strokeRRect(r, 15, fg.withAlpha(0.2f));
      drawIcon(c, icon, {r.cx() - 15, r.cy() - 15}, 30.0f, fg, 1.5f);
    };
    tile(bounds.x, Icon::Laptop);
    tile(bounds.right() - kTile, Icon::Monitor);
    const float x = bounds.x + kTile + kGapX;
    if (on) {
      c.fillRRect(Rect{x, bounds.cy() - 1.5f, kLine, 3}, 1.5f, theme::dotGreen);
    } else {
      const float alpha[] = {0.25f, 0.5f, 1.0f};
      for (int i = 0; i < 3; ++i)
        c.fillEllipse({x + 3 + 13.0f * static_cast<float>(i), bounds.cy()}, 3, 3, theme::accent.withAlpha(alpha[i]));
    }
  }
};

// The pairing code, or the state of the connection (docs/02-architecture.md §3.3).
class MainCard : public Card {
 public:
  MainCard(IDisplayViewModel& vm, std::function<void()> back) : vm_(vm) {
    graphic_ = add<LinkGraphic>();
    title_ = add<Label>(L"", wrapped(22, theme::textStrong, 30.0f, true));
    sub_ = add<Label>(L"", wrapped(13, theme::muted, 20.0f));
    boxes_ = add<CodeBoxes>();
    ring_ = add<ProgressRing>();
    countdown_ = add<RunsLabel>();
    dot_ = add<Label>(L"·", ts(12.5f, Color::rgb(0xc3cad4)));
    tries_ = add<Label>(L"", ts(12.5f, theme::muted));
    again_ = add<Button>(L"换一个码", ButtonKind::Ghost);
    again_->onClicked = [this] {
      vm_.regenerateCode();
      setPairing(vm_.pairing());
      layout();
      invalidate();
    };
    locked_ = add<Label>(L"", wrapped(12.5f, theme::warn, 20.0f, true));
    address_ = add<RunsLabel>();
    addressHint_ = add<Label>(L"找不到这台屏幕？在电脑上手动输入地址", wrapped(12.5f, theme::muted, 18.0f));
    bigAddress_ = add<Label>(L"", ts(32, theme::textStrong, true, true));
    others_ = add<Label>(L"", wrapped(12, theme::muted, 18.0f));
    notice_ = add<Label>(L"", wrapped(12, theme::warn, 18.0f, true));
    back_ = add<Button>(L"返回画面", ButtonKind::Primary);
    back_->fontSize = 13;
    back_->height = 34;
    back_->paddingX = 26;
    back_->onClicked = std::move(back);
  }

  // `computer`: the paired computer; `paired` false shows the code while one can use it.
  void setState(const LiveInfo& info, const std::wstring& deviceName, bool paired, const std::wstring& computer) {
    info_ = info;
    device_ = deviceName;
    computer_ = computer;
    code_ = !paired && info.state == LiveInfo::State::Waiting;
    setPairing(vm_.pairing());
  }

  void paintSelf(Canvas& c) override {
    Card::paintSelf(c);
    c.pushClipRRect(bounds.inset(1), radius - 1);
    c.fillRadial(bounds, {bounds.cx(), bounds.y}, 600, 300, theme::accent.withAlpha(0.08f), 0.70f);
    c.popClip();
  }

  void layout() override {
    using State = LiveInfo::State;
    const bool waiting = info_.state == State::Waiting;
    const bool linked = info_.state == State::Preparing || info_.state == State::Connected;
    const bool locked = code_ && lockSeconds_ > 0;
    const float room = bounds.w - 48;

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
        title = code_ ? std::wstring(L"在电脑上输入配对码")
                      : fitName(L"等待“", computer_, L"”连接", heading, room);
        sub = code_ ? L"在电脑上打开「无线扩展屏」，点「添加屏幕」，选择“" + device_ + L"”，再输入这 6 位数字"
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

    graphic_->on = linked;
    graphic_->setVisible(!code_);
    boxes_->setVisible(code_);
    for (Widget* w : std::initializer_list<Widget*>{ring_, countdown_, dot_, tries_, again_}) w->setVisible(code_ && !locked);
    locked_->setVisible(locked);
    address_->setVisible(address && code_);
    addressHint_->setVisible(address && !code_);
    bigAddress_->setVisible(address && !code_);
    others_->setVisible(!others.empty());
    notice_->setVisible(!notice_->text.empty());
    back_->setVisible(info_.state == State::Connected);

    // The stack of the mockup, centred in the card: {margin above, height, placement}.
    struct Item {
      float margin, height;
      std::function<void(float y)> place;
    };
    std::vector<Item> items;
    const auto text = [&](Label* l, float margin) {
      const float h = std::ceil(measureTextEx(l->text, l->style, room).height);
      items.push_back({margin, h, [this, l, h, room](float y) { l->bounds = {bounds.x + 24, y, room, h + 1}; }});
    };
    const auto centred = [&](Widget* w, float margin, float width, float height) {
      items.push_back({margin, height, [this, w, width, height](float y) {
                         w->bounds = {std::round(bounds.cx() - width * 0.5f), y, width, height};
                       }});
    };
    if (!code_) centred(graphic_, 0, graphic_->width(), LinkGraphic::kTile);
    text(title_, code_ ? 0.0f : 20.0f);
    text(sub_, 6);
    if (code_) {
      centred(boxes_, 26, CodeBoxes::totalWidth(6), CodeBoxes::boxH);
      if (locked)
        items.push_back({18, 30, [this, room](float y) { locked_->bounds = {bounds.x + 24, y + 5, room, 21}; }});
      else
        items.push_back({18, 30, [this](float y) { placeCountdown(y); }});
    }
    if (address && code_) {
      const float w = fitAddressLine(room);
      centred(address_, 26, w, 18);
    }
    if (address && !code_) {
      text(addressHint_, 24);
      TextStyle& st = bigAddress_->style;
      st.size = 32;
      bigAddress_->text = info_.addresses.front();
      const float wide = textWidth(bigAddress_->text, st);
      if (wide > room) st.size = std::floor(st.size * room / wide);
      centred(bigAddress_, 4, std::min(room, textWidth(bigAddress_->text, st) + 2), 40);
    }
    if (others_->visible()) text(others_, 6);
    if (notice_->visible()) text(notice_, 12);
    if (back_->visible()) centred(back_, 24, back_->preferredWidth(), back_->preferredHeight());

    float total = 0;
    for (const Item& i : items) total += i.margin + i.height;
    float y = std::round(std::max(bounds.y + 8, bounds.cy() - total * 0.5f));
    for (const Item& i : items) {
      y += i.margin;
      i.place(y);
      y += i.height;
    }
  }

 private:
  void setPairing(const PairingInfo& p) {
    lockSeconds_ = p.lockSeconds;
    const bool locked = p.lockSeconds > 0;
    locked_->text = L"尝试次数太多，请稍候 " + std::to_wstring(p.lockSeconds) + L" 秒";
    boxes_->digits = locked ? L"––––––" : p.code;
    ring_->fraction = p.ringFraction;
    countdown_->runs = {{std::to_wstring(p.secondsLeft), ts(12.5f, theme::textStrong, true, true), 0},
                        {L" 秒后自动更换", ts(12.5f, theme::muted), 0}};
    tries_->text = L"已试 " + std::to_wstring(p.attempts) + L" / " + std::to_wstring(p.kMaxAttempts) + L" 次";
  }

  // "找不到这台屏幕？…<address>" on one line, smaller when it does not fit; returns its width.
  float fitAddressLine(float room) {
    float scale = 1.0f, w = 0;
    for (int pass = 0; pass < 2; ++pass) {
      address_->runs = {{L"找不到这台屏幕？在电脑上手动输入地址", ts(12.5f * scale, theme::muted), 0},
                        {info_.addresses.front(), ts(13.5f * scale, theme::textStrong, true, true), 4}};
      w = std::ceil(runsWidth(address_->runs)) + 1;
      if (w <= room) break;
      scale = std::floor(100.0f * room / (w + 4)) / 100.0f;
    }
    return std::min(w, room);
  }

  // Countdown row: ring, "118 秒后自动更换", "·", "已试 0 / 5 次", ghost button; centred as a group.
  void placeCountdown(float y) {
    const float w1 = std::ceil(runsWidth(countdown_->runs));
    const float w2 = textWidth(tries_->text, tries_->style);
    const float wd = textWidth(dot_->text, dot_->style);
    const float wb = again_->preferredWidth();
    float x = std::round(bounds.cx() - (22 + 8 + w1 + 8 + wd + 8 + w2 + 8 + wb) * 0.5f);
    ring_->bounds = {x, y + 4, 22, 22};
    x += 22 + 8;
    countdown_->bounds = {x, y, w1 + 2, 30};
    x += w1 + 8;
    dot_->bounds = {x, y, wd + 2, 30};
    x += wd + 8;
    tries_->bounds = {x, y, w2 + 2, 30};
    x += w2 + 8;
    again_->bounds = {x, y, wb, 30};
  }

  IDisplayViewModel& vm_;
  LiveInfo info_;
  std::wstring device_, computer_;
  bool code_ = false;
  int lockSeconds_ = 0;

  LinkGraphic* graphic_;
  Label *title_, *sub_;
  CodeBoxes* boxes_;
  ProgressRing* ring_;
  RunsLabel* countdown_;
  Label *dot_, *tries_, *locked_;
  Button* again_;
  RunsLabel* address_;
  Label *addressHint_, *bigAddress_, *others_, *notice_;
  Button* back_;
};

}  // namespace

// ================================================================================================ Impl
struct ConfigView::Impl {
  DisplayServices& svc;
  StatusStrip* strip = nullptr;
  MainCard* main = nullptr;
  HostStrip* host = nullptr;
};

ConfigView::ConfigView(DisplayServices& svc) : impl_(new Impl{svc}) {
  Impl& d = *impl_;
  d.strip = add<StatusStrip>([this] {
    if (impl_->svc.openSettings) impl_->svc.openSettings();
  });
  d.main = add<MainCard>(*svc.vm, [this] {
    if (impl_->svc.returnToPicture) impl_->svc.returnToPicture();
  });
  d.host = add<HostStrip>([this] {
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

  d.strip->name->text = st.deviceName;
  d.strip->status->text = info.state == State::NoNetwork      ? L"没有网络"
                          : info.state == State::NotListening ? L"无法接收连接"
                                                              : L"已联网";
  d.strip->pill->text = connected                           ? L"已连接"
                        : info.state == State::NoNetwork    ? L"未联网"
                        : info.state == State::NotListening ? L"无法连接"
                                                            : L"等待连接";
  d.strip->pill->kind = connected ? PillKind::Ok : PillKind::Idle;

  PairedHostInfo computer;
  if (paired) computer = vm.pairedHost();
  d.host->setVisible(paired);
  d.host->name->text = computer.name;
  d.host->sub->text = connected                 ? L"已连接 · " + info.hostAddress
                      : computer.lastSeen.empty() ? std::wstring(L"还没有连接过")
                                                  : L"上次连接 " + computer.lastSeen;
  d.main->setState(info, st.deviceName, paired, computer.name);

  if (Window* w = window()) w->relayout();
  invalidate();
}

void ConfigView::layout() {
  Impl& d = *impl_;
  const float x = bounds.x + kPad, w = bounds.w - 2 * kPad;
  d.strip->bounds = {x, bounds.y + kPad, w, kStripH};
  d.host->bounds = {x, bounds.bottom() - kPad - kStripH, w, kStripH};
  const float top = d.strip->bounds.bottom() + kGap;
  const float bottom = d.host->visible() ? d.host->bounds.y - kGap : bounds.bottom() - kPad;
  d.main->bounds = {x, top, w, bottom - top};
}

}  // namespace ed::display
