// SPDX-License-Identifier: GPL-3.0-only
// The two views of the Display window: main / pairing (mockups v5) and runtime (mockup 04).
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "demo_frame_renderer.h"
#include "display_view_model.h"
#include "ed/ui/widgets.h"

namespace ed::display {

// Services the views need from the shell.
struct DisplayServices {
  IDisplayViewModel* vm = nullptr;
  std::function<void()> confirmUnpair;     // opens the in-window confirmation dialog
  std::function<void()> openSettings;      // opens the 设置 dialog
  std::function<void()> settingsChanged;   // device name / settings changed
  std::function<void()> returnToPicture;   // 返回画面 (a computer is connected)
};

// ---------------------------------------------------------------- main / pairing view
class ConfigView : public ed::ui::Widget {
 public:
  explicit ConfigView(DisplayServices& svc);
  ~ConfigView() override;

  void refresh();    // re-read the whole view model
  void layout() override;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// A rendered overlay element: premultiplied BGRA in physical pixels of the video window.
struct OverlayImage {
  int x = 0, y = 0, width = 0, height = 0;
  std::vector<std::uint8_t> pixels;  // width * 4 bytes per row
};

// ---------------------------------------------------------------------------- runtime view
class RuntimeView : public ed::ui::Widget {
 public:
  explicit RuntimeView(DisplayServices& svc);

  // Called when the view becomes active. `live` = interactive window (the hint pill auto-hides after 5 s).
  void onEnter(bool live);
  void onTick();  // 500 ms: hint auto hide
  void paintSelf(ed::ui::Canvas& c) override;
  void setWindowed(bool windowed) { windowed_ = windowed; }  // changes the hint text

  // Live only: the pills, debug panel and hint over a video of `area` logical px, each in its own
  // small bitmap at `scale` pixels per logical px.
  std::vector<OverlayImage> renderOverlays(ed::ui::Size area, float scale) const;

 private:
  // Pills and hint go away together after a few seconds unless debug information is on.
  bool pillsVisible() const { return hintVisible_ || svc_.vm->settings().showDebug; }
  std::wstring hintText() const;

  DisplayServices& svc_;
  DemoFrameRenderer frame_;  // replace by the video presenter
  bool live_ = false;
  bool hintVisible_ = true;
  bool windowed_ = false;
  unsigned long long hintDeadline_ = 0;
};

}  // namespace ed::display
