// SPDX-License-Identifier: GPL-3.0-only
#include "mock_display_view_model.h"

#include <algorithm>

#include "ed/display/decoder.h"

namespace ed::display {

MockDisplayViewModel::MockDisplayViewModel(bool deterministic)
    : deterministic_(deterministic), rng_(deterministic ? 12345u : std::random_device{}()) {
  gpus_.push_back(L"自动选择");
  for (auto& a : enumerateAdapters()) gpus_.push_back(a.name);
  // Latency history of mockup 04 (polyline y values mapped back to ms, see runtime_view.cpp).
  const float ys[] = {19, 17, 20, 16, 18, 15, 18, 20, 17, 14, 18, 21, 19, 16, 18, 22, 19, 17, 15, 18, 16};
  for (float y : ys) stats_.latencyHistory.push_back(36.0f + 2.0f * (18.0f - y));
  if (!deterministic_) {
    code_ = randomCode();
    secondsLeft_ = PairingInfo::kLifetimeSeconds;
  }
}

std::wstring MockDisplayViewModel::randomCode() {
  std::uniform_int_distribution<int> d(0, 9);
  std::wstring s;
  for (int i = 0; i < 6; ++i) s.push_back(static_cast<wchar_t>(L'0' + d(rng_)));
  return s;
}

float MockDisplayViewModel::gauss(float sigma) {
  std::normal_distribution<float> d(0.0f, sigma);
  return d(rng_);
}

PairingInfo MockDisplayViewModel::pairing() const {
  PairingInfo p;
  p.code = code_;
  p.secondsLeft = secondsLeft_;
  p.attempts = attempts_;
  // Mockup 03 draws the ring at 85 % for "118 s"; the deterministic screenshot keeps that picture.
  p.ringFraction = deterministic_ ? 0.85f : static_cast<float>(secondsLeft_) / PairingInfo::kLifetimeSeconds;
  return p;
}

void MockDisplayViewModel::regenerateCode() {
  code_ = randomCode();
  secondsLeft_ = PairingInfo::kLifetimeSeconds;
  attempts_ = 0;
}

void MockDisplayViewModel::tickPairing() {
  if (--secondsLeft_ <= 0) regenerateCode();
}

void MockDisplayViewModel::tickRuntime() {
  RuntimeStats& s = stats_;
  s.pcMs = std::clamp(s.pcMs + gauss(0.6f), 6.0f, 14.0f);
  s.netMs = std::clamp(s.netMs + gauss(0.5f), 2.0f, 14.0f);
  s.displayMs = std::clamp(s.displayMs + gauss(1.0f), 14.0f, 34.0f);
  s.latencyMs = s.pcMs + s.netMs + s.displayMs;
  s.jitterMs = std::clamp(s.jitterMs + gauss(0.4f), 0.5f, 12.0f);
  s.mbps = std::clamp(s.mbps + gauss(0.25f), 8.0f, 11.0f);
  s.actualFps = std::clamp(s.actualFps + gauss(0.2f), 55.0f, 60.0f);
  s.lossPct = std::clamp(s.lossPct + gauss(0.05f), 0.0f, 3.0f);
  if (s.lossPct < 0.05f) s.lossPct = 0.0f;
  s.healthText = (s.latencyMs > 55.0f || s.lossPct > 1.0f) ? L"连接一般" : L"连接良好";
  s.latencyHistory.push_back(s.latencyMs);
  if (s.latencyHistory.size() > 21) s.latencyHistory.erase(s.latencyHistory.begin());
}

}  // namespace ed::display
