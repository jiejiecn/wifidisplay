// SPDX-License-Identifier: GPL-3.0-only
#include "settings_dialog.h"

#include <cmath>

namespace ed::host {

using namespace ed::ui;
using cosmos::SettingsRow;
using cosmos::ts;
using cosmos::wrapped;

namespace {
constexpr float kHeight = 344.0f, kHeader = 44.0f;
constexpr const wchar_t* kAbout =
    L"通过局域网，把另一台设备变成这台电脑的扩展屏，像普通显示器一样使用。只传画面，不传声音，也不控制这台电脑。";
}  // namespace

SettingsDialog::SettingsDialog(Window& window, IHostViewModel& vm, Callback dismissed)
    : HostDialog(window, kHeight, kHeader, std::move(dismissed)), vm_(vm) {
  title_ = L"设置";
  startRow_ = body().add<SettingsRow>(Icon::Power, L"开机自动启动",
                                      L"登录 Windows 后自动打开本软件，最小化在任务栏里", false);
  start_ = startRow_->add<Toggle>();
  start_->onChanged = [this](bool on) {
    vm_.setAutostart(on);
    refresh();  // shows what the system took
  };
  done_ = addButton(L"完成", ButtonKind::Primary);
  done_->onClicked = [this] { close(); };
  refresh();
}

void SettingsDialog::refresh() {
  start_->value = vm_.autostart();
  invalidate();
}

float SettingsDialog::layoutBody(Point o, float width) {
  startRow_->bounds = {o.x + 20, o.y + 64, width - 40, 37};
  const Rect& r = startRow_->bounds;
  start_->bounds = {r.right() - Toggle::kWidth, std::round(r.cy() - Toggle::kHeight * 0.5f), Toggle::kWidth,
                    Toggle::kHeight};
  return 277.0f;
}

void SettingsDialog::paintBody(Canvas& c, Point o, float width) {
  const float x = o.x + 20, w = width - 40;
  const TextStyle group = ts(11.5f, cosmos::lit, true);
  c.text(L"启动", Rect{x, o.y + 48, 200, 16}, group);
  c.text(L"关于", Rect{x, o.y + 114, 200, 16}, group);
  c.appIcon(Rect{x, o.y + 140, 48, 48});
  c.text(L"无线扩展屏", Rect{o.x + 82, o.y + 143, w - 62, 22}, ts(16, theme::text, true));
  c.text(L"电脑端 · 版本 " + vm_.appVersion(), Rect{o.x + 82, o.y + 168, w - 62, 17}, ts(12, cosmos::note));
  c.text(kAbout, Rect{x, o.y + 204, w, 42}, wrapped(12.5f, theme::muted, 20.0f));
  c.text(L"本软件以 GPL-3.0 许可证开源", Rect{x, o.y + 252, w, 18}, ts(12, cosmos::note));
}

void SettingsDialog::layoutFooter(const Rect& k, float top) {
  const float w = done_->preferredWidth();
  done_->bounds = {k.right() - 20 - w, top + 10, w, done_->preferredHeight()};
}

void SettingsDialog::paintFooter(Canvas& c, const Rect& k, float top) {
  c.text(L"修改后立即生效", Rect{k.x + 20, top + 1, 220, k.bottom() - top - 1}, ts(11.5f, cosmos::note));
}

}  // namespace ed::host
