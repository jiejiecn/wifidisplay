// SPDX-License-Identifier: GPL-3.0-only
// 在线屏幕提示 of the main view (docs/02-architecture.md section 3.3): which screens are ready, the order of the rows
// and how their animations go with time. Shared by both Host windows; nothing here knows about a platform.
#pragma once
#include <algorithm>
#include <optional>
#include <vector>

#include "host_view_model.h"

namespace ed::host {

// Sets ScreenInfo::ready. `seen`: the saved screens that discovery sees with no connection running to them
// (ScreenManager::online()). With `active` (ScreenManager::activeCount(), which also counts what is not in the list)
// at `limit` none is ready.
inline void markReady(std::vector<ScreenInfo>& screens, const std::vector<int>& seen, int active, int limit) {
  for (ScreenInfo& s : screens)
    s.ready = active < limit && s.state == ScreenState::Disconnected && !s.needsPairing &&
              std::find(seen.begin(), seen.end(), s.id) != seen.end();
}

// ---------------------------------------------------------------- order
// 0: can be connected to; 1: connecting, reconnecting or connected; 2: the others.
inline int screenGroup(const ScreenInfo& s) {
  if (canConnect(s)) return 0;
  return s.state != ScreenState::Disconnected ? 1 : 2;
}

// The ids in the order of the rows: by group, the saved order within one.
inline std::vector<int> screenOrder(std::vector<ScreenInfo> screens) {
  std::stable_sort(screens.begin(), screens.end(),
                   [](const ScreenInfo& a, const ScreenInfo& b) { return screenGroup(a) < screenGroup(b); });
  std::vector<int> ids;
  for (const ScreenInfo& s : screens) ids.push_back(s.id);
  return ids;
}

// While the pointer is on the rows none changes its place: those `shown` stay as they are, new ones follow them,
// removed ones are gone.
inline std::vector<int> keptOrder(const std::vector<int>& shown, const std::vector<ScreenInfo>& screens) {
  std::vector<int> ids;
  for (const int id : shown)
    if (std::any_of(screens.begin(), screens.end(), [id](const ScreenInfo& s) { return s.id == id; }))
      ids.push_back(id);
  for (const ScreenInfo& s : screens)
    if (std::find(ids.begin(), ids.end(), s.id) == ids.end()) ids.push_back(s.id);
  return ids;
}

// Whether rows that are in both changed places among themselves (rows that only come or go do not slide).
inline bool reordered(const std::vector<int>& before, const std::vector<int>& after) {
  std::ptrdiff_t last = -1;
  for (const int id : before) {
    const auto at = std::find(after.begin(), after.end(), id);
    if (at == after.end()) continue;
    if (at - after.begin() < last) return true;
    last = at - after.begin();
  }
  return false;
}

// The screens with these ids, in that order.
inline std::vector<ScreenInfo> inOrder(const std::vector<ScreenInfo>& screens, const std::vector<int>& ids) {
  std::vector<ScreenInfo> out;
  for (const int id : ids)
    for (const ScreenInfo& s : screens)
      if (s.id == id) out.push_back(s);
  return out;
}

// ---------------------------------------------------------------- time
inline constexpr double kSlideSeconds = 0.2;
inline constexpr double kPingSeconds = 1.6;
inline constexpr int kPingCount = 3;

// How much of the way to its new place a row has gone: 0..1, fast first.
inline float slideProgress(double seconds) {
  const double left = 1.0 - std::clamp(seconds / kSlideSeconds, 0.0, 1.0);
  return static_cast<float>(1.0 - left * left * left);
}

// The ring that spreads from the dot of a screen that became ready: its size relative to the dot, and its opacity.
struct Ping {
  float scale = 1.0f;
  float opacity = 0.0f;
};

// Nothing once all rounds are over.
inline std::optional<Ping> pingAt(double seconds) {
  if (seconds < 0 || seconds >= kPingSeconds * kPingCount) return std::nullopt;
  double t = seconds / kPingSeconds;
  t -= static_cast<int>(t);
  const float eased = static_cast<float>(1.0 - (1.0 - t) * (1.0 - t));
  return Ping{1.0f + 1.4f * eased, 0.8f * (1.0f - eased)};
}

}  // namespace ed::host
