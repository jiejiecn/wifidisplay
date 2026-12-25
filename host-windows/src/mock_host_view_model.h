// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "host_view_model.h"

namespace ed::host {

// Extra states for screenshots; the default is the mockup.
struct MockOptions {
  // "reconnecting", "error" (and the second screen failed), "two" (both connected), "none" (no screens);
  // 在线屏幕提示: "online", "mixed", "offline"
  std::wstring state;
  std::wstring driver;  // "missing", "installing", "failed", "restart", "refused", "broken", "update", "modes"
                        // macOS: "permission", "reopen", "unsupported"
  std::wstring dialog;  // "empty", "busy", "error"
  bool allNearby = false;  // all four kinds of rows
  // 低延迟模式: "off", "on", "tip" (on; the view opens the bubble), "none" (not offered).
  // Empty: "off" on Windows, "none" on macOS.
  std::wstring lowLatency;
};

class MockHostViewModel : public IHostViewModel {
 public:
  explicit MockHostViewModel(const MockOptions& options = {});

  std::vector<ScreenInfo> screens() const override { return screens_; }
  void updateScreen(const ScreenInfo& s) override;
  void connect(int screenId) override;
  void disconnect(int screenId) override;

  std::vector<OnlineDisplay> onlineDisplays() const override;
  QuickConnect connectOnline(const std::wstring& id) override;
  std::vector<NearbyScreen> nearby() const override;
  void activateNearby(const std::wstring& id) override;
  PairDialogState pairDialog() const override { return dialog_; }
  void submitCode(const std::wstring& code) override;
  void closePairDialog() override;
  DriverCardState driverCard() const override { return driver_; }
  void installDriver() override;
  std::vector<MonitorBox> monitors() const override { return monitors_; }
  bool autostart() const override { return autostart_; }
  void setAutostart(bool on) override { autostart_ = on; }
  bool lowLatencyAvailable() const override { return lowLatencyAvailable_; }
  bool lowLatency() const override { return lowLatency_; }
  void setLowLatency(bool on) override { lowLatency_ = on; }
  std::vector<GpuChoice> gpuChoices() const override {
#ifndef _WIN32
    // Only the system default GPU is listed on macOS.
    return {{L"自动选择"}, {L"Intel UHD Graphics 630", ed::codec::vendorFromPciId(0x8086)}};
#else
    return {{L"自动选择"},
            {L"NVIDIA GeForce RTX 4070", ed::codec::vendorFromPciId(0x10DE)},
            {L"Intel UHD Graphics 770", ed::codec::vendorFromPciId(0x8086)}};
#endif
  }

  std::wstring appVersion() const override { return L"" ED_VERSION; }
  std::wstring computerName() const override { return L"书房电脑"; }

 private:
  // Which screens are ready after a change to `screens_` or `seen_`.
  void updateReady();
  void changed() {
    if (onChanged) onChanged();
  }

  std::vector<ScreenInfo> screens_;
  std::vector<int> seen_;  // the screens the demo pretends to discover
  bool allNearby_ = false;
  bool autostart_ = false;
  bool lowLatencyAvailable_ = false;
  bool lowLatency_ = false;
  PairDialogState dialog_;
  DriverCardState driver_;
  std::vector<MonitorBox> monitors_;  // only for --state two: the arrangement as Windows would report it
};

}  // namespace ed::host
