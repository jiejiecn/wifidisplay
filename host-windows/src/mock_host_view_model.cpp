// SPDX-License-Identifier: GPL-3.0-only
#include "mock_host_view_model.h"

#include "driver_card.h"
#include "screen_order.h"

namespace ed::host {

MockHostViewModel::MockHostViewModel(const MockOptions& options) : allNearby_(options.allNearby) {
#ifdef _WIN32
  lowLatencyAvailable_ = options.lowLatency != L"none";
#else
  lowLatencyAvailable_ = !options.lowLatency.empty() && options.lowLatency != L"none";
#endif
  lowLatency_ = options.lowLatency == L"on" || options.lowLatency == L"tip";
  ScreenInfo a;
  a.id = 1;
  a.name = L"客厅电视";
  a.typeLabel = L"安卓电视";
  a.state = ScreenState::Connected;
  a.subtitle = L"已配对 · 上次连接 2 分钟前";
  a.width = 1920;
  a.height = 1080;
  screens_.push_back(a);

  ScreenInfo b;
  b.id = 2;
  b.name = L"书房平板";
  b.typeLabel = L"Windows 电脑";
  b.state = ScreenState::Disconnected;
  b.subtitle = L"已配对 · 上次连接 昨天 22:14";
  b.width = 2560;
  b.height = 1440;
  screens_.push_back(b);

  if (options.state == L"reconnecting" || options.state == L"error") {
    screens_[0].state = ScreenState::Reconnecting;
    screens_[0].subtitle = L"已配对 · 上次连接 刚刚";
    screens_[0].note = L"连接中断了，正在重新连接…";
    if (options.state == L"error") screens_[1].error = L"连不上这台屏幕，请检查地址，并确认它已打开显示端程序";
  } else if (options.state == L"none") {
    screens_.clear();
  } else if (options.state == L"two") {
    screens_[1].state = ScreenState::Connected;
    screens_[1].subtitle = L"已配对 · 刚刚连接";
    using Kind = MonitorBox::Kind;
    monitors_ = {{L"主屏幕", L"2560 × 1440", 0, 0, 2560, 1440, Kind::Primary},
                 {L"DELL U2419H", L"1080 × 1920", -1080, -240, 1080, 1920, Kind::Physical},
                 {L"客厅电视", L"1920 × 1080", 2560, 0, 1920, 1080, Kind::Virtual1},
                 {L"书房平板", L"2560 × 1440", 4480, 0, 2560, 1440, Kind::Virtual2}};
  } else if (options.state == L"online" || options.state == L"mixed" || options.state == L"offline") {
    ScreenInfo projector = a, desktop = b;
    projector.name = L"客厅投影仪";
    projector.state = ScreenState::Disconnected;
    projector.subtitle = L"已配对 · 上次连接 昨天 21:25";
    desktop.name = L"DESKTOP-T00NS16";
    desktop.subtitle = L"已配对 · 上次连接 刚刚";
    // The saved order differs from the order shown, so that a screenshot shows the sorting.
    screens_ = {projector, desktop};
    if (options.state == L"online") {
      seen_ = {desktop.id};
    } else if (options.state == L"mixed") {
      desktop.state = ScreenState::Connected;
      desktop.subtitle = L"已配对 · 刚刚连接";
      ScreenInfo tablet = b;
      tablet.id = 3;
      tablet.subtitle = L"已配对 · 上次连接 周一 20:10";
      screens_ = {desktop, projector, tablet};
      seen_ = {projector.id};
    }
  }
  updateReady();
#ifdef _WIN32
  if (!options.driver.empty()) {
    DriverCardInput card;
    if (options.driver == L"installing") {
      card.install = Install::Running;
    } else if (options.driver == L"failed") {
      card.install = Install::Failed;
      card.problem = L"安装没有成功，可以再试一次";
    } else if (options.driver == L"restart") {
      card.install = Install::NeedsRestart;
    } else if (options.driver == L"broken") {
      card.state = DriverState::Broken;
    } else if (options.driver == L"update") {
      card.state = DriverState::UpdateNeeded;
    } else if (options.driver == L"refused") {
      card.install = Install::Refused;
    } else if (options.driver == L"modes") {  // only the 75 Hz modes are missing: screens work
      card.state = DriverState::Installed;
      card.updateAvailable = card.screensAvailable = true;
    }
    driver_ = driverCardFor(card);
  }
#else
  if (!options.driver.empty()) {
    PermissionCardInput card;
    if (options.driver == L"permission") {
      card.access = CaptureAccess::Needed;
    } else if (options.driver == L"reopen") {
      card.access = CaptureAccess::Restart;
    } else if (options.driver == L"unsupported") {
      card.virtualDisplays = false;
    }
    driver_ = driverCardFor(card);
  }
#endif
  if (!options.dialog.empty()) {
    dialog_ = {true, L"客厅电视"};
    if (options.dialog == L"busy") {
      dialog_.busy = true;
      dialog_.digits = L"483920";
    } else if (options.dialog == L"error") {
      dialog_.error = L"配对码不对，请再试一次";
    }
  }
}

void MockHostViewModel::updateReady() {
  int active = 0;  // the demo has no attempts beside its list
  for (const auto& s : screens_) active += s.state != ScreenState::Disconnected ? 1 : 0;
  markReady(screens_, seen_, active, 2);
}

std::vector<OnlineDisplay> MockHostViewModel::onlineDisplays() const {
  std::vector<OnlineDisplay> list;
  for (const auto& s : screens_) list.push_back({std::to_wstring(s.id), s.name, s.state});
  return list;
}

QuickConnect MockHostViewModel::connectOnline(const std::wstring& id) {
  for (const auto& s : screens_)
    if (std::to_wstring(s.id) == id) connect(s.id);
  changed();
  return QuickConnect::Quiet;
}

std::vector<NearbyScreen> MockHostViewModel::nearby() const {
  std::vector<NearbyScreen> list{{L"1", L"会议室投影", L"可配对", L"配对"}};
  if (allNearby_) {
    list.push_back({L"2", L"客厅电视", L"已配对", L"连接"});
    list.push_back({L"3", L"前台看板", L"已被其他电脑使用", L"", false});
    list.push_back({L"4", L"旧笔记本", L"版本不同，请更新软件", L"", false});
  }
  return list;
}

void MockHostViewModel::activateNearby(const std::wstring& id) {
  for (const auto& n : nearby()) {
    if (n.id != id || n.action != L"配对") continue;
    dialog_ = {true, n.name};
    ++dialog_.serial;
    changed();
  }
}

// The demo has no display to talk to: every code is wrong.
void MockHostViewModel::submitCode(const std::wstring&) {
  dialog_.error = L"配对码不对，请再试一次";
  ++dialog_.serial;
  changed();
}

void MockHostViewModel::closePairDialog() {
  dialog_.open = false;
  changed();
}

void MockHostViewModel::installDriver() {
  driver_.text = L"这是演示模式，没有安装任何东西";
  changed();
}

void MockHostViewModel::updateScreen(const ScreenInfo& s) {
  for (auto& e : screens_)
    if (e.id == s.id) e = s;
}

void MockHostViewModel::connect(int id) {
  for (auto& e : screens_)
    if (e.id == id) {
      e.state = ScreenState::Connected;
      e.error.clear();
      e.subtitle = L"已配对 · 刚刚连接";
    }
  updateReady();
}

void MockHostViewModel::disconnect(int id) {
  for (auto& e : screens_)
    if (e.id == id) {
      e.state = ScreenState::Disconnected;
      e.subtitle = L"已配对 · 上次连接 刚刚";
      seen_.push_back(id);  // it stays in reach, so that the demo can connect to it again
    }
  updateReady();
}

}  // namespace ed::host
