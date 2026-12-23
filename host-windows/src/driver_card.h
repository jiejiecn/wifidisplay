// SPDX-License-Identifier: GPL-3.0-only
// What the driver card of the main view says (docs/02-architecture.md section 3.3, 界面规则). Pure, so that the mock and
// the tests use the same words.
#pragma once
#include <string>

#ifdef _WIN32
#include "ed/host/driver_status.h"
#endif
#include "host_view_model.h"

namespace ed::host {

#ifdef _WIN32

enum class Install { Idle, Running, Failed, Refused, NeedsRestart, Done };

struct DriverCardInput {
  DriverState state = DriverState::NotInstalled;
  bool updateAvailable = false;   // usable, but without the 75 Hz modes
  bool screensAvailable = false;  // virtual screens can be had
  Install install = Install::Idle;
  bool updatingModes = false;  // the running (or finished) installation was started to get the 75 Hz modes
  std::wstring problem;        // Install::Failed
};

inline DriverCardState driverCardFor(const DriverCardInput& in) {
  DriverCardState card;
  // Screens work and only the 75 Hz modes are missing: nothing may claim that the primary screen is shown.
  // While that update runs the component looks broken, so the card remembers what it was started for.
  const bool outdated = in.state == DriverState::Installed && in.updateAvailable;
  const bool modes = outdated || (in.updatingModes && (in.install == Install::Running ||
                                                        in.install == Install::NeedsRestart ||
                                                        (in.install == Install::Done && !in.screensAvailable)));
  if (in.screensAvailable && !modes) return card;
  card.visible = true;
  card.screensWork = modes;
  // What the button does, in the words of this state.
  const wchar_t* verb = L"安装";
  const wchar_t* now = L"现在显示的是主屏画面";
  card.title = L"还差一步：安装扩展屏组件";
  card.text = std::wstring(L"安装后，连接的屏幕才会成为独立的扩展屏；") + now;
  if (modes) {
    verb = L"更新";
    now = L"现在最高 60 帧/秒";
    card.title = L"扩展屏组件需要更新";
    card.text = std::wstring(L"更新后可以使用 75 帧/秒；") + now;
  } else if (in.state == DriverState::Broken) {
    verb = L"修复";
    card.title = L"扩展屏组件没有正常运行";
    card.text = std::wstring(L"点“修复”重新安装；") + now;
  } else if (in.state == DriverState::UpdateNeeded) {
    verb = L"更新";
    card.title = L"扩展屏组件需要更新";
    card.text = std::wstring(L"更新后，连接的屏幕才会成为独立的扩展屏；") + now;
  }
  card.button = verb;
  Install install = in.install;
  // The installer reported success and the modes are still missing: offer it again.
  if (install == Install::Done && outdated && in.screensAvailable) install = Install::Idle;
  switch (install) {
    case Install::Idle: break;
    case Install::Running:
    case Install::Done:
      card.text = std::wstring(L"正在") + verb + L"，请在系统弹出的窗口里选择“是”，然后稍等片刻…";
      card.button = std::wstring(L"正在") + verb + L"…";
      card.busy = true;
      break;
    case Install::Refused:
      card.text = std::wstring(L"没有") + verb + L"。需要时可以再点“" + verb + L"”；" + now;
      break;
    case Install::Failed:
      card.text = in.problem;
      card.button = L"重试";
      card.failed = true;
      break;
    case Install::NeedsRestart:
      card.title = L"扩展屏组件已安装，需要重启电脑";
      card.text = modes ? L"重启后可以使用 75 帧/秒" : L"重启后，连接的屏幕会成为独立的扩展屏";
      card.button.clear();
      break;
  }
  return card;
}

#else

// macOS has no component to install: the card asks for the screen recording permission instead
// (docs/02-architecture.md section 3.4).
enum class CaptureAccess {
  Allowed,
  Needed,
  Restart,  // allowed in System Settings, which macOS only applies to a program started afterwards
};

struct PermissionCardInput {
  CaptureAccess access = CaptureAccess::Allowed;
  bool virtualDisplays = true;  // this macOS version can make virtual screens
};

inline DriverCardState driverCardFor(const PermissionCardInput& in) {
  DriverCardState card;
  if (in.access == CaptureAccess::Allowed && in.virtualDisplays) return card;
  card.visible = true;
  if (in.access == CaptureAccess::Needed) {
    card.title = L"还差一步：允许录制屏幕";
    card.text = L"允许后，才能把画面送到屏幕上";
    card.button = L"打开系统设置";
  } else if (in.access == CaptureAccess::Restart) {
    card.title = L"已经允许，重新打开后生效";
    card.text = L"重新打开本软件，才能把画面送到屏幕上";
    card.button = L"重新打开";
  } else {
    card.title = L"这个系统版本不支持扩展屏";
    card.text = L"连接的屏幕会显示主屏画面";
  }
  return card;
}

#endif

}  // namespace ed::host
