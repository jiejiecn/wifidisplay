// SPDX-License-Identifier: GPL-3.0-only
// Page 屏幕 (mockup 01): the driver card and the device cards.
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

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

struct ResOption {
  int w, h;
  const wchar_t* tag;
};
const ResOption kRes[] = {{1280, 720, L"高清"}, {1920, 1080, L"全高清"}, {2560, 1440, L"2K"}, {3840, 2160, L"4K"}};
const auto& kFps = ed::codec::kFrameRates;

std::wstring resText(const ResOption& r) {
  return std::to_wstring(r.w) + L" × " + std::to_wstring(r.h) + L"（" + r.tag + L"）";
}

const wchar_t* encoderText(ed::codec::EncoderKind k) {
  using ed::codec::EncoderKind;
  switch (k) {
    case EncoderKind::Auto:
      break;
    case EncoderKind::Nvenc:
      return L"NVIDIA 硬件编码";
    case EncoderKind::Qsv:
      return L"Intel 硬件编码";
    case EncoderKind::Amf:
      return L"AMD 硬件编码";
    case EncoderKind::SystemHardware:
      return L"系统硬件编码";
    case EncoderKind::Software:
      return L"软件编码";
  }
  return L"自动（推荐）";
}

// "正在查找附近的屏幕…" with a blue dot.
class SearchHint : public Widget {
 public:
  void paintSelf(Canvas& c) override {
    TextStyle st = ts(12, theme::muted);
    float tw = std::ceil(measureText(text, st).w);
    float x = bounds.right() - tw;
    c.text(text, Rect{x, bounds.y, tw + 2, bounds.h}, st);
    c.fillEllipse({x - 6 - 3.5f, bounds.cy()}, 3.5f, 3.5f, theme::accent);
  }
  std::wstring text = L"正在查找附近的屏幕…";
};

// ------------------------------------------------------------- DeviceCard
// Head row (icon, name, tag, sub line | pill, buttons, links), the error line when there is one, the three main
// settings and, expanded, the advanced ones.
class DeviceCard : public Card {
 public:
  DeviceCard(HostServices& svc, int screenId, size_t index, std::function<void()> relayoutPage)
      : svc_(svc), id_(screenId), index_(index), relayoutPage_(std::move(relayoutPage)) {
    TextStyle name = ts(14, theme::textStrong, true);
    name.ellipsis = true;
    nameLabel_ = add<Label>(L"", name);
    tag_ = add<Tag>(L"");
    TextStyle sub = ts(11.5f, theme::muted);
    sub.ellipsis = true;
    subLabel_ = add<Label>(L"", sub);
    TextStyle err = ts(11.5f, theme::danger);
    err.wrap = true;
    err.v = VAlign::Top;
    errorLabel_ = add<Label>(L"", err);
    pill_ = add<Pill>(L"", PillKind::Idle);
    btnApply_ = add<Button>(L"应用更改", ButtonKind::Default, true);
    btnApply_->setVisible(false);
    btnConnect_ = add<Button>(L"", ButtonKind::Default, true);
    more_ = add<TextLink>(L"更多设置", 12.0f, true);
    remove_ = add<TextLink>(L"删除", 12.0f, false);
    remove_->setVisible(false);
    remove_->onClicked = [this] {
      svc_.vm->remove(id_);
      if (relayoutPage_) relayoutPage_();
    };

    labRes_ = add<Label>(L"分辨率", ts(11.5f, theme::muted));
    labFps_ = add<Label>(L"流畅度", ts(11.5f, theme::muted));
    labSpeed_ = add<Label>(L"占用网速", ts(11.5f, theme::muted));
    ddRes_ = add<Dropdown>();
    for (const auto& r : kRes) ddRes_->items.push_back(resText(r));
    ddFps_ = add<Dropdown>();
    for (int f : kFps) ddFps_->items.push_back(std::to_wstring(f) + L" 帧/秒");
    slider_ = add<Slider>();
    slider_->captionLeft = L"更省网速";
    slider_->captionRight = L"更清晰";

    // advanced section
    labGpu_ = add<Label>(L"使用显卡", ts(11.5f, theme::muted));
    labEnc_ = add<Label>(L"编码器", ts(11.5f, theme::muted));
    ddGpu_ = add<Dropdown>();
    ddGpu_->ellipsis = true;
    ddGpu_->popupMinWidth = 260.0f;
    ddEnc_ = add<Dropdown>();
    ddEnc_->ellipsis = true;
    ddEnc_->popupMinWidth = 170.0f;
    encoderHelp_ = add<Label>(L"", ts(11, theme::dim));
    encTitle_ = add<Label>(L"视频加密", ts(12.5f, Color::rgb(0x1e232a)));
    encHelp_ = add<Label>(L"加密后更安全，会略微增加电脑负担", ts(11, theme::dim));
    tgEnc_ = add<Toggle>();
    setAdvancedVisible(false);

    ddRes_->onChanged = ddFps_->onChanged = [this](int) { controlsChanged(); };
    slider_->onChanged = [this](float) { controlsChanged(); };
    tgEnc_->onChanged = [this](bool) { controlsChanged(); };
    ddGpu_->onChanged = ddEnc_->onChanged = [this](int) {
      showEncoders(selectedEncoder());
      controlsChanged();
    };
    more_->onClicked = [this] {
      setExpanded(!expanded_);
      if (relayoutPage_) relayoutPage_();
    };
    btnConnect_->onClicked = [this] {
      apply();
      for (const auto& s : svc_.vm->screens())
        if (s.id == id_) {
          if (s.state == ScreenState::Disconnected)
            svc_.vm->connect(id_);
          else
            svc_.vm->disconnect(id_);
        }
      refresh();
      if (relayoutPage_) relayoutPage_();
    };
    btnApply_->onClicked = [this] {
      apply();
      if (relayoutPage_) relayoutPage_();
    };
    refresh();
  }

  float preferredHeight(float width) const {
    float h = 118.0f;
    if (expanded_) h = toggleBelow(width - 2 * kPadX) ? 242.0f : 204.0f;
    return h + errorHeight(width - 2 * kPadX);
  }

  void setExpanded(bool on) {
    expanded_ = on;
    more_->chevronDown = !on;
    setAdvancedVisible(on);
    invalidate();
  }

  void setPendingMbps(float mbps) { slider_->setValue(mbps); }

  void refresh() {
    for (const auto& s : svc_.vm->screens()) {
      if (s.id != id_) continue;
      const bool connected = s.state == ScreenState::Connected;
      const bool idle = s.state == ScreenState::Disconnected;
      nameLabel_->text = s.name;
      tag_->text = s.typeLabel;
      tag_->setVisible(!s.typeLabel.empty());
      subLabel_->text = s.subtitle;
      errorLabel_->text = s.error.empty() ? s.note : s.error;
      errorLabel_->style.color = s.error.empty() ? theme::muted : theme::danger;
      errorLabel_->setVisible(!errorLabel_->text.empty());
      const bool again = s.state == ScreenState::Reconnecting;
      pill_->text = connected ? L"已连接" : idle ? L"未连接" : again ? L"正在重新连接" : L"正在连接…";
      pill_->kind = connected ? PillKind::Ok : PillKind::Idle;
      ddRes_->dim = ddFps_->dim = !connected;
      connected_ = connected;
      btnConnect_->text = connected || again ? L"断开连接" : !idle ? L"取消" : s.needsPairing ? L"配对" : L"连接";
      btnConnect_->kind = idle ? ButtonKind::Primary : ButtonKind::Default;
      btnApply_->kind = connected ? ButtonKind::Primary : ButtonKind::Default;
      remove_->setVisible(s.removable);
      syncSettings(s);
      break;
    }
    controlsChanged();
  }

  void layout() override {
    const float T = bounds.y, L = bounds.x + kPadX, W = bounds.w - 2 * kPadX;

    // head row: the right group first, the left texts get what remains
    float x = L + W;
    const auto place = [&x](Widget* w, float width, float y, float h, float gapBefore) {
      x -= width;
      w->bounds = {x, y, width, h};
      x -= gapBefore;
    };
    if (remove_->visible()) place(remove_, remove_->preferredWidth(), T + 21.0f, 18.0f, 12.0f);
    place(more_, more_->preferredWidth(), T + 21.0f, 18.0f, 12.0f);
    place(btnConnect_, btnConnect_->preferredWidth(), T + 16.0f, btnConnect_->preferredHeight(), 8.0f);
    if (btnApply_->visible())
      place(btnApply_, btnApply_->preferredWidth(), T + 16.0f, btnApply_->preferredHeight(), 8.0f);
    place(pill_, pill_->preferredWidth(), T + 19.0f, 22.0f, 8.0f);

    const float tx = L + 42.0f;
    const float room = std::max(0.0f, x - tx);
    const float tagW = tag_->visible() ? tag_->preferredWidth() + 7.0f : 0.0f;
    const float nw = std::min(std::ceil(measureText(nameLabel_->text, nameLabel_->style).w) + 2.0f, room - tagW);
    nameLabel_->bounds = {tx, T + 13.0f, std::max(0.0f, nw), 18.0f};
    tag_->bounds = {tx + nw - 2.0f + 7.0f, T + 13.5f, tagW - 7.0f, 17.0f};
    subLabel_->bounds = {tx, T + 32.0f, room, 15.0f};

    const float errH = errorHeight(W);
    errorLabel_->bounds = {L, T + 51.0f, W, errH};

    // main settings
    const float gap = W >= 640.0f ? 18.0f : 12.0f;
    const float c1 = 184.0f, c2 = 140.0f, c3 = W - c1 - c2 - 2 * gap;
    const float x1 = L, x2 = x1 + c1 + gap, x3 = x2 + c2 + gap;
    const float y1 = T + 56.0f + errH;
    labRes_->bounds = {x1, y1, c1, 15.0f};
    labFps_->bounds = {x2, y1, c2, 15.0f};
    labSpeed_->bounds = {x3, y1, c3, 15.0f};
    ddRes_->bounds = {x1, y1 + 20.0f, c1, 30.0f};
    ddFps_->bounds = {x2, y1 + 20.0f, c2, 30.0f};
    slider_->bounds = {x3, y1 + 20.0f, c3, 30.0f};
    valueRect_ = {x3, y1, c3, 15.0f};

    // advanced section
    const float y2 = y1 + 73.0f;
    labGpu_->bounds = {x1, y2, c1, 15.0f};
    ddGpu_->bounds = {x1, y2 + 20.0f, c1, 30.0f};
    labEnc_->bounds = {x2, y2, c2, 15.0f};
    ddEnc_->bounds = {x2, y2 + 20.0f, c2, 30.0f};
    // May be wider than its column: it runs into the gap and, when the toggle is below, beyond.
    const bool below = toggleBelow(W);
    encoderHelp_->bounds = {x2, y2 + 54.0f, below ? W - (x2 - L) : c2 + gap, 14.0f};

    const float tgX = below ? L : x3, tgW = below ? W : c3;
    const float y3 = below ? y2 + 73.0f : y2;
    const float textW = tgW - Toggle::kWidth - 8.0f;
    encTitle_->bounds = {tgX, y3 + 1.0f, textW, 17.0f};
    encHelp_->bounds = {tgX, y3 + 18.0f, textW, 14.0f};
    tgEnc_->bounds = {tgX + tgW - Toggle::kWidth, y3 + 7.0f, Toggle::kWidth, Toggle::kHeight};
    advLine_ = {L, y1 + 62.0f, W, 1.0f};
  }

  void paintSelf(Canvas& c) override {
    Card::paintSelf(c);
    // icon tile
    Rect tile{bounds.x + kPadX, bounds.y + 14.0f, 32.0f, 32.0f};
    bool purple = index_ % 2 == 1;
    c.fillRRect(tile, 8, purple ? theme::purpleSoft : theme::accentSoft);
    c.strokeRRect(tile, 8, purple ? theme::purple.withAlpha(0.22f) : theme::accent.withAlpha(0.18f));
    drawIcon(c, Icon::Monitor, {tile.x + 7, tile.y + 7}, 18.0f, purple ? theme::purpleText : theme::accent);
    TextStyle vs = ts(12, connected_ ? theme::accent : theme::muted, true);
    vs.mono = true;
    vs.h = HAlign::Right;
    c.text(slider_->valueText(), valueRect_, vs);
    if (expanded_) {
      c.fillRect(advLine_, theme::border);
    }
  }

 private:
  static constexpr float kPadX = 17.0f;  // border + 16 px padding

  // Height the error line adds, including the space before the fields.
  float errorHeight(float width) const {
    if (errorLabel_->text.empty()) return 0.0f;
    return std::ceil(wrappedHeight(errorLabel_->text, errorLabel_->style, width)) + 4.0f;
  }

  // The toggle does not fit beside the two dropdowns: it goes below them.
  bool toggleBelow(float width) const {
    const float column = width - 184.0f - 140.0f - 2 * (width >= 640.0f ? 18.0f : 12.0f);
    const float text = measureText(encHelp_->text, encHelp_->style).w;
    return column < std::ceil(text) + Toggle::kWidth + 8.0f;
  }

  // What the controls say now, on top of the stored values.
  ScreenInfo controls() const {
    ScreenInfo s = *shown_;
    const auto& r = kRes[static_cast<size_t>(ddRes_->selected)];
    s.width = r.w;
    s.height = r.h;
    s.fps = kFps[static_cast<size_t>(ddFps_->selected)];
    s.mbps = slider_->value;
    if (!ddGpu_->items.empty()) s.advanced.gpu = ddGpu_->items[static_cast<size_t>(ddGpu_->selected)];
    s.advanced.encoder = selectedEncoder();
    s.advanced.encrypt = tgEnc_->value;
    return s;
  }

  // Shows 应用更改 while the controls differ from what was last written into them.
  void controlsChanged() {
    if (shown_) btnApply_->setVisible(settingsDiffer(written_, controls()));
    layout();
    invalidate();
  }

  // Writes the stored settings into the controls, but only when they changed: a status update must not
  // throw away a choice that has not been applied yet.
  void syncSettings(const ScreenInfo& s) {
    const auto gpus = svc_.vm->gpuChoices();
    bool gpusChanged = gpus.size() != gpus_.size();
    for (size_t i = 0; !gpusChanged && i < gpus.size(); ++i)
      gpusChanged = gpus[i].name != gpus_[i].name || gpus[i].vendor != gpus_[i].vendor;
    if (!gpusChanged && shown_ && !settingsDiffer(*shown_, s)) return;
    shown_ = s;
    if (gpusChanged) {
      gpus_ = gpus;
      ddGpu_->items.clear();
      for (const auto& g : gpus_) ddGpu_->items.push_back(g.name);
    }
    int ri = 1;
    for (size_t i = 0; i < std::size(kRes); ++i)
      if (kRes[i].w == s.width && kRes[i].h == s.height) ri = static_cast<int>(i);
    ddRes_->selected = ri;
    int fi = 1;
    for (size_t i = 0; i < std::size(kFps); ++i)
      if (kFps[i] == s.fps) fi = static_cast<int>(i);
    ddFps_->selected = fi;
    slider_->value = s.mbps;
    ddGpu_->selected = 0;
    for (size_t i = 0; i < ddGpu_->items.size(); ++i)
      if (ddGpu_->items[i] == s.advanced.gpu) ddGpu_->selected = static_cast<int>(i);
    showEncoders(s.advanced.encoder);
    tgEnc_->value = s.advanced.encrypt;
    written_ = controls();
  }

  void setAdvancedVisible(bool on) {
    for (Widget* w : std::initializer_list<Widget*>{labGpu_, labEnc_, ddGpu_, ddEnc_, encoderHelp_, encTitle_, encHelp_,
                                                    tgEnc_})
      w->setVisible(on);
  }

  ed::codec::EncoderKind selectedEncoder() const {
    const auto i = static_cast<size_t>(ddEnc_->selected);
    return i < encoders_.size() ? encoders_[i] : ed::codec::EncoderKind::Auto;
  }

  // Rebuilds the encoder list for the GPU shown in the card; an unavailable choice becomes 自动.
  void showEncoders(ed::codec::EncoderKind wanted) {
    const auto vendors = vendorsFor(gpus_, static_cast<size_t>(ddGpu_->selected));
    encoders_ = ed::codec::availableEncoders(vendors);
    const auto kind = ed::codec::sanitizeEncoder(wanted, vendors);
    ddEnc_->items.clear();
    ddEnc_->selected = 0;
    for (auto k : encoders_) {
      if (k == kind) ddEnc_->selected = static_cast<int>(ddEnc_->items.size());
      ddEnc_->items.push_back(encoderText(k));
    }
    const bool software = kind == ed::codec::EncoderKind::Software;
    ddGpu_->enabled = !software;
    ddGpu_->dim = software;
    encoderHelp_->text = software ? L"兼容性最好，但会增加电脑负担" : L"推荐用自动，画面更流畅";
    invalidate();
  }

  // Stores what the controls say and shows what the view model kept of it.
  void apply() {
    if (!shown_) return;
    // Onto the entry as it is now: shown_ may hold an older state and texts.
    for (const auto& s : svc_.vm->screens())
      if (s.id == id_) svc_.vm->updateScreen(withSettings(s, controls()));
    shown_.reset();
    refresh();
  }

  HostServices& svc_;
  int id_;
  size_t index_;
  std::function<void()> relayoutPage_;
  bool expanded_ = false;
  bool connected_ = false;
  Rect valueRect_{}, advLine_{};
  Label *nameLabel_, *subLabel_, *errorLabel_, *labRes_, *labFps_, *labSpeed_, *labGpu_, *labEnc_, *encoderHelp_,
      *encTitle_, *encHelp_;
  Tag* tag_;
  Pill* pill_;
  Dropdown *ddRes_, *ddFps_, *ddGpu_, *ddEnc_;
  std::vector<GpuChoice> gpus_;
  std::optional<ScreenInfo> shown_;  // stored settings last written into the controls
  ScreenInfo written_;               // what the controls said right after that
  std::vector<ed::codec::EncoderKind> encoders_;
  Slider* slider_;
  Button *btnApply_, *btnConnect_;
  TextLink *more_, *remove_;
  Toggle* tgEnc_;
};

// -------------------------------------------------------------- empty state
class EmptyState : public Card {
 public:
  static constexpr float kHeight = 166.0f;
  std::function<void()> onAdd;
  EmptyState() {
    TextStyle t = ts(14, theme::textStrong, true);
    t.h = HAlign::Center;
    title_ = add<Label>(L"还没有连接过屏幕", t);
    TextStyle d = ts(12, theme::muted);
    d.h = HAlign::Center;
    desc_ = add<Label>(L"在另一台设备上打开显示端，然后点「添加屏幕」找到它", d);
    add_ = add<Button>(L"添加屏幕", ButtonKind::Primary, false);
    add_->onClicked = [this] {
      if (onAdd) onAdd();
    };
  }
  void layout() override {
    title_->bounds = {bounds.x + 16, bounds.y + 68, bounds.w - 32, 18};
    desc_->bounds = {bounds.x + 16, bounds.y + 92, bounds.w - 32, 18};
    const float w = add_->preferredWidth();
    add_->bounds = {bounds.cx() - w * 0.5f, bounds.y + 120, w, add_->preferredHeight()};
  }
  void paintSelf(Canvas& c) override {
    Card::paintSelf(c);
    Rect tile{bounds.cx() - 20, bounds.y + 18, 40, 40};
    c.fillRRect(tile, 10, theme::accentSoft);
    c.strokeRRect(tile, 10, theme::accent.withAlpha(0.18f));
    drawIcon(c, Icon::Monitor, {tile.x + 10, tile.y + 10}, 20.0f, theme::accent);
  }

 private:
  Label *title_, *desc_;
  Button* add_;
};

// -------------------------------------------------------------- driver card
// 还差一步：安装扩展屏组件.
class DriverCard : public Card {
 public:
  explicit DriverCard(IHostViewModel& vm) : vm_(vm) {
    title_ = add<Label>(L"", ts(13, theme::textStrong, true));
    TextStyle t = ts(11.5f, theme::muted);
    t.wrap = true;
    t.v = VAlign::Top;
    text_ = add<Label>(L"", t);
    button_ = add<Button>(L"安装", ButtonKind::Primary, true);
    button_->onClicked = [this] { vm_.installDriver(); };
  }
  void refresh() {
    const DriverCardState s = vm_.driverCard();
    setVisible(s.visible);
    title_->text = s.title;
    text_->text = s.text;
    text_->style.color = s.failed ? theme::danger : theme::muted;
    button_->text = s.button;
    button_->setVisible(!s.button.empty());
    button_->enabled = !s.busy;
  }
  float preferredHeight(float width) const {
    return std::max(62.0f, 33.0f + std::ceil(wrappedHeight(text_->text, text_->style, textWidth(width))) + 12.0f);
  }
  void layout() override {
    const float x = bounds.x + 59.0f, w = textWidth(bounds.w);
    title_->bounds = {x, bounds.y + 12.0f, w, 18.0f};
    text_->bounds = {x, bounds.y + 33.0f, w, bounds.h - 36.0f};
    const float bw = button_->preferredWidth();
    button_->bounds = {bounds.right() - 17.0f - bw, bounds.cy() - 14.0f, bw, button_->preferredHeight()};
  }
  void paintSelf(Canvas& c) override {
    Card::paintSelf(c);
    c.strokeRRect(bounds, radius, theme::accentLine);
    const Rect tile{bounds.x + 17.0f, bounds.y + 15.0f, 32.0f, 32.0f};
    c.fillRRect(tile, 8, theme::accentSoft);
    drawIcon(c, Icon::Info, {tile.x + 7, tile.y + 7}, 18.0f, theme::accent);
  }

 private:
  float textWidth(float width) const {
    return width - 59.0f - 17.0f - (button_->visible() ? button_->preferredWidth() + 14.0f : 0.0f);
  }
  IHostViewModel& vm_;
  Label *title_, *text_;
  Button* button_;
};

// ------------------------------------------------------------------- Page
class ScreensPage : public HostPage {
 public:
  explicit ScreensPage(HostServices& s) : HostPage(s) {
    hdr_ = addPageHeader(*this, L"屏幕", L"把另一台设备变成这台电脑的扩展屏，像普通显示器一样使用");
    search_ = add<SearchHint>();
    addBtn_ = add<Button>(L"＋ 添加屏幕", ButtonKind::Primary, false);
    addBtn_->onClicked = [this] {
      if (svc_.navigate) svc_.navigate(PageId::Connect);
    };
    driver_ = add<DriverCard>(*svc_.vm);
    driver_->setVisible(false);
    empty_ = add<EmptyState>();
    empty_->setVisible(false);
    empty_->onAdd = [this] {
      if (svc_.navigate) svc_.navigate(PageId::Connect);
    };
    createCards(svc_.vm->screens());
    refresh();
  }

  void refresh() override {
    const auto list = svc_.vm->screens();
    createCards(list);
    order_.clear();
    for (const auto& scr : list) order_.push_back(cards_[scr.id]);
    for (auto& [id, card] : cards_) {
      const bool present = std::any_of(list.begin(), list.end(), [id = id](const ScreenInfo& s) { return s.id == id; });
      card->setVisible(present);
      if (present) card->refresh();
    }
    empty_->setVisible(list.empty());
    search_->setVisible(svc_.vm->searching());
    driver_->refresh();
  }

  void setExpandMore(bool on) override {
    if (!order_.empty()) order_[0]->setExpanded(on);
  }
  void setPendingMbps(float mbps) override {
    if (!order_.empty()) order_[0]->setPendingMbps(mbps);
  }

 protected:
  float doLayout(const Rect& area, float scrollY) override {
    Column col = makeColumn(area, scrollY);
    float bw = addBtn_->preferredWidth();
    addBtn_->bounds = {col.x + col.w - bw, col.y + 5.0f, bw, addBtn_->preferredHeight()};
    float headerW = col.w - bw - 12.0f;
    if (search_->visible()) {
      const float sw = std::ceil(measureText(search_->text, ts(12, theme::muted)).w) + 13.0f;
      search_->bounds = {addBtn_->bounds.x - 12.0f - sw, col.y + 5.0f, sw, 30.0f};
      headerW -= sw + 8.0f;
    }
    layoutPageHeader(hdr_, {col.x, col.y, headerW, 0});
    float y = col.y + kHeaderStep;
    if (driver_->visible()) {
      const float h = driver_->preferredHeight(col.w);
      driver_->bounds = {col.x, y, col.w, h};
      y += h + kPageGap;
    }
    if (empty_->visible()) {
      empty_->bounds = {col.x, y, col.w, EmptyState::kHeight};
      y += EmptyState::kHeight + kPageGap;
    }
    for (auto* c : order_) {
      const float h = c->preferredHeight(col.w);
      c->bounds = {col.x, y, col.w, h};
      y += h + kPageGap;
    }
    return y - kPageGap + kPageBottom + scrollY - area.y;
  }

 private:
  // A card per screen. Cards of removed screens are only hidden: one of them may be handling the click
  // that removed it.
  void createCards(const std::vector<ScreenInfo>& list) {
    for (const auto& scr : list)
      if (!cards_.count(scr.id))
        cards_[scr.id] = add<DeviceCard>(svc_, scr.id, cards_.size(), [this] {
          layoutAll();
          syncNative();
          invalidate();
        });
  }

  PageHeader hdr_;
  SearchHint* search_;
  Button* addBtn_;
  DriverCard* driver_;
  EmptyState* empty_;
  std::map<int, DeviceCard*> cards_;  // by screen id
  std::vector<DeviceCard*> order_;    // the visible ones
};

}  // namespace

std::unique_ptr<HostPage> makeScreensPage(HostServices& s) { return std::make_unique<ScreensPage>(s); }

}  // namespace ed::host
