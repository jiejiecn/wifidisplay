// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <random>

#include "display_view_model.h"

namespace ed::display {

class MockDisplayViewModel : public IDisplayViewModel {
 public:
  // deterministic: fixed values of mockup 03/04 (code 4 8 2 9 1 3, 118 s, 0 / 5, ...) used for --screenshot.
  explicit MockDisplayViewModel(bool deterministic);

  bool hasPairedHost() const override { return paired_; }
  PairedHostInfo pairedHost() const override { return host_; }
  void unpairHost() override { paired_ = false; }

  PairingInfo pairing() const override;
  void regenerateCode() override;
  void tickPairing() override;

  DisplaySettings settings() const override { return settings_; }
  void setSettings(const DisplaySettings& s) override { settings_ = s; }
  std::vector<std::wstring> gpuChoices() const override { return gpus_; }

  RuntimeStats runtime() const override { return stats_; }
  void tickRuntime() override;

 private:
  std::wstring randomCode();
  float gauss(float sigma);

  bool deterministic_;
  bool paired_ = true;
  PairedHostInfo host_{L"书房电脑", L"1 小时 24 分前"};
  std::wstring code_ = L"482913";
  int secondsLeft_ = 118;
  int attempts_ = 0;
  DisplaySettings settings_;
  std::vector<std::wstring> gpus_;
  RuntimeStats stats_;
  std::mt19937 rng_;
};

}  // namespace ed::display
