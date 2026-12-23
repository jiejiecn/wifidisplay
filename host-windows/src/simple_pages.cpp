// SPDX-License-Identifier: GPL-3.0-only
// Shared page helpers, layout map and the simple pages: 屏幕排列 / 连接 / 关于.
#include <algorithm>
#include <cmath>

#include "host_pages.h"

namespace ed::host {

using namespace ed::ui;

namespace {
TextStyle ts(float size, Color color, bool bold = false) {
  TextStyle s;
  s.size = size;
  s.color = color;
  s.bold = bold;
  return s;
}
}  // namespace

// ------------------------------------------------------------ shared helpers
PageHeader addPageHeader(Widget& page, const wchar_t* title, const wchar_t* subtitle) {
  PageHeader h;
  TextStyle t = ts(18, theme::textStrong, true);
  t.ellipsis = true;
  h.title = page.add<Label>(title, t);
  TextStyle s = ts(12, theme::muted);
  s.ellipsis = true;
  h.subtitle = page.add<Label>(subtitle, s);
  return h;
}

void layoutPageHeader(const PageHeader& h, const Rect& content) {
  h.title->bounds = {content.x, content.y, content.w, 22.0f};
  h.subtitle->bounds = {content.x, content.y + 24.0f, content.w, 16.0f};
}

float wrappedHeight(const std::wstring& text, const TextStyle& st, float width) {
  return measureTextEx(text, st, width).height;
}

Column makeColumn(const Rect& area, float scrollY) { return {area.x + 18.0f, area.y + 14.0f - scrollY, area.w - 36.0f}; }

// ------------------------------------------------------------- LayoutMap
void LayoutMap::paintSelf(Canvas& c) {
  c.fillRRect(bounds, 8, theme::surface3);
  c.pushClipRRect(bounds.inset(1), 7);
  Color gl = theme::accent.withAlpha(0.06f);
  for (float x = 0; x < bounds.w; x += 22.0f) c.fillRect(Rect{bounds.x + 1 + x, bounds.y + 1, 1.0f, bounds.h - 2}, gl);
  for (float y = 0; y < bounds.h; y += 22.0f) c.fillRect(Rect{bounds.x + 1, bounds.y + 1 + y, bounds.w - 2, 1.0f}, gl);

  if (!boxes.empty()) {
    paintBoxes(c);
    c.popClip();
    c.strokeRRect(bounds, 8, theme::border2);
    return;
  }

  // The monitors beside the main one reach 205 px (at scale 1) to each side of the centre.
  const float cx = bounds.cx(), cy = bounds.cy();
  const float s = std::max(0.1f, std::min({scale, (bounds.w - 16.0f) / 410.0f, (bounds.h - 12.0f) / 86.0f}));
  auto mon = [&](Rect r, const Mon& m, Color border, Color fill) {
    c.shadow(r, 6, 2, 6, Color::rgb(0x101828, 0.06f));
    c.fillRRect(r, 6, fill);
    c.strokeRRect(r, 6, border, 1.5f);
    TextStyle n = ts(11.5f, Color::rgb(0x2a3038));
    n.h = HAlign::Center;
    n.ellipsis = true;
    c.text(m.name, Rect{r.x + 4, r.cy() - 15.0f, r.w - 8, 16.0f}, n);
    TextStyle sm = ts(10.5f, theme::dim);
    sm.h = HAlign::Center;
    c.text(m.res, Rect{r.x, r.cy() + 1.0f, r.w, 14.0f}, sm);
  };
  if (!left.name.empty()) mon({cx - 87 * s - 110 * s, cy - 32 * s, 110 * s, 64 * s}, left, theme::purple, theme::purpleSoft);
  mon({cx - 77 * s, cy - 43 * s, 154 * s, 86 * s}, main, Color::rgb(0x9aa5b3), Color::rgb(0xf6f8fb));
  if (!right.name.empty()) mon({cx + 87 * s, cy - 35 * s, 118 * s, 70 * s}, right, theme::accent, theme::accentSoft);
  c.popClip();
  c.strokeRRect(bounds, 8, theme::border2);
}

// Every monitor at its place on the Windows desktop, scaled to fit.
void LayoutMap::paintBoxes(Canvas& c) const {
  int x1 = boxes[0].x, y1 = boxes[0].y, x2 = x1, y2 = y1, tallest = 1;
  for (const MonitorBox& b : boxes) {
    x1 = std::min(x1, b.x);
    y1 = std::min(y1, b.y);
    x2 = std::max(x2, b.x + b.w);
    y2 = std::max(y2, b.y + b.h);
    tallest = std::max(tallest, b.h);
  }
  const float wide = static_cast<float>(std::max(x2 - x1, 1)), high = static_cast<float>(std::max(y2 - y1, 1));
  const float s = std::max(0.0f, std::min({(bounds.w - 24.0f) / wide, (bounds.h - 20.0f) / high,
                                           96.0f * scale / static_cast<float>(tallest)}));
  const float x0 = bounds.cx() - wide * s * 0.5f, y0 = bounds.cy() - high * s * 0.5f;
  for (const MonitorBox& b : boxes) {
    const Rect r = Rect{x0 + static_cast<float>(b.x - x1) * s, y0 + static_cast<float>(b.y - y1) * s,
                        static_cast<float>(b.w) * s, static_cast<float>(b.h) * s}
                       .inset(2.0f);
    Color border = Color::rgb(0x9aa5b3), fill = Color::rgb(0xf6f8fb);
    if (b.kind == MonitorBox::Kind::Virtual1) border = theme::accent, fill = theme::accentSoft;
    if (b.kind == MonitorBox::Kind::Virtual2) border = theme::purple, fill = theme::purpleSoft;
    c.shadow(r, 6, 2, 6, Color::rgb(0x101828, 0.06f));
    c.fillRRect(r, 6, fill);
    c.strokeRRect(r, 6, border, 1.5f);
    TextStyle n = ts(11.5f, Color::rgb(0x2a3038));
    n.h = HAlign::Center;
    n.ellipsis = true;
    TextStyle sm = ts(10.5f, theme::dim);
    sm.h = HAlign::Center;
    sm.ellipsis = true;
    const bool both = r.h >= 36.0f;
    if (r.h >= 18.0f) c.text(b.name, Rect{r.x + 3, r.cy() - (both ? 15.0f : 8.0f), r.w - 6, 16.0f}, n);
    if (both) c.text(b.res, Rect{r.x + 3, r.cy() + 1.0f, r.w - 6, 14.0f}, sm);
  }
}

std::wstring arrangementText(const IHostViewModel& vm) {
  if (const auto card = vm.driverCard(); card.visible && !card.screensWork)
    return L"安装扩展屏组件后，连接的屏幕会成为独立的扩展屏；现在显示的是主屏画面。";
  return L"连上后，它会出现在 Windows 的显示设置里，可以像普通显示器一样拖动位置、调整方向和大小。";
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

// ------------------------------------------------------------ 屏幕排列
class ArrangePage : public HostPage {
 public:
  explicit ArrangePage(HostServices& s) : HostPage(s) {
    hdr_ = addPageHeader(*this, L"屏幕排列", L"连上后的屏幕会出现在 Windows 的显示设置里，位置和方向在那里调整");
    card_ = add<Card>();
    title_ = add<Label>(L"屏幕摆放示意", ts(13, theme::text, true));
    TextStyle ps = ts(12, theme::muted);
    ps.wrap = true;
    ps.lineHeight = 18.0f;
    ps.v = VAlign::Top;
    desc_ = add<Label>(L"", ps);
    tip_ = add<Label>(svc_.vm->live() ? L"右边示意图按 Windows 里的实际位置绘制。"
                                      : L"右边示意图按当前连接情况绘制，实际位置以 Windows 显示设置为准。",
                      ps);
    tip_->style.color = theme::dim;
    link_ = add<TextLink>(L"打开 Windows 显示设置 ↗", 12.0f, false);
    link_->onClicked = [this] {
      if (svc_.openDisplaySettings) svc_.openDisplaySettings();
    };
    map_ = add<LayoutMap>();
    map_->scale = 1.1f;
    refresh();
  }

  void refresh() override {
    desc_->text = arrangementText(*svc_.vm);
    setLayoutMap(*map_, *svc_.vm);
  }

 protected:
  float doLayout(const Rect& area, float scrollY) override {
    Column col = makeColumn(area, scrollY);
    layoutPageHeader(hdr_, {col.x, col.y, col.w, 0});
    float y = col.y + kHeaderStep;
    const float h = std::max(240.0f, area.bottom() - kPageBottom - (y + scrollY));
    card_->bounds = {col.x, y, col.w, h};
    constexpr float infoW = 184.0f;
    const float x = col.x + 17.0f;
    float ty = y + 17.0f;
    title_->bounds = {x, ty, infoW, 17.0f};
    ty += 25.0f;
    for (Label* l : {desc_, tip_}) {
      const float lh = std::ceil(wrappedHeight(l->text, l->style, infoW));
      l->bounds = {x, ty, infoW, lh};
      ty += lh + kPageGap;
    }
    link_->bounds = {x, ty, link_->preferredWidth(), 16.0f};
    map_->bounds = {x + infoW + 16.0f, y + 17.0f, col.w - 34.0f - infoW - 16.0f, h - 34.0f};
    return y + h + kPageBottom + scrollY - area.y;
  }

 private:
  PageHeader hdr_;
  Card* card_;
  Label *title_, *desc_, *tip_;
  TextLink* link_;
  LayoutMap* map_;
};

// ----------------------------------------------------------------- 连接
class NearbyRow : public Card {
 public:
  explicit NearbyRow(IHostViewModel& vm) {
    shadowOn = false;
    fill = theme::surface3;
    radius = 8;
    TextStyle name = ts(13, theme::textStrong, true);
    name.ellipsis = true;
    name_ = add<Label>(L"", name);
    status_ = add<Label>(L"", ts(11.5f, theme::ok));
    btn_ = add<Button>(L"", ButtonKind::Primary, true);
    btn_->onClicked = [this, &vm] { vm.activateNearby(id_); };
  }
  static constexpr float kHeight = 48.0f;
  void show(const NearbyScreen& n) {
    id_ = n.id;
    name_->text = n.name;
    status_->text = n.status;
    status_->style.color = n.available ? theme::ok : theme::muted;
    btn_->text = n.action;
    btn_->setVisible(!n.action.empty());
  }
  void layout() override {
    const float w = btn_->preferredWidth();
    btn_->bounds = {bounds.right() - 12 - w, bounds.cy() - 14, w, btn_->preferredHeight()};
    const float room = std::max(0.0f, btn_->bounds.x - bounds.x - 60);
    name_->bounds = {bounds.x + 52, bounds.y + 7, room, 18};
    status_->bounds = {bounds.x + 52, bounds.y + 26, room, 15};
  }
  void paintSelf(Canvas& c) override {
    Card::paintSelf(c);
    Rect tile{bounds.x + 10, bounds.cy() - 16, 32, 32};
    c.fillRRect(tile, 8, theme::accentSoft);
    c.strokeRRect(tile, 8, theme::accent.withAlpha(0.18f));
    drawIcon(c, Icon::Monitor, {tile.x + 7, tile.y + 7}, 18, theme::accent);
  }

 private:
  std::wstring id_;
  Label *name_, *status_;
  Button* btn_;
};

class ConnectPage : public HostPage {
 public:
  explicit ConnectPage(HostServices& s) : HostPage(s) {
    hdr_ = addPageHeader(*this, L"连接", L"找到附近的屏幕，或手动输入它显示的地址");
    nearCard_ = add<Card>();
    nearTitle_ = add<Label>(L"附近的屏幕", ts(13, theme::text, true));
    searching_ = add<Label>(L"正在查找附近的屏幕…", ts(12, theme::muted));
    searching_->style.h = HAlign::Right;
    none_ = add<Label>(L"没有找到屏幕，请确认两台设备在同一个网络", ts(12, theme::muted));
    notice_ = add<Label>(L"", ts(12, theme::danger));
    manCard_ = add<Card>();
    manTitle_ = add<Label>(L"手动输入地址", ts(13, theme::text, true));
    manDesc_ = add<Label>(L"找不到屏幕时，输入它上面显示的地址，例如 192.168.1.20", ts(12, theme::muted));
    field_ = add<TextField>();
    field_->placeholder = L"192.168.1.20";
    btn_ = add<Button>(L"连接", ButtonKind::Primary, false);
    TextStyle ss = ts(12, theme::muted);
    ss.wrap = true;
    ss.v = VAlign::Top;
    status_ = add<Label>(L"", ss);
    btn_->onClicked = [this] {
      if (svc_.vm->connectStatus().busy)
        svc_.vm->cancelConnect();
      else
        submit();
    };
    field_->onSubmit = [this] {
      if (!svc_.vm->connectStatus().busy) submit();
    };
    refresh();
  }

  void refresh() override {
    // Rows are only hidden, never destroyed: one of them may be handling the click that changed the list.
    const auto list = svc_.vm->nearby();
    while (rows_.size() < list.size()) rows_.push_back(add<NearbyRow>(*svc_.vm));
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
    status_->text = status.message;
    status_->style.color = status.failed ? theme::danger : theme::muted;
    invalidate();
  }

 protected:
  float doLayout(const Rect& area, float scrollY) override {
    Column col = makeColumn(area, scrollY);
    layoutPageHeader(hdr_, {col.x, col.y, col.w, 0});
    float y = col.y + kHeaderStep;
    const float x = col.x + 17.0f, w = col.w - 34.0f;
    float inner = 40.0f;  // below the title
    nearTitle_->bounds = {x, y + 13, 200, 18};
    searching_->bounds = {x + w - 240, y + 13, 240, 18};
    if (shown_ == 0) {
      none_->bounds = {x, y + 37, w, 16};
      inner = 66.0f;
    }
    for (size_t i = 0; i < shown_; ++i) {
      rows_[i]->bounds = {x, y + inner, w, NearbyRow::kHeight};
      inner += NearbyRow::kHeight + 8.0f;
    }
    if (shown_ != 0) inner += 8.0f;
    if (notice_->visible()) {
      notice_->bounds = {x, y + inner - 6.0f, w, 16};
      inner += 20.0f;
    }
    nearCard_->bounds = {col.x, y, col.w, inner};
    y += inner + kPageGap;
    const float sh = status_->text.empty() ? 0.0f : std::ceil(wrappedHeight(status_->text, status_->style, w));
    const float mh = 105.0f + (sh > 0 ? sh + 8.0f : 0.0f);
    manCard_->bounds = {col.x, y, col.w, mh};
    manTitle_->bounds = {x, y + 13, 300, 18};
    manDesc_->bounds = {x, y + 35, w, 16};
    field_->bounds = {x, y + 59, 300, 30};
    float bw = btn_->preferredWidth();
    btn_->bounds = {x + 300 + kPageGap, y + 59, bw, btn_->preferredHeight()};
    status_->bounds = {x, y + 97, w, sh};
    y += mh;
    return y + kPageBottom + scrollY - area.y;
  }

 private:
  void submit() { svc_.vm->connectAddress(field_->text()); }

  PageHeader hdr_;
  Card *nearCard_, *manCard_;
  Label *nearTitle_, *searching_, *none_, *notice_, *manTitle_, *manDesc_, *status_;
  std::vector<NearbyRow*> rows_;
  size_t shown_ = 0;
  TextField* field_;
  Button* btn_;
};

// ----------------------------------------------------------------- 关于
class AboutCard : public Card {
 public:
  explicit AboutCard(const std::wstring& version) : version_(version) {}

  float preferredHeight(float width) const {
    return 17 + 48 + 14 + 12 + textHeight(width - 34) + 12 + 12 + 18 + 16;
  }

  void paintSelf(Canvas& c) override {
    Card::paintSelf(c);
    const float x = bounds.x + 17, w = bounds.w - 34;
    Rect logo{x, bounds.y + 17, 48, 48};
    c.appIcon(logo);
    c.text(L"无线扩展屏", Rect{logo.right() + 14, logo.y + 3, 400, 24}, ts(18, theme::textStrong, true));
    c.text(L"电脑端 · 版本 " + version_, Rect{logo.right() + 14, logo.y + 29, 400, 17}, ts(12, theme::muted));
    float y = logo.bottom() + 14;
    c.fillRect(Rect{x, y, w, 1}, theme::border);
    const float th = textHeight(w);
    c.text(kAbout, Rect{x, y + 12, w, th}, textStyle());
    y += 12 + th + 12;
    c.fillRect(Rect{x, y, w, 1}, theme::border);
    c.text(L"本软件以 GPL-3.0 许可证开源", Rect{x, y + 12, w, 18}, ts(12, Color::rgb(0x22272e)));
  }

 private:
  static constexpr const wchar_t* kAbout =
      L"通过局域网，把另一台设备变成这台电脑的扩展屏，像普通显示器一样使用。只传画面，不传声音，也不控制这台电脑。";
  static TextStyle textStyle() {
    TextStyle s = ts(12, theme::muted);
    s.wrap = true;
    s.lineHeight = 20;
    s.v = VAlign::Top;
    return s;
  }
  static float textHeight(float width) { return std::ceil(wrappedHeight(kAbout, textStyle(), width)); }

  std::wstring version_;
};

// 开机自动启动.
class AutostartCard : public Card {
 public:
  static constexpr float kHeight = 62.0f;
  explicit AutostartCard(IHostViewModel& vm) : vm_(vm) {
    title_ = add<Label>(L"开机自动启动", ts(12.5f, Color::rgb(0x1e232a)));
    help_ = add<Label>(L"登录 Windows 后自动打开本软件，最小化在任务栏里", ts(11, theme::dim));
    toggle_ = add<Toggle>();
    toggle_->onChanged = [this](bool on) {
      vm_.setAutostart(on);
      refresh();  // shows what the system took
    };
  }
  void refresh() {
    toggle_->value = vm_.autostart();
    invalidate();
  }
  void layout() override {
    const float x = bounds.x + 17, w = bounds.w - 34;
    title_->bounds = {x, bounds.y + 13, w - Toggle::kWidth - 12, 18};
    help_->bounds = {x, bounds.y + 33, w - Toggle::kWidth - 12, 15};
    toggle_->bounds = {x + w - Toggle::kWidth, bounds.cy() - Toggle::kHeight * 0.5f, Toggle::kWidth, Toggle::kHeight};
  }

 private:
  IHostViewModel& vm_;
  Label *title_, *help_;
  Toggle* toggle_;
};

class AboutPage : public HostPage {
 public:
  explicit AboutPage(HostServices& s) : HostPage(s) {
    hdr_ = addPageHeader(*this, L"关于", L"版本信息与许可证");
    card_ = add<AboutCard>(svc_.vm->appVersion());
    autostart_ = add<AutostartCard>(*svc_.vm);
  }

  void refresh() override { autostart_->refresh(); }

 protected:
  float doLayout(const Rect& area, float scrollY) override {
    Column col = makeColumn(area, scrollY);
    layoutPageHeader(hdr_, {col.x, col.y, col.w, 0});
    float y = col.y + kHeaderStep;
    const float h = card_->preferredHeight(col.w);
    card_->bounds = {col.x, y, col.w, h};
    y += h + kPageGap;
    autostart_->bounds = {col.x, y, col.w, AutostartCard::kHeight};
    return y + AutostartCard::kHeight + kPageBottom + scrollY - area.y;
  }

 private:
  PageHeader hdr_;
  AboutCard* card_;
  AutostartCard* autostart_;
};

}  // namespace

std::unique_ptr<HostPage> makeArrangePage(HostServices& s) { return std::make_unique<ArrangePage>(s); }
std::unique_ptr<HostPage> makeConnectPage(HostServices& s) { return std::make_unique<ConnectPage>(s); }
std::unique_ptr<HostPage> makeAboutPage(HostServices& s) { return std::make_unique<AboutPage>(s); }

}  // namespace ed::host
