// SPDX-License-Identifier: GPL-3.0-only
// Joins the DisplaySession to the window: the video child window with the D3D11 presenter, the overlay
// bitmaps, the live view model, screen wake lock, log lines and the --duration measurement run.
//
// Everything here runs on the UI thread, except the two session callbacks which only queue an event and
// post a message to the video window.
#pragma once
#include <windows.h>

#include <cstdint>
#include <memory>

#include "display_window.h"
#include "live_display_view_model.h"

namespace ed::display {

struct LiveOptions {
  std::uint16_t port = 47800;
  bool windowed = false;    // never full screen
  int durationSeconds = 0;  // > 0: quit by itself; implies windowed; JSON lines also go to stdout
};

class LiveRuntime {
 public:
  LiveRuntime(DisplayWindow& window, LiveDisplayViewModel& vm, LiveOptions options);
  ~LiveRuntime();
  LiveRuntime(const LiveRuntime&) = delete;
  LiveRuntime& operator=(const LiveRuntime&) = delete;

  // After the window was created.
  bool start(HINSTANCE instance);
  // Ends the session and releases the presenter while pumping messages. False when already busy doing so.
  bool shutdown();
  bool presentedAny() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ed::display
