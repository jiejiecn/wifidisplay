// SPDX-License-Identifier: GPL-3.0-only
// The view model of the real Display: settings kept in display.json and the state the runtime reports.
// UI thread only.
#pragma once
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "display_view_model.h"
#include "ed/display/decoder.h"

namespace ed::display {

// %LOCALAPPDATA%\ExtendedDisplay, or ED_DATA_DIR when set.
std::filesystem::path dataDirectory();

std::wstring widen(const std::string& utf8);
std::string narrow(const std::wstring& wide);

class LiveDisplayViewModel : public IDisplayViewModel {
 public:
  // An empty directory keeps everything in memory (screenshots).
  explicit LiveDisplayViewModel(const std::filesystem::path& directory);

  std::optional<LiveInfo> live() const override { return live_; }

  bool hasPairedHost() const override { return paired_; }
  PairedHostInfo pairedHost() const override { return host_; }
  void unpairHost() override {
    if (onUnpair) onUnpair();
  }
  PairingInfo pairing() const override { return pairing_; }
  void regenerateCode() override {
    if (onNewCode) onNewCode();
  }
  void tickPairing() override {}  // the runtime reports the countdown
  std::wstring autoStartError() const override { return autoStartError_; }

  DisplaySettings settings() const override { return settings_; }
  void setSettings(const DisplaySettings& s) override;
  std::vector<std::wstring> gpuChoices() const override;

  RuntimeStats runtime() const override { return runtime_; }
  void tickRuntime() override {}

  void setLive(LiveInfo info) { live_ = std::move(info); }
  void setRuntime(RuntimeStats stats) { runtime_ = std::move(stats); }
  void setPairing(bool paired, PairedHostInfo host, PairingInfo pairing) {
    paired_ = paired;
    host_ = std::move(host);
    pairing_ = std::move(pairing);
  }
  // Re-reads the registry (the value can be changed elsewhere). True if the toggle changed.
  bool reloadAutoStart();
  DecodeConfig decodeConfig() const;  // from the decoder and GPU choice

  std::function<void()> onSettingsChanged;
  std::function<void()> onUnpair;
  std::function<void()> onNewCode;

 private:
  void load();
  void save() const;

  std::filesystem::path file_;  // empty = not persisted
  DisplaySettings settings_;
  bool paired_ = false;
  PairedHostInfo host_;
  PairingInfo pairing_;
  std::wstring autoStartError_;
  std::vector<AdapterInfo> adapters_;
  std::wstring savedGpu_;  // kept while that GPU is absent
  LiveInfo live_;
  RuntimeStats runtime_;
};

}  // namespace ed::display
