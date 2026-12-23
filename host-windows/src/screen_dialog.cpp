// SPDX-License-Identifier: GPL-3.0-only
#include "screen_dialog.h"

#include <algorithm>
#include <iterator>

namespace ed::host {

using namespace ed::ui;
using cosmos::SettingsRow;
using cosmos::ts;

namespace {

constexpr float kHeight = 438.0f, kHeader = 56.0f, kRowH = 37.0f;
constexpr float kResMax = 240.0f;  // widest dropdown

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

}  // namespace

ScreenDialog::ScreenDialog(Window& window, HostServices& svc, int screenId, Callback dismissed)
    : HostDialog(window, kHeight, kHeader, std::move(dismissed)), svc_(svc), id_(screenId) {
  titleTop_ = -4;
  const auto row = [this](Icon icon, const wchar_t* title, const wchar_t* sub, bool border) {
    return body().add<SettingsRow>(icon, title, sub, border);
  };
  resRow_ = row(Icon::Resolution, L"分辨率", L"", false);
  fpsRow_ = row(Icon::Trend, L"流畅度", L"", true);
  speedRow_ = row(Icon::Wifi, L"占用网速", L"", true);
  slider_ = body().add<Slider>();
  slider_->captionLeft = L"更省网速";
  slider_->captionRight = L"更清晰";
  gpuRow_ = row(Icon::Chip, L"使用显卡", L"", false);
  encRow_ = row(Icon::Play, L"编码器", L"推荐用自动，画面更流畅", true);
  encryptRow_ = row(Icon::Lock, L"视频加密", L"加密后更安全，会略微增加电脑负担", true);

  TextStyle value = ts(13, theme::accent, true, true);
  value.h = HAlign::Right;
  speed_ = speedRow_->add<Label>(L"", value);
  res_ = resRow_->add<Dropdown>();
  for (const auto& r : kRes) res_->items.push_back(resText(r));
  fps_ = fpsRow_->add<Dropdown>();
  for (int f : kFps) fps_->items.push_back(std::to_wstring(f) + L" 帧/秒");
  gpu_ = gpuRow_->add<Dropdown>();
  gpu_->popupMinWidth = 260;
  gpu_->popupAlignRight = true;
  enc_ = encRow_->add<Dropdown>();
  enc_->popupMinWidth = 170;
  enc_->popupAlignRight = true;
  encrypt_ = encryptRow_->add<Toggle>();

  res_->onChanged = fps_->onChanged = [this](int) { controlsChanged(); };
  slider_->onChanged = [this](float) { controlsChanged(); };
  encrypt_->onChanged = [this](bool) { controlsChanged(); };
  gpu_->onChanged = enc_->onChanged = [this](int) {
    showEncoders(selectedEncoder());
    controlsChanged();
  };

  done_ = addButton(L"完成", ButtonKind::Primary);
  done_->onClicked = [this] { close(); };
  cancel_ = addButton(L"取消", ButtonKind::Default);
  cancel_->onClicked = [this] { close(); };
  apply_ = addButton(L"应用更改", ButtonKind::Primary);
  apply_->onClicked = [this] { apply(); };
  remove_ = addButton(L"删除这台屏幕", ButtonKind::Ghost);
  remove_->color = theme::danger;
  remove_->fontSize = 12.5f;
  remove_->paddingX = 8;
  remove_->onClicked = [this] {
    // The view model may report the removal at once, which closes the dialog; it stays alive until the next message.
    svc_.vm->remove(id_);
    close();
    if (svc_.changed) svc_.changed();
  };
  refresh();
}

void ScreenDialog::refresh() {
  for (const auto& s : svc_.vm->screens()) {
    if (s.id != id_) continue;
    title_ = s.name;
    subtitle_ = s.typeLabel.empty() ? s.subtitle : s.typeLabel + L" · " + s.subtitle;
    remove_->setVisible(s.removable);
    syncSettings(s);
    controlsChanged();
    return;
  }
  close();
}

void ScreenDialog::setPendingMbps(float mbps) { slider_->setValue(mbps); }

// What the controls say now, on top of the stored values.
ScreenInfo ScreenDialog::controls() const {
  ScreenInfo s = *shown_;
  const auto& r = kRes[static_cast<size_t>(res_->selected)];
  s.width = r.w;
  s.height = r.h;
  s.fps = kFps[static_cast<size_t>(fps_->selected)];
  s.mbps = slider_->value;
  if (!gpu_->items.empty()) s.advanced.gpu = gpu_->items[static_cast<size_t>(gpu_->selected)];
  s.advanced.encoder = selectedEncoder();
  s.advanced.encrypt = encrypt_->value;
  return s;
}

// 取消 and 应用更改 while the controls differ from what was last written into them, else 完成.
void ScreenDialog::controlsChanged() {
  const bool dirty = shown_ && settingsDiffer(written_, controls());
  cancel_->setVisible(dirty);
  apply_->setVisible(dirty);
  done_->setVisible(!dirty);
  speed_->text = slider_->valueText();
  layoutAll();  // the dropdowns are as wide as their text
  invalidate();
}

// Writes the stored settings into the controls, but only when they changed: a status update must not
// throw away a choice that has not been applied yet.
void ScreenDialog::syncSettings(const ScreenInfo& s) {
  const auto gpus = svc_.vm->gpuChoices();
  bool gpusChanged = gpus.size() != gpus_.size();
  for (size_t i = 0; !gpusChanged && i < gpus.size(); ++i)
    gpusChanged = gpus[i].name != gpus_[i].name || gpus[i].vendor != gpus_[i].vendor;
  if (!gpusChanged && shown_ && !settingsDiffer(*shown_, s)) return;
  shown_ = s;
  if (gpusChanged) {
    gpus_ = gpus;
    gpu_->items.clear();
    for (const auto& g : gpus_) gpu_->items.push_back(g.name);
  }
  int ri = 1;
  for (size_t i = 0; i < std::size(kRes); ++i)
    if (kRes[i].w == s.width && kRes[i].h == s.height) ri = static_cast<int>(i);
  res_->selected = ri;
  int fi = 1;
  for (size_t i = 0; i < std::size(kFps); ++i)
    if (kFps[i] == s.fps) fi = static_cast<int>(i);
  fps_->selected = fi;
  slider_->value = s.mbps;
  gpu_->selected = 0;
  for (size_t i = 0; i < gpu_->items.size(); ++i)
    if (gpu_->items[i] == s.advanced.gpu) gpu_->selected = static_cast<int>(i);
  showEncoders(s.advanced.encoder);
  encrypt_->value = s.advanced.encrypt;
  written_ = controls();
}

ed::codec::EncoderKind ScreenDialog::selectedEncoder() const {
  const auto i = static_cast<size_t>(enc_->selected);
  return i < encoders_.size() ? encoders_[i] : ed::codec::EncoderKind::Auto;
}

// Rebuilds the encoder list for the GPU shown; an unavailable choice becomes 自动.
void ScreenDialog::showEncoders(ed::codec::EncoderKind wanted) {
  const auto vendors = vendorsFor(gpus_, static_cast<size_t>(gpu_->selected));
  encoders_ = ed::codec::availableEncoders(vendors);
  const auto kind = ed::codec::sanitizeEncoder(wanted, vendors);
  enc_->items.clear();
  enc_->selected = 0;
  for (auto k : encoders_) {
    if (k == kind) enc_->selected = static_cast<int>(enc_->items.size());
    enc_->items.push_back(encoderText(k));
  }
  const bool software = kind == ed::codec::EncoderKind::Software;
  gpu_->enabled = !software;
  gpu_->dim = software;
  encRow_->sub = software ? L"兼容性最好，但会增加电脑负担" : L"推荐用自动，画面更流畅";
}

// Stores what the controls say and closes.
void ScreenDialog::apply() {
  if (!shown_) return;
  const ScreenInfo chosen = controls();
  // Onto the entry as it is now: shown_ may hold an older state and texts.
  for (const auto& s : svc_.vm->screens())
    if (s.id == id_) svc_.vm->updateScreen(withSettings(s, chosen));
  close();
  if (svc_.changed) svc_.changed();
}

float ScreenDialog::layoutBody(Point o, float width) {
  const float x = o.x + 20, w = width - 40;
  resRow_->bounds = {x, o.y + 82, w, kRowH};
  fpsRow_->bounds = {x, o.y + 119, w, kRowH};
  speedRow_->bounds = {x, o.y + 156, w, kRowH};
  speed_->bounds = {x + w - 110, speedRow_->bounds.y + 9, 110, 19};
  slider_->bounds = {o.x + 46, o.y + 193, width - 66, 22};  // right under the row
  gpuRow_->bounds = {x, o.y + 252, w, kRowH};
  encRow_->bounds = {x, o.y + 289, w, kRowH};
  encryptRow_->bounds = {x, o.y + 326, w, kRowH};
  cosmos::placeDropdown(*res_, resRow_->bounds, kResMax);
  cosmos::placeDropdown(*fps_, fpsRow_->bounds, kResMax);
  cosmos::placeDropdown(*gpu_, gpuRow_->bounds, kResMax);
  cosmos::placeDropdown(*enc_, encRow_->bounds, kResMax);
  const Rect& r = encryptRow_->bounds;
  encrypt_->bounds = {r.right() - Toggle::kWidth, std::round(r.cy() - Toggle::kHeight * 0.5f), Toggle::kWidth,
                      Toggle::kHeight};
  return 369.0f;
}

void ScreenDialog::paintBody(Canvas& c, Point o, float) {
  const TextStyle group = ts(11.5f, cosmos::lit, true);
  c.text(L"画面", Rect{o.x + 20, o.y + 66, 200, 16}, group);
  c.text(L"更多设置", Rect{o.x + 20, o.y + 236, 200, 16}, group);
}

void ScreenDialog::layoutFooter(const Rect& k, float top) {
  const float y = top + 10;
  const auto place = [y](Button* b, float right) {
    const float w = b->preferredWidth();
    b->bounds = {right - w, y, w, b->preferredHeight()};
  };
  place(done_, k.right() - 20);
  place(apply_, k.right() - 20);
  place(cancel_, k.right() - 128);
  remove_->bounds = {k.x + 12, y, remove_->preferredWidth(), remove_->preferredHeight()};
}

}  // namespace ed::host
