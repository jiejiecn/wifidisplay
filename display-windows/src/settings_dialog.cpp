// SPDX-License-Identifier: GPL-3.0-only
#include "settings_dialog.h"

#include <windows.h>

#include <commctrl.h>

#include <algorithm>
#include <cmath>

#include "ed/ui/icons.h"

namespace ed::display {

using namespace ed::ui;

namespace {

constexpr float kWidth = 460.0f, kHeight = 447.0f;
constexpr float kRowH = 37.0f;
// Offsets inside the border.
constexpr float kGroup1 = 39.0f, kRows1 = 64.0f, kGroup2 = 249.0f, kRows2 = 274.0f, kFooter = 393.0f;

TextStyle ts(float size, Color color, bool bold = false) {
  TextStyle s;
  s.size = size;
  s.color = color;
  s.bold = bold;
  return s;
}

// Icon, title, optional note, and a control on the right (placed by the dialog).
class SettingsRow : public Widget {
 public:
  SettingsRow(Icon i, std::wstring t, std::wstring s, bool border)
      : icon(i), title(std::move(t)), sub(std::move(s)), topBorder(border) {}
  Icon icon;
  std::wstring title, sub;
  bool topBorder;
  void paintSelf(Canvas& c) override {
    if (topBorder) c.fillRect(Rect{bounds.x, bounds.y, bounds.w, 1}, theme::border);
    drawIcon(c, icon, {bounds.x, bounds.cy() - 8.0f}, 16.0f, theme::muted);
    const float tx = bounds.x + 26;
    const float tw = bounds.w - 26 - 160;
    TextStyle name = ts(12.5f, theme::text);
    name.ellipsis = true;
    if (sub.empty()) {
      c.text(title, Rect{tx, bounds.y, tw, bounds.h}, name);
    } else {
      const float top = std::round(bounds.cy() - 15.0f);
      c.text(title, Rect{tx, top, tw, 16}, name);
      TextStyle note = ts(11, theme::dim);
      note.ellipsis = true;
      c.text(sub, Rect{tx, top + 16, bounds.w - 26 - Toggle::kWidth - 10, 14}, note);
    }
  }
};

// The ✕ in the header.
class CloseButton : public Widget {
 public:
  std::function<void()> onClicked;
  void paintSelf(Canvas& c) override {
    if (hovered()) c.fillRRect(bounds, 6, Color::rgb(0x000000, pressed() ? 0.10f : 0.06f));
    drawIcon(c, Icon::Close, {bounds.cx() - 7.5f, bounds.cy() - 7.5f}, 15.0f, Color::rgb(0x4a525d), 1.6f);
  }
  bool interactive() const override { return true; }
  const wchar_t* cursor() const override { return IDC_HAND; }
  void onClick() override {
    if (onClicked) onClicked();
  }
};

// Dropdown look that opens an inline editor instead of a list (设备名称).
class NameDropdown : public Dropdown {
 public:
  std::function<void()> onActivate;
  void onClick() override {
    if (onActivate) onActivate();
  }
};

const wchar_t* decoderText(ed::codec::DecoderKind k) {
  using ed::codec::DecoderKind;
  switch (k) {
    case DecoderKind::Auto:
      break;
    case DecoderKind::Hardware:
      return L"硬件解码";
    case DecoderKind::Software:
      return L"软件解码";
  }
  return L"自动（推荐）";
}

}  // namespace

struct SettingsDialog::Impl {
  Impl(SettingsDialog& d, Window& w, DisplayServices& s, std::function<void()> f)
      : self(d), win(w), svc(s), dismissed(std::move(f)) {}

  SettingsDialog& self;
  Window& win;
  DisplayServices& svc;
  std::function<void()> dismissed;

  SettingsRow *fullscreenRow = nullptr, *vsyncRow = nullptr, *debugRow = nullptr, *gpuRow = nullptr,
              *decoderRow = nullptr, *autoStartRow = nullptr, *autoConnectRow = nullptr, *nameRow = nullptr;
  Toggle *fullscreen = nullptr, *vsync = nullptr, *debug = nullptr, *autoStart = nullptr, *autoConnect = nullptr;
  std::wstring autoStartNote;
  Dropdown *gpu = nullptr, *decoder = nullptr;
  std::vector<ed::codec::DecoderKind> decoders;
  NameDropdown* nameBox = nullptr;
  TextField* nameEdit = nullptr;
  CloseButton* close = nullptr;
  Button* done = nullptr;
  bool editing = false;
  HWND editHwnd = nullptr;

  Toggle* toggle(SettingsRow* row, bool DisplaySettings::*field) {
    Toggle* t = row->add<Toggle>();
    t->onChanged = [this, field](bool v) { apply([field, v](DisplaySettings& s) { s.*field = v; }); };
    return t;
  }

  void build();
  void refresh();
  void showDecoder(ed::codec::DecoderKind wanted);
  void apply(const std::function<void(DisplaySettings&)>& f) {
    DisplaySettings s = svc.vm->settings();
    f(s);
    svc.vm->setSettings(s);
    refresh();  // what was really taken over (开机自动启动 can fail)
  }
  void layoutDropdown(Dropdown& d, const SettingsRow& row) const;
  void beginEdit();
  void endEdit(bool commit);
  void finish() {
    endEdit(true);
    win.closeOverlay(&self);
  }
  static LRESULT CALLBACK nameEditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref);
};

void SettingsDialog::Impl::build() {
  const auto row = [this](Icon icon, const wchar_t* title, const wchar_t* sub, bool border) {
    return self.add<SettingsRow>(icon, title, sub, border);
  };
  fullscreenRow = row(Icon::Window, L"全屏显示", L"连接后铺满整个屏幕", false);
  vsyncRow = row(Icon::TitledWindow, L"垂直同步", L"防止画面撕裂，延迟会略有增加", true);
  debugRow = row(Icon::Trend, L"显示调试信息", L"在画面角落显示延迟、网速等信息", true);
  gpuRow = row(Icon::Chip, L"使用显卡", L"", true);
  decoderRow = row(Icon::Play, L"解码器", L"", true);
  autoStartRow = row(Icon::Power, L"开机自动启动", L"打开电视后自动启动本软件", false);
  autoConnectRow = row(Icon::Clock, L"自动连接", L"开机后自动连上已配对的电脑", true);
  nameRow = row(Icon::Lines, L"设备名称", L"", true);
  autoStartNote = autoStartRow->sub;

  fullscreen = toggle(fullscreenRow, &DisplaySettings::fullscreen);
  vsync = toggle(vsyncRow, &DisplaySettings::vsync);
  debug = toggle(debugRow, &DisplaySettings::showDebug);
  autoStart = toggle(autoStartRow, &DisplaySettings::autoStart);
  autoConnect = toggle(autoConnectRow, &DisplaySettings::autoConnect);

  gpu = gpuRow->add<Dropdown>();
  gpu->compact = true;
  gpu->popupMinWidth = 290;
  gpu->popupAlignRight = true;
  gpu->onChanged = [this](int i) { apply([i](DisplaySettings& s) { s.gpuIndex = i; }); };

  decoder = decoderRow->add<Dropdown>();
  decoder->compact = true;
  decoder->popupMinWidth = 140;
  decoder->popupAlignRight = true;
  decoder->onChanged = [this](int i) {
    const auto kind = decoders[static_cast<size_t>(i)];
    apply([kind](DisplaySettings& s) { s.decoder = kind; });
  };

  nameBox = nameRow->add<NameDropdown>();
  nameBox->compact = true;
  nameBox->items = {L""};
  nameBox->onActivate = [this] { beginEdit(); };
  nameEdit = nameRow->add<TextField>();
  nameEdit->setVisible(false);

  close = self.add<CloseButton>();
  close->onClicked = [this] { finish(); };
  done = self.add<Button>(L"完成", ButtonKind::Primary);
  done->onClicked = [this] { finish(); };
}

// Fills the decoder list; 软件解码 uses no GPU, so 使用显卡 is greyed while keeping its value.
void SettingsDialog::Impl::showDecoder(ed::codec::DecoderKind wanted) {
  const bool hasGpu = svc.vm->gpuChoices().size() > 1;  // [0] is 自动选择
  decoders = ed::codec::availableDecoders(hasGpu);
  const auto kind = ed::codec::sanitizeDecoder(wanted, hasGpu);
  decoder->items.clear();
  decoder->selected = 0;
  for (auto k : decoders) {
    if (k == kind) decoder->selected = static_cast<int>(decoder->items.size());
    decoder->items.push_back(decoderText(k));
  }
  const bool software = kind == ed::codec::DecoderKind::Software;
  gpu->enabled = !software;
  gpu->dim = software;
}

void SettingsDialog::Impl::refresh() {
  IDisplayViewModel& vm = *svc.vm;
  const DisplaySettings st = vm.settings();
  fullscreen->value = st.fullscreen;
  vsync->value = st.vsync;
  debug->value = st.showDebug;
  autoStart->value = st.autoStart;
  autoConnect->value = st.autoConnect;
  const std::wstring startError = vm.autoStartError();
  autoStartRow->sub = startError.empty() ? autoStartNote : startError;
  gpu->items = vm.gpuChoices();
  if (gpu->items.empty()) gpu->items = {L"自动选择"};
  gpu->selected = std::clamp(st.gpuIndex, 0, static_cast<int>(gpu->items.size()) - 1);
  showDecoder(st.decoder);
  if (!editing) nameBox->items = {st.deviceName};
  self.layoutAll();  // the dropdowns are as wide as their text
  self.syncNative();
  self.invalidate();
}

// Right aligned in its row, as wide as the selected text.
void SettingsDialog::Impl::layoutDropdown(Dropdown& d, const SettingsRow& row) const {
  const auto i = static_cast<size_t>(d.selected);
  const std::wstring text = i < d.items.size() ? d.items[i] : L"";
  const float wanted = std::ceil(measureText(text, ts(12, theme::text)).w) + 39.0f;
  const float w = std::clamp(wanted, 84.0f, 150.0f);
  d.ellipsis = wanted > 150.0f;  // trim only when the 150 px cap is reached
  d.bounds = {row.bounds.right() - w, std::round(row.bounds.cy() - 14), w, 28};
}

// ---- inline rename of 设备名称 (native EDIT inside the row, committed on Enter / focus loss)
void SettingsDialog::Impl::beginEdit() {
  if (editing || !win.hwnd()) return;
  editing = true;
  nameEdit->setText(svc.vm->settings().deviceName);
  nameBox->setVisible(false);
  nameEdit->setVisible(true);  // creates and positions the native EDIT (bounds come from layout())
  const HWND e = nameEdit->nativeHandle();
  if (!e) {
    endEdit(false);
    return;
  }
  editHwnd = e;
  SetWindowSubclass(e, &Impl::nameEditProc, 1, reinterpret_cast<DWORD_PTR>(this));
  SendMessageW(e, EM_SETLIMITTEXT, 24, 0);
  SetFocus(e);
  SendMessageW(e, EM_SETSEL, 0, -1);
  self.invalidate();
}

void SettingsDialog::Impl::endEdit(bool commit) {
  if (!editing) return;
  editing = false;
  std::wstring t = nameEdit->text();
  const size_t b = t.find_first_not_of(L" \t");
  const size_t e = t.find_last_not_of(L" \t");
  t = (b == std::wstring::npos) ? L"" : t.substr(b, e - b + 1);
  nameEdit->setVisible(false);
  nameBox->setVisible(true);
  if (commit && !t.empty()) {
    apply([&t](DisplaySettings& s) { s.deviceName = t; });
    if (svc.settingsChanged) svc.settingsChanged();
  }
  refresh();
}

LRESULT CALLBACK SettingsDialog::Impl::nameEditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref) {
  auto* impl = reinterpret_cast<Impl*>(ref);
  switch (m) {
    case WM_KEYDOWN:
      if (w == VK_RETURN) {
        impl->endEdit(true);
        return 0;
      }
      if (w == VK_ESCAPE) {
        impl->endEdit(false);
        return 0;
      }
      break;
    case WM_CHAR:
      if (w == VK_RETURN || w == VK_ESCAPE) return 0;
      break;
    case WM_KILLFOCUS:
      impl->endEdit(true);
      break;
    case WM_NCDESTROY:
      RemoveWindowSubclass(h, &Impl::nameEditProc, id);
      break;
    default:
      break;
  }
  return DefSubclassProc(h, m, w, l);
}

// ======================================================================================== SettingsDialog
SettingsDialog::SettingsDialog(Window& window, DisplayServices& svc, std::function<void()> dismissed)
    : impl_(std::make_unique<Impl>(*this, window, svc, std::move(dismissed))) {
  setOwner(&window);
  impl_->build();
  impl_->refresh();
}

SettingsDialog::~SettingsDialog() {
  // Before the field destroys the EDIT: its focus loss must not reach a dialog that is going away.
  if (impl_->editHwnd && IsWindow(impl_->editHwnd)) RemoveWindowSubclass(impl_->editHwnd, &Impl::nameEditProc, 1);
}

void SettingsDialog::refresh() { impl_->refresh(); }

Rect SettingsDialog::card() const {
  return {std::round(bounds.cx() - kWidth * 0.5f), std::round(bounds.cy() - kHeight * 0.5f), kWidth, kHeight};
}

void SettingsDialog::layout() {
  Impl& d = *impl_;
  const Size size = d.win.logicalSize();
  bounds = {0, 0, size.w, size.h};
  const Rect k = card().inset(1);
  const auto place = [&](SettingsRow* r, float y) { r->bounds = {k.x + 20, y, k.w - 40, kRowH}; };
  SettingsRow* first[] = {d.fullscreenRow, d.vsyncRow, d.debugRow, d.gpuRow, d.decoderRow};
  for (int i = 0; i < 5; ++i) place(first[i], k.y + kRows1 + kRowH * static_cast<float>(i));
  SettingsRow* second[] = {d.autoStartRow, d.autoConnectRow, d.nameRow};
  for (int i = 0; i < 3; ++i) place(second[i], k.y + kRows2 + kRowH * static_cast<float>(i));
  for (Toggle* t : {d.fullscreen, d.vsync, d.debug, d.autoStart, d.autoConnect}) {
    const Rect& r = t->parent()->bounds;
    t->bounds = {r.right() - Toggle::kWidth, std::round(r.cy() - Toggle::kHeight * 0.5f), Toggle::kWidth, Toggle::kHeight};
  }
  d.layoutDropdown(*d.gpu, *d.gpuRow);
  d.layoutDropdown(*d.decoder, *d.decoderRow);
  d.layoutDropdown(*d.nameBox, *d.nameRow);
  d.nameEdit->bounds = {d.nameRow->bounds.right() - 220, std::round(d.nameRow->bounds.cy() - 14), 220, 28};
  d.close->bounds = {k.right() - 10 - 32, k.y + 8, 32, 32};
  const float dw = d.done->preferredWidth();
  d.done->bounds = {k.right() - 20 - dw, k.y + kFooter + 11, dw, d.done->preferredHeight()};
}

void SettingsDialog::paintSelf(Canvas& c) {
  c.fillRect(bounds, Color::rgb(0x101828, 0.38f));
  const Rect card = this->card(), k = card.inset(1);
  c.shadow(card, 12, 18, 48, Color::rgb(0x101828, 0.30f));
  c.fillRRect(card, 12, theme::surface);
  c.pushClipRRect(k, 11);
  c.fillRect(Rect{k.x, k.y + kFooter, k.w, k.h - kFooter}, theme::surface3);
  c.fillRect(Rect{k.x, k.y + kFooter, k.w, 1}, theme::border);
  c.popClip();
  c.strokeRRect(card, 12, theme::border2);

  c.text(L"设置", Rect{k.x + 20, k.y, 200, 48}, ts(15, theme::textStrong, true));
  const TextStyle group = ts(11.5f, theme::muted, true);
  c.text(L"画面", Rect{k.x + 20, k.y + kGroup1 + 9, 200, 16}, group);
  c.text(L"启动与连接", Rect{k.x + 20, k.y + kGroup2 + 9, 200, 16}, group);
  c.text(L"修改后立即生效 · 版本 " ED_VERSION, Rect{k.x + 20, k.y + kFooter + 1, 320, k.h - kFooter - 1},
         ts(11.5f, theme::dim));
}

Widget* SettingsDialog::hitTest(Point p, bool interactiveOnly) {
  if (impl_->editing && (GetKeyState(VK_LBUTTON) & 0x8000) != 0 && !impl_->nameEdit->bounds.contains(p)) {
    if (impl_->win.hwnd()) SetFocus(impl_->win.hwnd());  // the EDIT loses focus -> WM_KILLFOCUS commits the name
  }
  return Widget::hitTest(p, interactiveOnly);
}

bool SettingsDialog::onKeyDown(unsigned vk) {
  if (vk != VK_ESCAPE) return false;
  if (impl_->editing)
    impl_->endEdit(false);
  else
    impl_->win.closeOverlay(this);
  return true;
}

void SettingsDialog::onDismissed() {
  impl_->endEdit(true);
  if (impl_->dismissed) impl_->dismissed();
}

}  // namespace ed::display
