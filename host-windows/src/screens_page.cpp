// SPDX-License-Identifier: GPL-3.0-only
// The main view (mockups v7/01~03): beside the illustration this computer's name and state at the top, then the
// driver card, one row per screen and 添加屏幕. What one screen streams is set in its dialog.
#include <algorithm>
#include <cmath>
#include <map>

#include "ed/ui/window.h"
#include "host_pages.h"

namespace ed::host {

using namespace ed::ui;
using cosmos::cut;
using cosmos::textHeight;
using cosmos::ts;
using cosmos::wrapped;

namespace {

constexpr float kBleed = 9.0f;  // the list is this much wider than the column: room for its scroll indicator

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
  bool divider = false;  // a line above: every row but the first
  bool compact = false;  // less room above and below

  void show(const ScreenInfo& s) {
    const bool connected = s.state == ScreenState::Connected;
    const bool idle = s.state == ScreenState::Disconnected;
    const bool again = s.state == ScreenState::Reconnecting;
    icon_ = s.typeLabel.find(L"Windows") != std::wstring::npos ? Icon::Laptop : Icon::Tv;
    name_->text = s.name;
    status_->on = connected;
    status_->busy = !connected && !idle;
    if (connected) {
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
    action_->kind = idle ? ButtonKind::Primary : ButtonKind::Default;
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
    if (divider) c.fillRect(Rect{bounds.x, bounds.y, bounds.w, 1}, theme::border);
    const float top = bounds.y + (divider ? 1.0f : 0.0f) - (compact ? 6.0f : 0.0f);
    drawIcon(c, icon_, {bounds.x, top + 23}, 26, Color::rgb(0xbdcadf), 1.6f);
  }

 private:
  static constexpr float kIndent = 36.0f;
  float head() const { return compact ? 49.0f : 55.0f; }  // down to the end of the status line
  float sayGap() const { return compact ? 6.0f : 10.0f; }

  HostServices& svc_;
  int id_;
  Icon icon_ = Icon::Tv;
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
    const auto list = svc_.vm->screens();
    order_.clear();
    for (const auto& s : list) {
      // Rows of removed screens are only hidden: one of them may be handling the click that removed it.
      auto& row = rows_[s.id];
      if (!row) row = add<ScreenRow>(svc_, s.id);
      order_.push_back(row);
    }
    for (auto& [id, row] : rows_) row->setVisible(std::find(order_.begin(), order_.end(), row) != order_.end());
    for (std::size_t i = 0; i < list.size(); ++i) {
      order_[i]->divider = i != 0;
      order_[i]->show(list[i]);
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

 protected:
  float doLayout(const Rect& area, float scrollY) override {
    const float w = area.w - kBleed;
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
      for (ScreenRow* r : order_) fixed += r->preferredHeight(w);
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
      widget->bounds = {area.x, y, width, height};
      y += height;
    };
    place(title_, 0, textHeight(title_->text, title_->style, w), w);
    if (lead_->visible()) place(lead_, 6, textHeight(lead_->text, lead_->style, w), w);
    if (driver_->visible()) place(driver_, 14, driver_->preferredHeight(w), w);
    float margin = 10;
    for (ScreenRow* r : order_) {
      place(r, margin, r->preferredHeight(w), w);
      margin = 0;
    }
    place(add_, empty ? 26.0f : 12.0f, addHeight, empty ? add_->preferredWidth() : w);
    return total <= area.h ? area.h : y - start;
  }

 private:
  HostServices& svc_;
  Label *title_, *lead_;
  DriverCard* driver_;
  Button* add_;
  std::map<int, ScreenRow*> rows_;  // by screen id
  std::vector<ScreenRow*> order_;   // the visible ones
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
    int connected = 0;
    for (const auto& s : svc_.vm->screens()) connected += s.state == ScreenState::Connected ? 1 : 0;
    head_->name->text = svc_.vm->computerName();
    head_->status->on = connected > 0;
    head_->status->text = connected > 0 ? std::to_wstring(connected) + L" 台屏幕已连接" : L"没有连接屏幕";
    list_->refresh();
  }

 protected:
  float doLayout(const Rect& area, float) override {
    const Rect column = cosmos::column(area);
    const bool low = cosmos::lowView(area);
    head_->bounds = {column.x, area.y + (low ? 5.0f : 11.0f), column.w, 40};
    const float top = area.y + (low ? 49.0f : 59.0f);
    list_->bounds = {column.x, top, column.w + kBleed, area.bottom() - (low ? 6.0f : 15.0f) - top};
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
