// SPDX-License-Identifier: GPL-3.0-only
// The window background and the illustrations of screen-journey.html (hologram(), orbit(), .projected), drawn
// with CoreGraphics once per scene and pixel scale.
#pragma once
#import "ui_common.h"

namespace ed::mac {

enum class Scene {
  Plain,       // background only
  HoloStart,   // two panels and their orbits, placed for no screen
  HoloHome,    // ... for one screen and 关于
  HoloMulti,   // ... for two and more
  Radar,       // searching; `devices` icons on it (0..4)
  Projected,   // the projection screen of the code and the settings
};

struct SceneKey {
  Scene scene = Scene::Plain;
  int devices = 0;
};

constexpr CGFloat kWindowWidth = 896, kWindowHeight = 560;
// .projected: the centre of the screen and the slope of its skewY(-7deg).
constexpr CGFloat kProjectedX = 241, kProjectedY = 290, kProjectedSkew = -0.12278;

// Draws the whole window's picture, at the pixel scale of the current drawing context, with its top left corner at `origin` of a flipped view.
void drawScene(SceneKey key, NSPoint origin);
// How often a picture had to be rendered (tests).
int sceneRenderCount();

}  // namespace ed::mac
