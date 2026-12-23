// SPDX-License-Identifier: GPL-3.0-only
// Data contract between the Display UI and the Display core: LiveDisplayViewModel (default) and
// MockDisplayViewModel (--demo, --screenshot). State names follow docs/03-protocol.md section 6 (Unpaired / Pairing / Paired / Busy).
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "ed/codec/codec_options.h"

namespace ed::display {

struct PairedHostInfo {
  std::wstring name;       // 书房电脑
  std::wstring lastSeen;   // 1 小时 24 分前
  bool operator==(const PairedHostInfo&) const = default;
};

// Pairing code state (docs/03-protocol.md section 2.1: 120 s lifetime, max 5 attempts per minute).
struct PairingInfo {
  static constexpr int kLifetimeSeconds = 120;
  static constexpr int kMaxAttempts = 5;
  std::wstring code = L"000000";  // 6 digits
  int secondsLeft = kLifetimeSeconds;
  int attempts = 0;
  float ringFraction = 1.0f;  // 0..1 of the countdown ring that is filled
  int lockSeconds = 0;        // > 0: too many attempts, no code can be used
  bool operator==(const PairingInfo&) const = default;
};

struct DisplaySettings {
  bool fullscreen = true;       // R10 全屏显示
  bool autoStart = true;        // R10 开机自动启动
  bool autoConnect = true;      // R10 自动连接
  bool showDebug = true;        // R11 显示调试信息
  bool vsync = true;            // R13 垂直同步
  int gpuIndex = 0;             // R8: index into gpuChoices(), 0 = 自动选择
  ed::codec::DecoderKind decoder = ed::codec::DecoderKind::Auto;  // R8a
  std::wstring deviceName = L"客厅电视";
};

// Live numbers of the running session (debug overlay, drawn locally by the display - R11).
struct RuntimeStats {
  std::wstring hostName = L"书房电脑";
  int width = 1920, height = 1080;
  int fps = ed::codec::kDefaultFps;
  float configuredMbps = ed::codec::kDefaultKbps / 1000.0f;
  float latencyMs = 36;   // 画面延迟 (end to end)
  float pcMs = 9;         // 电脑处理
  float netMs = 5;        // 网络传输
  float displayMs = 22;   // 屏幕显示
  float jitterMs = 4.1f;  // 网络波动
  float mbps = 9.8f;      // 网速
  float actualFps = 59.8f;
  float lossPct = 0.0f;   // 画面丢失
  std::wstring healthText = L"连接良好";
  std::vector<float> latencyHistory;  // newest last, ~21 samples
  float historyCenter = 36;           // latency drawn at the middle of the sparkline
  // False while a value has not been measured: it is then not shown (never filled in).
  bool latencyKnown = true, pcKnown = true, netKnown = true, displayKnown = true;
  bool jitterKnown = true, mbpsKnown = true, fpsKnown = true, lossKnown = true;
};

// What the real Display knows about itself; the mock has none.
struct LiveInfo {
  // Preparing: a computer is connected and has not started the picture yet.
  enum class State { NotListening, NoNetwork, Waiting, Preparing, Connected };
  State state = State::Waiting;
  std::vector<std::wstring> addresses;  // best first, with ":port" when it is not the default one
  std::wstring hostName;                // Preparing and Connected only
  std::wstring hostAddress;
  std::wstring notice;  // why the last session ended
  bool operator==(const LiveInfo&) const = default;
};

class IDisplayViewModel {
 public:
  virtual ~IDisplayViewModel() = default;

  virtual std::optional<LiveInfo> live() const { return std::nullopt; }

  // Paired computer (R6/R12: exclusive, unpair only from this local UI).
  virtual bool hasPairedHost() const = 0;
  virtual PairedHostInfo pairedHost() const = 0;
  virtual void unpairHost() = 0;  // back to pairing mode

  virtual PairingInfo pairing() const = 0;
  virtual void regenerateCode() = 0;  // 换一组数字: new code, attempts reset to 0
  virtual void tickPairing() = 0;     // call once per second (live window only)

  virtual DisplaySettings settings() const = 0;
  virtual void setSettings(const DisplaySettings& s) = 0;
  virtual std::wstring autoStartError() const { return {}; }  // the last change of 开机自动启动 failed
  virtual std::vector<std::wstring> gpuChoices() const = 0;  // [0] = 自动选择, then real adapters

  virtual RuntimeStats runtime() const = 0;
  virtual void tickRuntime() = 0;  // advance by 500 ms (live window only; screenshots never call it)
};

}  // namespace ed::display
