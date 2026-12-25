// SPDX-License-Identifier: GPL-3.0-only
// Icons drawn as Direct2D geometry, replicating the 24x24 SVG icons of the mockups (stroke style).
#pragma once
#include "ed/ui/canvas.h"

namespace ed::ui {

enum class Icon {
  Monitor,      // screen on stand
  Tv,           // wide screen on a stand (this display)
  Refresh,      // two arrows in a circle
  Arrange,      // two monitors side by side
  Wifi,         // connect
  Info,         // circle with i
  Trend,        // status / trend line
  Power,        // power symbol
  Clock,        // circle with hands
  Lines,        // text lines
  Chip,         // GPU / chip
  Window,       // plain rounded rectangle
  TitledWindow, // the same with a title bar
  Taskbar,      // window with divider
  Grid,         // four filled squares
  Disc,         // circle in circle
  Play,         // rounded rectangle with a play triangle (decoder)
  Sliders,      // two sliders (settings)
  Laptop,       // notebook computer
  Close,        // cross
  Plus,         // add
  Back,         // chevron to the left
  Resolution,   // screen with two corners
  Lock,         // padlock
  Bolt,         // lightning
  Warn,         // circle with !
};

// Draw `icon` into the square starting at `topLeft` with edge length `size` (SVG viewBox 24 scaled).
// stroke width is `strokeUnits` in viewBox units (mockup uses 1.7).
void drawIcon(Canvas& c, Icon icon, Point topLeft, float size, Color color, float strokeUnits = 1.7f);

// Window caption glyphs (thin, 10 px).
void drawCaptionGlyph(Canvas& c, int kind /*0 min,1 max,2 restore,3 close*/, Point center, Color color);

// Chevron (down / up) used by selects and "more settings" links.
void drawChevron(Canvas& c, Point center, bool down, Color color, float size = 4.2f, float w = 1.4f);

}  // namespace ed::ui
