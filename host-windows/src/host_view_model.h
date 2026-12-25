// SPDX-License-Identifier: GPL-3.0-only
// Data contract between the Host UI and the Host core: LiveHostViewModel, or MockHostViewModel for --demo and
// screenshots.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "ed/codec/codec_options.h"

namespace ed::host {

enum class ScreenState { Connected, Connecting, Reconnecting, Disconnected };

// "更多设置" (advanced) values of one screen.
struct AdvancedSettings {
  ed::codec::EncoderKind encoder = ed::codec::EncoderKind::Auto;  // R8a
  std::wstring gpu = L"自动选择";       // R8: user selected GPU
  bool encrypt = false;                // R9: video encryption, default OFF
};

struct ScreenInfo {
  int id = 0;
  std::wstring name;
  std::wstring typeLabel;       // 安卓电视 / Windows 电脑
  ScreenState state = ScreenState::Disconnected;
  std::wstring subtitle;        // 已配对 · 上次连接 ...
  int width = 1920, height = 1080;
  int fps = ed::codec::kDefaultFps;
  float mbps = ed::codec::kDefaultKbps / 1000.0f;  // R4
  AdvancedSettings advanced;
  std::wstring error;           // why the last connection ended; on its own line in its row
  std::wstring note;            // the same line, not as an error
  bool needsPairing = false;    // the button reads 配对 and asks for the code
  bool removable = false;       // its dialog offers 删除这台屏幕
  bool ready = false;           // online and can be connected to (在线屏幕提示); a hint only
};

// Whether the screen is shown as ready: the views do not work this out themselves.
inline bool canConnect(const ScreenInfo& s) { return s.ready && s.state == ScreenState::Disconnected; }

// True when the settings a screen's dialog can change differ (应用更改 is shown then).
inline bool settingsDiffer(const ScreenInfo& a, const ScreenInfo& b) {
  return a.width != b.width || a.height != b.height || a.fps != b.fps || a.mbps != b.mbps ||
         a.advanced.gpu != b.advanced.gpu || a.advanced.encoder != b.advanced.encoder ||
         a.advanced.encrypt != b.advanced.encrypt;
}

// `screen` with the settings of `chosen`; its name, state and texts stay as they are.
inline ScreenInfo withSettings(ScreenInfo screen, const ScreenInfo& chosen) {
  screen.width = chosen.width;
  screen.height = chosen.height;
  screen.fps = chosen.fps;
  screen.mbps = chosen.mbps;
  screen.advanced = chosen.advanced;
  return screen;
}

struct NearbyScreen {
  std::wstring id;
  std::wstring name;
  std::wstring status;          // 可配对
  std::wstring action;          // button text; empty = no button
  bool available = true;        // green status, otherwise grey
};

// A paired display that is online, for the tray menu.
struct OnlineDisplay {
  std::wstring id;  // the display's device id
  std::wstring name;
  ScreenState state = ScreenState::Disconnected;
};

// A connection picked in the tray menu that did not come about after all.
struct QuickFailure {
  std::wstring name, message;
  bool needsCode = false;  // the code (or the 配对 button) is needed
  bool saved = true;       // it has a row in the main view; otherwise the message is on 添加屏幕
};

// What the tray menu's connect needs from the window at once.
enum class QuickConnect { Quiet, ShowScreens, ShowConnect };

// The dialog that asks for the 6 digits a display shows.
struct PairDialogState {
  bool open = false;
  std::wstring name;     // of the display, may be empty
  bool busy = false;     // 正在配对…
  std::wstring error;
  std::wstring digits;   // what a fresh dialog shows (screenshots)
  unsigned serial = 0;   // changes when the typed digits have to be cleared
};

// The card above the screens while the virtual display driver is missing or out of date.
struct DriverCardState {
  bool visible = false;
  std::wstring title, text;
  std::wstring button;   // empty = no button
  bool busy = false;     // the button is disabled
  bool failed = false;   // the text is an error
  bool screensWork = false;  // only an update: connected screens are extended screens already
};

// One monitor of the Windows desktop, for the arrangement.
struct MonitorBox {
  enum class Kind { Primary, Physical, Virtual1, Virtual2 };
  std::wstring name, res;
  int x = 0, y = 0, w = 0, h = 0;
  Kind kind = Kind::Physical;
};

// One entry of the 使用显卡 list. [0] is 自动选择 (vendor unused), then the real GPUs in enumeration order.
struct GpuChoice {
  std::wstring name;
  ed::codec::GpuVendor vendor = ed::codec::GpuVendor::Other;
};

// Vendors the encoder list is built from: the chosen GPU, or every GPU for 自动选择 (index 0).
inline std::vector<ed::codec::GpuVendor> vendorsFor(const std::vector<GpuChoice>& gpus, size_t index) {
  std::vector<ed::codec::GpuVendor> out;
  for (size_t i = 1; i < gpus.size(); ++i)
    if (index == 0 || index == i) out.push_back(gpus[i].vendor);
  return out;
}

class IHostViewModel {
 public:
  virtual ~IHostViewModel() = default;

  virtual std::vector<ScreenInfo> screens() const = 0;
  virtual void updateScreen(const ScreenInfo& s) = 0;  // apply changes
  virtual void connect(int screenId) = 0;
  virtual void disconnect(int screenId) = 0;

  virtual std::vector<NearbyScreen> nearby() const = 0;
  virtual std::vector<GpuChoice> gpuChoices() const = 0;

  virtual std::wstring appVersion() const = 0;
  virtual std::wstring computerName() const = 0;  // this computer's, for the head of the main view

  virtual std::wstring nearbyMessage() const { return {}; }  // why a button of the list did nothing
  virtual void activateNearby(const std::wstring& /*id*/) {}
  virtual PairDialogState pairDialog() const { return {}; }
  virtual void submitCode(const std::wstring& /*code*/) {}
  virtual void closePairDialog() {}
  virtual DriverCardState driverCard() const { return {}; }
  virtual void installDriver() {}
  // Empty: the pages draw the mockup's arrangement.
  virtual std::vector<MonitorBox> monitors() const { return {}; }
  virtual bool autostart() const { return false; }
  virtual void setAutostart(bool /*on*/) {}
  // 低延迟模式, for all screens (docs/02-architecture.md section 3.5). Not available until detected.
  virtual bool lowLatencyAvailable() const { return false; }
  virtual bool lowLatency() const { return false; }
  virtual void setLowLatency(bool /*on*/) {}
  virtual void setConnectPageVisible(bool /*visible*/) {}

  // ---- tray menu
  virtual std::vector<OnlineDisplay> onlineDisplays() const { return {}; }
  virtual QuickConnect connectOnline(const std::wstring& /*id*/) { return QuickConnect::Quiet; }
  // Keep looking for displays while the window is hidden.
  virtual void setBackgroundBrowsing(bool /*on*/) {}

  // ---- Real operation only; the defaults are what the mock needs.
  // True: texts and layout map follow what is really there.
  virtual bool live() const { return false; }
  virtual void remove(int /*screenId*/) {}
  // 手动输入地址. The outcome shows in connectStatus(), pairDialog() or through onConnected.
  virtual void connectAddress(const std::wstring& /*address*/) {}
  struct ConnectStatus {
    bool busy = false;     // connecting to the typed address
    bool failed = false;   // message is an error
    std::wstring message;  // empty: nothing to say
  };
  virtual ConnectStatus connectStatus() const { return {}; }
  virtual void cancelConnect() {}
  struct Size {
    int width = 2560, height = 1440;
  };
  virtual Size primaryScreen() const { return {}; }

  // Both are called on the UI thread.
  std::function<void()> onChanged;    // anything above changed
  std::function<void()> onConnected;  // a connection to a typed, discovered or paired display succeeded
  std::function<void(const QuickFailure&)> onQuickFailure;
};

}  // namespace ed::host
