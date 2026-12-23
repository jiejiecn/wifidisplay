// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>

namespace ed::ui {

struct Point {
  float x = 0, y = 0;
};
struct Size {
  float w = 0, h = 0;
};

struct Rect {
  float x = 0, y = 0, w = 0, h = 0;
  float right() const { return x + w; }
  float bottom() const { return y + h; }
  float cx() const { return x + w * 0.5f; }
  float cy() const { return y + h * 0.5f; }
  bool contains(Point p) const { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; }
  Rect inset(float d) const { return {x + d, y + d, w - 2 * d, h - 2 * d}; }
  Rect inset(float l, float t, float r, float b) const { return {x + l, y + t, w - l - r, h - t - b}; }
  Rect offset(float dx, float dy) const { return {x + dx, y + dy, w, h}; }
  static Rect ltrb(float l, float t, float r, float b) { return {l, t, r - l, b - t}; }
};

struct Color {
  float r = 0, g = 0, b = 0, a = 1;
  static constexpr Color rgb(uint32_t hex, float alpha = 1.0f) {
    return {static_cast<float>((hex >> 16) & 255) / 255.0f, static_cast<float>((hex >> 8) & 255) / 255.0f,
            static_cast<float>(hex & 255) / 255.0f, alpha};
  }
  constexpr Color withAlpha(float na) const { return {r, g, b, na}; }
  constexpr Color scaledAlpha(float k) const { return {r, g, b, a * k}; }
};

}  // namespace ed::ui
