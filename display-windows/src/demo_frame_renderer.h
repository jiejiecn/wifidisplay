// SPDX-License-Identifier: GPL-3.0-only
// Draws the demo "remote desktop" of mockup 04 (wallpaper with grid, spreadsheet window, task manager window,
// taskbar). In the real product the runtime view shows the decoded video instead; this class is the single
// seam to replace by the video presenter (same paint(Canvas&, Rect) contract).
#pragma once
#include "ed/ui/canvas.h"

namespace ed::display {

class DemoFrameRenderer {
 public:
  // Paints the frame into `area` (uniformly scaled from the 1278x798 design size of the mockup).
  void paint(ed::ui::Canvas& c, const ed::ui::Rect& area) const;
};

// CSS style `box-shadow: 0 dy blur color` (gaussian, sigma = blur / 2) approximated by nested translucent
// rounded rectangles placed at the quantiles of the normal distribution. Smoother than Canvas::shadow().
void softShadow(ed::ui::Canvas& c, const ed::ui::Rect& r, float radius, float dy, float blur, ed::ui::Color color);

}  // namespace ed::display
