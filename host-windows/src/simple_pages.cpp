// SPDX-License-Identifier: GPL-3.0-only
// 添加屏幕 (mockup v7/05) and 调整屏幕位置 (v7/07) with its layout map.
#include <algorithm>
#include <cmath>

#include "host_pages.h"

namespace ed::host {

using namespace ed::ui;
using cosmos::cut;
using cosmos::textHeight;
using cosmos::textWidth;
using cosmos::ts;
using cosmos::wrapped;

namespace {

TextStyle centred(TextStyle s) {
  s.h = HAlign::Center;
  return s;
}

Button* addBack(Widget& page, HostServices& svc) {
  Button* b = page.add<Button>(L"返回", ButtonKind::Ghost);
  b->icon = Icon::Back;
  b->iconSize = 18;
  b->iconStroke = 2;
  b->iconGap = 6;
  b->fontSize = 13;
  b->height = 32;
  b->onClicked = [&svc] {
    if (svc.navigate) svc.navigate(PageId::Screens);
  };
  return b;
}

void placeBack(Button& b, const Rect& area) { b.bounds = {area.x + 23, area.y + 7, 62, b.preferredHeight()}; }

}  // namespace

// ------------------------------------------------------------------------------ LayoutMap
namespace {

struct Tone {
  Color line, from, to;
};

Tone toneOf(MonitorBox::Kind kind) {
  switch (kind) {
    case MonitorBox::Kind::Primary:
      return {Color::rgb(0x8f8bff), Color::rgb(0x4a479a, 0.5f), Color::rgb(0x1f1f50, 0.5f)};
    case MonitorBox::Kind::Virtual1:
      return {theme::accent, Color::rgb(0x2a7f78, 0.5f), Color::rgb(0x0e3c4c, 0.5f)};
    case MonitorBox::Kind::Virtual2:
      return {Color::rgb(0x7cb8ff), Color::rgb(0x2c5a9a, 0.5f), Color::rgb(0x14284f, 0.5f)};
    case MonitorBox::Kind::Physical:
      break;
  }
  return {Color::rgb(0xffffff, 0.3f), Color::rgb(0xffffff, 0.09f), Color::rgb(0xffffff, 0.04f)};
}

void paintMonitor(Canvas& c, const Rect& r, const std::wstring& name, const std::wstring& res, MonitorBox::Kind kind) {
  const Tone tone = toneOf(kind);
  c.fillRRectGradient(r, 12, tone.from, tone.to, 145);
  c.strokeRRect(r, 12, tone.line);
  TextStyle n = centred(cut(ts(13, theme::text)));
  n.semibold = true;
  const bool both = r.h >= 36.0f;
  if (r.h >= 18.0f) c.text(name, Rect{r.x + 3, r.cy() - (both ? 16.5f : 9.0f), r.w - 6, 18.0f}, n);
  if (both) c.text(res, Rect{r.x + 3, r.cy() + 1.5f, r.w - 6, 15.0f}, centred(cut(ts(11, Color::rgb(0xc6d1e6)))));
}

}  // namespace

void LayoutMap::paintSelf(Canvas& c) {
  c.fillRRect(bounds, 24, Color::rgb(0xffffff, 0.031f));
  c.pushClipRRect(bounds.inset(1), 23);
  const Color dot = Color::rgb(0xa9ccff, 0.14f);
  for (float y = bounds.y + 10; y < bounds.bottom(); y += 18.0f)
    for (float x = bounds.x + 10; x < bounds.right(); x += 18.0f) c.fillEllipse({x, y}, 1.15f, 1.15f, dot);

  if (boxes.empty()) {
    // The three monitors of the mockup in its 704x272 map.
    const float s = std::max(0.1f, std::min({1.0f, bounds.w / 704.0f, bounds.h / 272.0f}));
    const float x0 = bounds.x + 1 + (bounds.w - 704.0f * s) * 0.5f, y0 = bounds.y + 1 + (bounds.h - 272.0f * s) * 0.5f;
    const auto mon = [&](float x, float y, float w, float h, const Mon& m, MonitorBox::Kind kind) {
      if (!m.name.empty()) paintMonitor(c, {x0 + x * s, y0 + y * s, w * s, h * s}, m.name, m.res, kind);
    };
    mon(40, 88, 170, 96, left, MonitorBox::Kind::Virtual2);
    mon(228, 64, 228, 144, main, MonitorBox::Kind::Primary);
    mon(474, 82, 190, 107, right, MonitorBox::Kind::Virtual1);
  } else {
    // Every monitor at its place on the Windows desktop, scaled to fit.
    int x1 = boxes[0].x, y1 = boxes[0].y, x2 = x1, y2 = y1, tallest = 1;
    for (const MonitorBox& b : boxes) {
      x1 = std::min(x1, b.x);
      y1 = std::min(y1, b.y);
      x2 = std::max(x2, b.x + b.w);
      y2 = std::max(y2, b.y + b.h);
      tallest = std::max(tallest, b.h);
    }
    const float wide = static_cast<float>(std::max(x2 - x1, 1)), high = static_cast<float>(std::max(y2 - y1, 1));
    const float s = std::max(0.0f, std::min({(bounds.w - 64.0f) / wide, (bounds.h - 48.0f) / high,
                                             144.0f / static_cast<float>(tallest)}));
    const float x0 = bounds.cx() - wide * s * 0.5f, y0 = bounds.cy() - high * s * 0.5f;
    for (const MonitorBox& b : boxes)
      paintMonitor(c,
                   Rect{x0 + static_cast<float>(b.x - x1) * s, y0 + static_cast<float>(b.y - y1) * s,
                        static_cast<float>(b.w) * s, static_cast<float>(b.h) * s}
                       .inset(2.0f),
                   b.name, b.res, b.kind);
  }
  c.popClip();
  c.strokeRRect(bounds, 24, Color::rgb(0xffffff, 0.14f));
}

std::wstring arrangementText(const IHostViewModel& vm) {
  if (const auto card = vm.driverCard(); card.visible && !card.screensWork)
    return L"安装扩展屏组件后，连接的屏幕会成为独立的扩展屏；现在显示的是主屏画面。";
  return L"连上后，它会出现在 Windows 的显示设置里，可以像普通显示器一样拖动位置、调整方向和大小。";
}

std::wstring arrangementHint(const IHostViewModel& vm) {
  return vm.live() && !vm.monitors().empty() ? L"示意图按 Windows 里的实际位置绘制"
                                             : L"示意图按当前连接情况绘制，实际位置以 Windows 显示设置为准";
}

void setLayoutMap(LayoutMap& map, const IHostViewModel& vm) {
  map.boxes = vm.monitors();
  const auto list = vm.screens();
  const auto res = [](int w, int h) { return std::to_wstring(w) + L" × " + std::to_wstring(h); };
  if (!vm.live()) {
    if (list.size() >= 2) {
      map.right = {list[0].name, res(list[0].width, list[0].height)};
      map.left = {list[1].name, res(list[1].width, list[1].height)};
    }
    return;
  }
  // Until the monitors are known: the primary screen alone, or with what is connected beside it.
  const auto primary = vm.primaryScreen();
  map.main = {L"主屏幕", res(primary.width, primary.height)};
  map.left = {};
  map.right = {};
  for (const auto& s : list)
    if (s.state == ScreenState::Connected) map.right = {s.name, res(s.width, s.height)};
}

namespace {

// ------------------------------------------------------------------------------ 调整屏幕位置
class ArrangePage : public HostPage {
 public:
  explicit ArrangePage(HostServices& s) : HostPage(s) {
    back_ = addBack(*this, svc_);
    title_ = add<Label>(L"调整屏幕位置", centred(ts(28, theme::text, true)));
    desc_ = add<Label>(L"", centred(wrapped(13, theme::muted, 20.0f)));
    map_ = add<LayoutMap>();
    open_ = add<Button>(L"打开 Windows 显示设置", ButtonKind::Primary);
    open_->fontSize = 14;
    open_->height = 40;
    open_->paddingX = 25;
    open_->onClicked = [this] {
      if (svc_.openDisplaySettings) svc_.openDisplaySettings();
    };
    hint_ = add<Label>(L"", centred(wrapped(12, cosmos::note, 17.0f)));
    refresh();
  }

  void refresh() override {
    desc_->text = arrangementText(*svc_.vm);
    hint_->text = arrangementHint(*svc_.vm);
    setLayoutMap(*map_, *svc_.vm);
  }

 protected:
  float doLayout(const Rect& area, float) override {
    const bool low = cosmos::lowView(area);
    placeBack(*back_, area);
    const auto centre = [&area](Widget* w, float width, float y, float height) {
      w->bounds = {std::round(area.cx() - width * 0.5f), y, width, height};
    };
    centre(title_, std::min(400.0f, area.w - 220), area.y + 7, 38);
    const float textW = std::min(640.0f, area.w - 40);
    const float descH = textHeight(desc_->text, desc_->style, textW);
    centre(desc_, textW, area.y + 51, descH);
    const float buttonTop = area.bottom() - (low ? 90.0f : 109.0f);
    centre(open_, open_->preferredWidth(), buttonTop, open_->preferredHeight());
    centre(hint_, textW, buttonTop + 50, textHeight(hint_->text, hint_->style, textW));
    const float top = std::max(area.y + (low ? 87.0f : 103.0f), area.y + 51 + descH + 12);
    centre(map_, std::min(704.0f, area.w - 40), top, buttonTop - 18 - top);
    return area.h;
  }

 private:
  Button *back_, *open_;
  Label *title_, *desc_, *hint_;
  LayoutMap* map_;
};

// ------------------------------------------------------------------------------ 添加屏幕
class NearbyRow : public Widget {
 public:
  static constexpr float kHeight = 54.0f;
  explicit NearbyRow(HostServices& svc) {
    name_ = add<Label>(L"", cut(ts(13.5f, theme::text, true)));
    status_ = add<Label>(L"", cut(ts(11.5f, cosmos::note)));
    btn_ = add<Button>(L"", ButtonKind::Primary);
    btn_->paddingX = 17;
    btn_->onClicked = [this, &svc] {
      svc.vm->activateNearby(id_);
      if (svc.changed) svc.changed();
    };
  }
  void show(const NearbyScreen& n) {
    id_ = n.id;
    available_ = n.available;
    name_->text = n.name;
    status_->text = n.status;
    status_->style.color = n.available ? cosmos::lit : cosmos::note;
    btn_->text = n.action;
    btn_->setVisible(!n.action.empty());
  }
  void layout() override {
    const float w = btn_->preferredWidth();
    btn_->bounds = {bounds.right() - 12 - w, bounds.y + 12, w, btn_->preferredHeight()};
    const float room = (btn_->visible() ? btn_->bounds.x - 8 : bounds.right() - 12) - bounds.x - 51;
    name_->bounds = {bounds.x + 51, bounds.y + 9, room, 19};
    status_->bounds = {bounds.x + 51, bounds.y + 29, room, 16};
  }
  void paintSelf(Canvas& c) override {
    c.fillRRect(bounds, 16, available_ ? cosmos::lit.withAlpha(0.078f) : theme::buttonFill);
    c.strokeRRect(bounds, 16, available_ ? cosmos::lit.withAlpha(0.25f) : Color::rgb(0xffffff, 0.12f));
    drawIcon(c, Icon::Tv, {bounds.x + 15, bounds.y + 15}, 24, available_ ? cosmos::lit : cosmos::hint, 1.6f);
  }

 private:
  std::wstring id_;
  bool available_ = true;
  Label *name_, *status_;
  Button* btn_;
};

// The column beside the radar; scrolls when there is more than fits.
class ConnectColumn : public Page {
 public:
  static constexpr float kBleed = 9.0f;  // wider than the column: room for the scroll indicator
  explicit ConnectColumn(HostServices& s) : svc_(s) {
    const TextStyle group = ts(12, cosmos::lit, true);
    title_ = add<Label>(L"添加屏幕", wrapped(28, theme::text, 38.0f, true));
    lead_ = add<Label>(L"在另一台设备上打开显示端，它会出现在这里", wrapped(13, theme::muted, 20.0f));
    nearTitle_ = add<Label>(L"附近的屏幕", group);
    searching_ = add<Label>(L"正在查找附近的屏幕…", ts(12, cosmos::hint));
    searching_->style.h = HAlign::Right;
    none_ = add<Label>(L"没有找到屏幕，请确认两台设备在同一个网络", wrapped(12, theme::muted, 17.0f));
    notice_ = add<Label>(L"", wrapped(12, theme::danger, 17.0f));
    manTitle_ = add<Label>(L"手动输入地址", group);
    field_ = add<TextField>();
    field_->placeholder = L"192.168.1.20";
    field_->radius = 12;
    btn_ = add<Button>(L"连接", ButtonKind::Primary);
    btn_->height = 36;
    btn_->fontSize = 13;
    btn_->paddingX = 22;
    status_ = add<Label>(L"", wrapped(12, theme::muted, 17.0f));
    help_ = add<Label>(L"找不到屏幕时，输入它上面显示的地址", wrapped(12, theme::muted, 17.0f));
    btn_->onClicked = [this] {
      if (svc_.vm->connectStatus().busy)
        svc_.vm->cancelConnect();
      else
        submit();
      if (svc_.changed) svc_.changed();
    };
    field_->onSubmit = [this] {
      if (svc_.vm->connectStatus().busy) return;
      submit();
      if (svc_.changed) svc_.changed();
    };
    field_->onEscape = [this] {
      if (svc_.navigate) svc_.navigate(PageId::Screens);
    };
  }

  void refresh() {
    // Rows are only hidden, never destroyed: one of them may be handling the click that changed the list.
    const auto list = svc_.vm->nearby();
    while (rows_.size() < list.size()) rows_.push_back(add<NearbyRow>(svc_));
    for (size_t i = 0; i < rows_.size(); ++i) {
      rows_[i]->setVisible(i < list.size());
      if (i < list.size()) rows_[i]->show(list[i]);
    }
    shown_ = list.size();
    none_->setVisible(list.empty());
    notice_->text = svc_.vm->nearbyMessage();
    notice_->setVisible(!notice_->text.empty());

    const auto status = svc_.vm->connectStatus();
    btn_->text = status.busy ? L"取消" : L"连接";
    btn_->kind = status.busy ? ButtonKind::Default : ButtonKind::Primary;
    btn_->outline = status.busy ? 1.0f : 0.0f;
    status_->text = status.message;
    status_->style.color = status.failed ? theme::danger : theme::muted;
    status_->setVisible(!status.message.empty());
    invalidate();
  }

 protected:
  float doLayout(const Rect& area, float scrollY) override {
    const float w = area.w - kBleed;
    // {margin above, height, placement}
    struct Item {
      float margin, height;
      std::function<void(float y)> place;
    };
    std::vector<Item> items;
    const auto block = [&](Widget* widget, float margin, float height) {
      items.push_back({margin, height, [widget, height, &area, w](float y) { widget->bounds = {area.x, y, w, height}; }});
    };
    const auto text = [&](Label* l, float margin) { block(l, margin, textHeight(l->text, l->style, w)); };
    text(title_, 0);
    text(lead_, 6);
    items.push_back({18, 16, [this, &area, w](float y) {
                       nearTitle_->bounds = {area.x, y, textWidth(nearTitle_->text, nearTitle_->style) + 2, 16};
                       const float left = nearTitle_->bounds.right() + 8;
                       searching_->bounds = {left, y, area.x + w - left, 16};
                     }});
    float margin = 8;
    for (size_t i = 0; i < shown_; ++i) {
      block(rows_[i], margin, NearbyRow::kHeight);
      margin = 8;
    }
    if (none_->visible()) text(none_, 8);
    if (notice_->visible()) text(notice_, 8);
    block(manTitle_, shown_ != 0 && !notice_->visible() ? 22.0f : 14.0f, 16);
    items.push_back({8, 36, [this, &area, w](float y) {
                       const float bw = btn_->preferredWidth();
                       field_->bounds = {area.x, y, w - bw - 8, 36};
                       btn_->bounds = {area.x + w - bw, y, bw, 36};
                     }});
    if (status_->visible()) text(status_, 8);
    text(help_, 8);

    float heights = 0, margins = 0;
    for (const Item& i : items) {
      heights += i.height;
      margins += i.margin;
    }
    // Too much for the space: the gaps give way, down to 40 %; after that it scrolls.
    const float k = std::clamp((area.h - heights) / margins, 0.4f, 1.0f);
    const float total = heights + margins * k;
    float y = total <= area.h ? std::round(area.y + (area.h - total) * 0.5f) : area.y - scrollY;
    const float start = y;
    for (const Item& i : items) {
      y += std::floor(i.margin * k);
      i.place(y);
      y += i.height;
    }
    return total <= area.h ? area.h : y - start;
  }

 private:
  void submit() { svc_.vm->connectAddress(field_->text()); }

  HostServices& svc_;
  Label *title_, *lead_, *nearTitle_, *searching_, *none_, *notice_, *manTitle_, *status_, *help_;
  std::vector<NearbyRow*> rows_;
  size_t shown_ = 0;
  TextField* field_;
  Button* btn_;
};

class ConnectPage : public HostPage {
 public:
  explicit ConnectPage(HostServices& s) : HostPage(s) {
    back_ = addBack(*this, svc_);
    column_ = add<ConnectColumn>(svc_);
    refresh();
  }

  void refresh() override { column_->refresh(); }

 protected:
  float doLayout(const Rect& area, float) override {
    placeBack(*back_, area);
    const Rect column = cosmos::column(area);
    const bool low = cosmos::lowView(area);
    const float top = area.y + (low ? 4.0f : 7.0f);
    column_->bounds = {column.x, top, column.w + ConnectColumn::kBleed, area.bottom() - (low ? 4.0f : 11.0f) - top};
    return area.h;
  }

 private:
  Button* back_;
  ConnectColumn* column_;
};

}  // namespace

std::unique_ptr<HostPage> makeArrangePage(HostServices& s) { return std::make_unique<ArrangePage>(s); }
std::unique_ptr<HostPage> makeConnectPage(HostServices& s) { return std::make_unique<ConnectPage>(s); }

}  // namespace ed::host
