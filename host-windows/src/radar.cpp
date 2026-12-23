// SPDX-License-Identifier: GPL-3.0-only
#include "radar.h"

#include <cmath>

namespace ed::host {

using namespace ed::ui;

namespace {
constexpr double kEdge = 46.0;   // the bright edge in the still picture, clockwise from 12 o'clock
constexpr double kFade = 60.0;   // degrees of turn a glow lasts (0.75 s)
constexpr float kCentre = 216.0f;
}  // namespace

float speckGlow(double swept, Point speck) {
  const double bearing = std::atan2(speck.x - kCentre, kCentre - speck.y) * 180.0 / 3.14159265358979;
  double since = std::fmod(kEdge + swept - bearing, 360.0);  // degrees since the edge passed
  if (since < 0) since += 360.0;
  if (since > swept || since >= kFade) return 0;
  const float left = static_cast<float>(1.0 - since / kFade);
  return left * left;
}

Point speckPlace(Size window, Point speck) {
  const cosmos::ArtPlace at = cosmos::artPlace(window, cosmos::kRadar.centreX, cosmos::kRadar.centreY);
  return {at.x + (speck.x - kCentre) * at.scale, at.y + (speck.y - kCentre) * at.scale};
}

Rect radarArea(Size window) {
  const cosmos::Art& art = cosmos::kRadar;
  const cosmos::ArtPlace at = cosmos::artPlace(window, art.centreX, art.centreY);
  const float w = art.width * at.scale, h = art.height * at.scale;
  return Rect{at.x - w * 0.5f, at.y - h * 0.5f, w, h}.inset(-2);
}

void drawRadar(Canvas& c, Size window, double swept) {
  cosmos::drawArt(c, window, cosmos::kRadar);
  cosmos::drawArt(c, window, cosmos::kRadarSweep, static_cast<float>(std::fmod(swept, 360.0)));
  cosmos::drawArt(c, window, cosmos::kRadarTop);
  const Color light = Color::rgb(0x99ffff);
  const cosmos::Art& art = cosmos::kRadar;
  const float scale = cosmos::artPlace(window, art.centreX, art.centreY).scale;
  for (const Point speck : kRadarSpecks) {
    const float glow = speckGlow(swept, speck);
    if (glow <= 0) continue;
    const Point at = speckPlace(window, speck);
    const float r = 13.0f * scale;
    c.fillRadial({at.x - r, at.y - r, 2 * r, 2 * r}, {at.x, at.y}, r, r, light.withAlpha(0.85f * glow), 1.0f);
    c.fillEllipse({at.x, at.y}, 3.0f * scale, 3.0f * scale, light.withAlpha(glow));
  }
}

}  // namespace ed::host
