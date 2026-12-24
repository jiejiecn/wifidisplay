// SPDX-License-Identifier: GPL-3.0-only
// The main view (mockups v7/01~03): beside the illustration this computer's name and state at the top, then the
// driver card, one row per screen and 添加屏幕. What one screen streams is set in its dialog.
#include <algorithm>
#include <cmath>
#include <map>

#include "ed/ui/window.h"
#include "host_pages.h"
#include "screen_order.h"

namespace ed::host {

using namespace ed::ui;
using cosmos::cut;
using cosmos::textHeight;
using cosmos::ts;
using cosmos::wrapped;

namespace {

constexpr float kOut = 14.0f;   // the fill of a ready row reaches this far beyond the column, on both sides
constexpr float kGap = 4.0f;    // and keeps this much free above and below
constexpr float kShine = 15.0f;  // room for its outer glow beyond that; the scroll indicator is in it on the right
// How far the list is wider than the column, on each side.
constexpr float kSide = kOut + kShine;

// The CSS box-shadow 0 0 `blur` of a rounded box: outside of it only, so that a translucent fill stays as it is.
void glow(Canvas& c, const Rect& box, float radius, float blur, Color color) {
  constexpr int kSteps = 6;
  const float w = blur * 0.5f / kSteps;
  for (int i = 0; i < kSteps; ++i) {
    const float out = w * static_cast<float>(i + 1);
    const float fade = 1.0f - static_cast<float>(i) / kSteps;
    c.strokeRRect(box.inset(-out), radius + out, color.scaledAlpha(0.5f * fade), w);
  }
}

// ------------------------------------------------------------------------------ one screen
// Icon, name and state; 设置 and the connect button on the right; below, why the last connection ended.
class ScreenRow : public Widget {
 public:
  ScreenRow(HostServices& svc, int screenId) : svc_(svc), id_(screenId) {
    name_ = add<Label>(L"", cut(ts(15, theme::text, true)));
    status_ = add<cosmos::StatusLine>();
    say_ = add<Label>(L"", wrapped(12, theme::muted, 17.0f));
    gear_ = add<Button>(L"");
    gear_->icon = Icon::Sliders;
    gear_->iconSize = 16;
    gear_->color = cosmos::glyph;
    gear_->onClicked = [this] {
      if (svc_.openScreen) svc_.openScreen(id_);
    };
    action_ = add<Button>(L"");
    action_->onClicked = [this] {
      for (const auto& s : svc_.vm->screens())
        if (s.id == id_) {
          if (s.state == ScreenState::Disconnected)
            svc_.vm->connect(id_);
          else
            svc_.vm->disconnect(id_);
        }
      if (svc_.changed) svc_.changed();
    };
  }

  int screenId() const { return id_; }
  bool divider = false;  // room for a line above: every row but the first
  bool ruled = false;    // and it is drawn: not beside the fill of a ready row
  bool compact = false;  // less room above and below
  // Moving to a new place (ScreenList): where it belongs, how far from there it started, and where it was.
  float home = 0, offset = 0;
  std::optional<float> from;

  bool lit() const { return lit_; }
  bool pinging() const { return ping_ >= 0; }
  Rect pingArea() const { return status_->ringArea(); }
  void startPing() {
    ping_ = 0;
    showPing();
  }
  void stopPing() {
    ping_ = -1;
    showPing();
  }
  void advancePing(double seconds) {
    if (!pinging()) return;
    ping_ += seconds;
    if (!pingAt(ping_)) ping_ = -1;
    showPing();
  }
  // Puts the row that far of the way (0..1) from where it was to where it belongs.
  void slide(float progress) {
    bounds.y = home + offset * (1.0f - progress);
    layoutAll();
  }

  void show(const ScreenInfo& s) {
    const bool connected = s.state == ScreenState::Connected;
    const bool idle = s.state == ScreenState::Disconnected;
    const bool again = s.state == ScreenState::Reconnecting;
    icon_ = s.typeLabel.find(L"Windows") != std::wstring::npos ? Icon::Laptop : Icon::Tv;
    name_->text = s.name;
    status_->on = connected;
    status_->busy = !connected && !idle;
    lit_ = canConnect(s);
    status_->hollow = lit_;
    if (lit_) {
      status_->text = s.error.empty() ? L"在线，可以直接连接" : L"在线";
    } else if (connected) {
      status_->text = L"已连接";
    } else if (!idle) {
      status_->text = again ? L"正在重新连接" : L"正在连接…";
    } else {
      // "已配对 · 上次连接 …" loses its first part; a screen that is not paired keeps its address.
      std::wstring rest = s.subtitle;
      const std::wstring paired = L"已配对";
      if (rest.rfind(paired, 0) == 0)
        rest.erase(0, paired.size());
      else if (!rest.empty())
        rest = L" · " + rest;
      status_->text = L"未连接" + rest;
    }
    say_->text = s.error.empty() ? s.note : s.error;
    say_->style.color = s.error.empty() ? theme::muted : theme::danger;
    say_->setVisible(!say_->text.empty());
    action_->text = connected || again ? L"断开连接" : !idle ? L"取消" : s.needsPairing ? L"配对" : L"连接";
    action_->kind = idle && (lit_ || s.needsPairing) ? ButtonKind::Primary : ButtonKind::Default;
  }

  float preferredHeight(float width) const {
    float h = head() + (divider ? 1.0f : 0.0f);
    if (say_->visible()) h += sayGap() + textHeight(say_->text, say_->style, width - kIndent) + (compact ? 8.0f : 14.0f);
    return std::max(compact ? 58.0f : 72.0f, h);
  }

  void layout() override {
    const float top = bounds.y + (divider ? 1.0f : 0.0f);
    const float lift = compact ? 6.0f : 0.0f;
    action_->bounds = {bounds.right() - 92, top + 20 - lift, 92, 32};
    gear_->bounds = {bounds.right() - 132, top + 20 - lift, 32, 32};
    const float x = bounds.x + kIndent, w = gear_->bounds.x - 10 - x;
    name_->bounds = {x, top + 16 - lift, w, 20};
    status_->bounds = {x, top + 39 - lift, w, 16};
    const float room = bounds.w - kIndent;
    say_->bounds = {x, top + head() + sayGap(), room,
                    say_->visible() ? textHeight(say_->text, say_->style, room) : 0.0f};
  }

  void paintSelf(Canvas& c) override {
    if (ruled) c.fillRect(Rect{bounds.x, bounds.y, bounds.w, 1}, theme::border);
    const float top = bounds.y + (divider ? 1.0f : 0.0f) - (compact ? 6.0f : 0.0f);
    drawIcon(c, icon_, {bounds.x, top + 23}, 26, lit_ ? cosmos::lit : Color::rgb(0xbdcadf), 1.6f);
    if (action_->kind == ButtonKind::Primary)
      glow(c, action_->bounds, theme::buttonRadius, 18, Color::rgb(0x7cffe3, 0.2f));
  }

 private:
  static constexpr float kIndent = 36.0f;
  float head() const { return compact ? 49.0f : 55.0f; }  // down to the end of the status line
  float sayGap() const { return compact ? 6.0f : 10.0f; }
  void showPing() {
    const std::optional<Ping> p = pinging() ? pingAt(ping_) : std::nullopt;
    status_->ringScale = p ? p->scale : 1.0f;
    status_->ringOpacity = p ? p->opacity : 0.0f;
  }

  HostServices& svc_;
  int id_;
  Icon icon_ = Icon::Tv;
  bool lit_ = false;  // online, can be connected to
  double ping_ = -1;  // seconds since it became ready, while the ring spreads
  Label *name_, *say_;
  cosmos::StatusLine* status_;
  Button *gear_, *action_;
};

// ------------------------------------------------------------------------------ driver card
// 还差一步：安装扩展屏组件.
class DriverCard : public Widget {
 public:
  explicit DriverCard(HostServices& svc) {
    title_ = add<Label>(L"", cut(ts(13, theme::text, true)));
    text_ = add<Label>(L"", wrapped(12, theme::muted, 17.0f));
    button_ = add<Button>(L"安装", ButtonKind::Primary);
    button_->paddingX = 20;
    button_->outline = 0;
    button_->onClicked = [&svc] {
      svc.vm->installDriver();
      if (svc.changed) svc.changed();
    };
  }
  void show(const DriverCardState& s) {
    setVisible(s.visible);
    title_->text = s.title;
    text_->text = s.text;
    text_->style.color = s.failed ? theme::danger : theme::muted;
    button_->text = s.button;
    button_->setVisible(!s.button.empty());
    button_->enabled = !s.busy;
  }
  float preferredHeight(float width) const {
    return textHeight(text_->text, text_->style, textWidth(width)) + (button_->visible() ? 89.0f : 49.0f);
  }
  void layout() override {
    const float x = bounds.x + 45, w = textWidth(bounds.w);
    const float th = textHeight(text_->text, text_->style, w);
    title_->bounds = {x, bounds.y + 13, w, 18};
    text_->bounds = {x, bounds.y + 34, w, th};
    button_->bounds = {x, bounds.y + 34 + th + 10, button_->preferredWidth(), button_->preferredHeight()};
  }
  void paintSelf(Canvas& c) override {
    c.fillRRect(bounds, 16, theme::accent.withAlpha(0.05f));
    c.strokeRRect(bounds, 16, theme::accent.withAlpha(0.25f));
    drawIcon(c, Icon::Info, {bounds.x + 15, bounds.y + 14}, 20, cosmos::lit, 1.8f);
  }

 private:
  static float textWidth(float width) { return width - 45.0f - 15.0f; }
  Label *title_, *text_;
  Button* button_;
};

// ------------------------------------------------------------------------------ the list
// Everything below the head: centred in the height there is; when that is too little the gaps give way, and after
// them it scrolls.
class ScreenList : public Page {
 public:
  explicit ScreenList(HostServices& svc) : svc_(svc) {
    title_ = add<Label>(L"", wrapped(28, theme::text, 38.0f, true));
    lead_ = add<Label>(L"在另一台设备上打开显示端，然后点「添加屏幕」找到它", wrapped(14, theme::muted, 23.0f));
    driver_ = add<DriverCard>(svc_);
    add_ = add<Button>(L"添加屏幕");
    add_->icon = Icon::Plus;
    add_->iconSize = 17;
    add_->iconStroke = 2;
    add_->onClicked = [this] {
      if (svc_.navigate) svc_.navigate(PageId::Connect);
    };
  }

  void refresh() {
    const auto saved = svc_.vm->screens();
    const std::vector<int> before = shownIds();
    const auto sorted = screenOrder(saved);
    const auto ids = pointerOnRows() ? keptOrder(before, saved) : sorted;
    held_ = ids != sorted;
    const bool animate = svc_.canAnimate && svc_.canAnimate();
    if (animate && reordered(before, ids)) {
      for (ScreenRow* r : order_) r->from = r->bounds.y;
      slide_ = 0;
    }
    const auto list = inOrder(saved, ids);
    order_.clear();
    for (const auto& s : list) {
      // Rows of removed screens are only hidden: one of them may be handling the click that removed it.
      auto& row = rows_[s.id];
      if (!row) row = add<ScreenRow>(svc_, s.id);
      order_.push_back(row);
    }
    for (auto& [id, row] : rows_) {
      const bool shown = std::find(order_.begin(), order_.end(), row) != order_.end();
      row->setVisible(shown);
      if (!shown) {
        row->offset = 0;
        row->from.reset();
        row->stopPing();
      }
    }
    for (std::size_t i = 0; i < list.size(); ++i) {
      ScreenRow& row = *order_[i];
      const bool was = row.lit();
      const bool known = std::find(before.begin(), before.end(), list[i].id) != before.end();
      row.show(list[i]);
      row.divider = i != 0;
      row.ruled = i != 0 && !row.lit() && !order_[i - 1]->lit();
      if (!row.lit() || !animate)
        row.stopPing();
      else if (known && !was)
        row.startPing();
    }
    const bool empty = list.empty();
    title_->text = empty ? L"还没有连接过屏幕" : L"我的屏幕";
    lead_->setVisible(empty);
    driver_->show(svc_.vm->driverCard());
    add_->kind = empty ? ButtonKind::Primary : ButtonKind::Default;
    add_->fontSize = empty ? 15.0f : 14.0f;
    add_->height = empty ? 44.0f : 46.0f;
    add_->line = empty ? std::nullopt : std::optional<Color>(Color::rgb(0xffffff, 0.22f));
    add_->paddingX = 26;
    add_->outline = empty ? 0.0f : 1.0f;
  }

  // Sorts anew once the pointer is off the rows.
  void pointerMoved() {
    if (!held_ || pointerOnRows()) return;  // every move of the mouse comes here
    refresh();
    layoutAll();
    invalidate();
  }

  bool moving() const {
    return slide_ >= 0 || std::any_of(order_.begin(), order_.end(), [](const ScreenRow* r) { return r->pinging(); });
  }
  void advance(double seconds) {
    for (ScreenRow* r : order_) r->advancePing(seconds);
    if (slide_ < 0) return;
    slide_ += seconds;
    for (ScreenRow* r : order_) r->slide(slideProgress(slide_));
    if (slide_ >= kSlideSeconds) endSlide();
  }
  void settle() {
    for (ScreenRow* r : order_) {
      r->stopPing();
      if (slide_ >= 0) r->slide(1.0f);
    }
    endSlide();
  }
  std::vector<Rect> movingAreas() const {
    if (slide_ >= 0) return {bounds};
    std::vector<Rect> areas;
    for (const ScreenRow* r : order_)
      if (r->pinging()) areas.push_back(r->pingArea());
    return areas;
  }

  void layout() override {
    Page::layout();
    for (ScreenRow* r : order_) r->from.reset();
  }

  // The fills of the ready rows lie under all rows, so that a row sliding past is not hidden by one.
  void paintSelf(Canvas& c) override {
    for (const ScreenRow* r : order_) {
      if (!r->lit()) continue;
      const Rect box = r->bounds.inset(-kOut, 0, -kOut, 0);
      glow(c, box, 18, 26, cosmos::lit.withAlpha(0.08f));
      c.fillRRectGradient(box, 18, cosmos::lit.withAlpha(0.14f), cosmos::lit.withAlpha(0.05f), 90);
      c.strokeRRect(box, 18, cosmos::lit.withAlpha(0.35f));
    }
  }

 protected:
  float doLayout(const Rect& area, float scrollY) override {
    const float x = area.x + kSide;
    const float w = area.w - 2 * kSide;
    const bool empty = order_.empty();
    float addHeight = add_->preferredHeight();
    for (ScreenRow* r : order_) r->compact = false;

    float fixed = 0, gaps = 0;  // heights and the margins between the blocks
    const auto measure = [&] {
      fixed = textHeight(title_->text, title_->style, w) + addHeight;
      gaps = empty ? 26.0f : 12.0f;
      if (lead_->visible()) {
        fixed += textHeight(lead_->text, lead_->style, w);
        gaps += 6;
      }
      if (driver_->visible()) {
        fixed += driver_->preferredHeight(w);
        gaps += 14;
      }
      if (!empty) gaps += 10;
      for (ScreenRow* r : order_) {
        fixed += r->preferredHeight(w);
        if (r->lit()) gaps += 2 * kGap;
      }
    };
    measure();
    if (fixed + gaps > area.h && !empty) {
      addHeight = std::max(38.0f, addHeight - (fixed + gaps - area.h));
      measure();
    }
    const auto squeezed = [&] { return gaps > 0 ? std::clamp((area.h - fixed) / gaps, 0.4f, 1.0f) : 1.0f; };
    if (fixed + gaps * 0.4f > area.h) {
      for (ScreenRow* r : order_) r->compact = true;
      measure();
    }
    const float k = squeezed();
    const float total = fixed + gaps * k;
    float y = total <= area.h ? std::round(area.y + (area.h - total) * 0.5f) : area.y - scrollY;
    const float start = y;

    const auto place = [&](Widget* widget, float margin, float height, float width) {
      y += std::floor(margin * k);
      widget->bounds = {x, y, width, height};
      y += height;
    };
    place(title_, 0, textHeight(title_->text, title_->style, w), w);
    if (lead_->visible()) place(lead_, 6, textHeight(lead_->text, lead_->style, w), w);
    if (driver_->visible()) place(driver_, 14, driver_->preferredHeight(w), w);
    float margin = 10;
    for (ScreenRow* r : order_) {
      const float gap = r->lit() ? kGap : 0.0f;
      place(r, margin + gap, r->preferredHeight(w), w);
      margin = gap;
      r->home = r->bounds.y;
      if (r->from) r->offset = *r->from - r->home;
      if (slide_ >= 0) r->bounds.y += r->offset * (1.0f - slideProgress(slide_));
    }
    place(add_, (empty ? 26.0f : 12.0f) + (empty ? 0.0f : margin), addHeight, empty ? add_->preferredWidth() : w);
    return total <= area.h ? area.h : y - start;
  }

 private:
  std::vector<int> shownIds() const {
    std::vector<int> ids;
    for (const ScreenRow* r : order_) ids.push_back(r->screenId());
    return ids;
  }
  // Over the part of the list that the rows take, fills included.
  bool pointerOnRows() const {
    if (order_.empty() || !svc_.pointer) return false;
    const std::optional<Point> at = svc_.pointer();
    if (!at || !bounds.contains(*at)) return false;
    float top = order_.front()->bounds.y, bottom = order_.front()->bounds.bottom();
    for (const ScreenRow* r : order_) {
      top = std::min(top, r->bounds.y);
      bottom = std::max(bottom, r->bounds.bottom());
    }
    const Rect& r = order_.front()->bounds;
    return Rect{r.x - kOut, top, r.w + 2 * kOut, bottom - top}.contains(*at);
  }
  void endSlide() {
    slide_ = -1;
    for (ScreenRow* r : order_) r->offset = 0;
  }

  HostServices& svc_;
  Label *title_, *lead_;
  DriverCard* driver_;
  Button* add_;
  std::map<int, ScreenRow*> rows_;  // by screen id
  std::vector<ScreenRow*> order_;   // the visible ones, as shown
  bool held_ = false;               // not sorted: the pointer was on the rows
  double slide_ = -1;               // seconds since rows changed places, while they slide
};

// ------------------------------------------------------------------------------ the page
class ScreensPage : public HostPage {
 public:
  explicit ScreensPage(HostServices& s) : HostPage(s) {
    head_ = add<cosmos::HeadBar>(Icon::Laptop, [this] {
      if (svc_.openSettings) svc_.openSettings();
    });
    arrange_ = add<Button>(L"调整屏幕位置", ButtonKind::Ghost);
    arrange_->icon = Icon::Arrange;
    arrange_->iconSize = 19;
    arrange_->iconStroke = 1.6f;
    arrange_->fontSize = 14;
    arrange_->height = 34;
    arrange_->onClicked = [this] {
      if (svc_.navigate) svc_.navigate(PageId::Arrange);
    };
    list_ = add<ScreenList>(svc_);
    refresh();
  }

  void refresh() override {
    int connected = 0, ready = 0;
    for (const auto& s : svc_.vm->screens()) {
      connected += s.state == ScreenState::Connected ? 1 : 0;
      ready += canConnect(s) ? 1 : 0;
    }
    head_->name->text = svc_.vm->computerName();
    head_->status->on = connected > 0;
    head_->status->hollow = connected == 0 && ready > 0;
    head_->status->text = connected > 0  ? std::to_wstring(connected) + L" 台屏幕已连接"
                          : ready > 0    ? std::to_wstring(ready) + L" 台屏幕在线，可以连接"
                                         : L"没有连接屏幕";
    list_->refresh();
  }

  void pointerMoved() override { list_->pointerMoved(); }
  bool moving() const override { return list_->moving(); }
  void advance(double seconds) override { list_->advance(seconds); }
  void settle() override { list_->settle(); }
  std::vector<Rect> movingAreas() const override { return list_->movingAreas(); }

 protected:
  float doLayout(const Rect& area, float) override {
    const Rect column = cosmos::column(area);
    const bool low = cosmos::lowView(area);
    head_->bounds = {column.x, area.y + (low ? 5.0f : 11.0f), column.w, 40};
    const float top = area.y + (low ? 49.0f : 59.0f);
    list_->bounds = {column.x - kSide, top, column.w + 2 * kSide,
                     area.bottom() - (low ? 6.0f : 15.0f) - top};
    // Under the illustration, wherever that is.
    if (const Window* w = window()) {
      const auto at = cosmos::artPlace(w->logicalSize(), 231, 467);
      const float bw = arrange_->preferredWidth();
      arrange_->bounds = {std::round(at.x - bw * 0.5f), std::round(at.y - 17), bw, arrange_->preferredHeight()};
    }
    return area.h;
  }

 private:
  cosmos::HeadBar* head_;
  Button* arrange_;
  ScreenList* list_;
};

}  // namespace

std::unique_ptr<HostPage> makeScreensPage(HostServices& s) { return std::make_unique<ScreensPage>(s); }

}  // namespace ed::host
