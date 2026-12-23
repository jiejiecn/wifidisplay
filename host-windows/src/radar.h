// SPDX-License-Identifier: GPL-3.0-only
// The radar beside 添加屏幕 (mockup v7/05): the still picture, its sweep turning and the specks it lights.
#pragma once
#include "ed/ui/cosmos.h"

namespace ed::host {

inline constexpr double kRadarDegreesPerSecond = 360.0 / 4.5;
// The specks of radar-top.png, in its 432 x 432.
inline constexpr ed::ui::Point kRadarSpecks[] = {{96, 112}, {367, 282}, {250, 354},
                                                 {191, 67}, {59, 239},  {293, 273}};

// How brightly a speck glows (0..1) once the sweep has turned `swept` degrees in all from the still picture: full
// as the bright edge reaches it, gone 60 degrees later. A speck not passed since the start is dark.
float speckGlow(double swept, ed::ui::Point speck);

// Where a speck is in a window of that size: the picture's centre moves with artPlace, the rest scales about it.
ed::ui::Point speckPlace(ed::ui::Size window, ed::ui::Point speck);

// The part of a window of that size the sweep changes.
ed::ui::Rect radarArea(ed::ui::Size window);

void drawRadar(ed::ui::Canvas& c, ed::ui::Size window, double swept);

}  // namespace ed::host
