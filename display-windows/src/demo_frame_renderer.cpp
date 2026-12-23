// SPDX-License-Identifier: GPL-3.0-only
#include "demo_frame_renderer.h"

#include <algorithm>
#include <cmath>

#include "ed/ui/icons.h"

namespace ed::display {

using namespace ed::ui;

namespace {

// The demo desktop is a light Windows one, whatever the application's theme is.
namespace light {
constexpr Color accent = Color::rgb(0x0f6cbd), accentSoft = Color::rgb(0xe8f2fb), surface = Color::rgb(0xffffff),
                muted = Color::rgb(0x5c6470), border = Color::rgb(0x000000, 0.075f);
}  // namespace light

constexpr float kDesignW = 1278.0f, kDesignH = 798.0f;  // 1280x800 minus the 1 px window border

TextStyle ts(float size, Color color, bool bold = false, bool mono = false) {
  TextStyle s;
  s.size = size;
  s.color = color;
  s.bold = bold;
  s.mono = mono;
  return s;
}

// Stroked ring with a filled arc of `fraction` clockwise from 12 o'clock (SVG circle r=15 in a 36 box).
void drawRing(Canvas& c, Point ctr, float r, float w, float fraction, Color track, Color fg) {
  c.strokeEllipse(ctr, r, r, track, w);
  float f = std::clamp(fraction, 0.0f, 1.0f);
  if (f <= 0.0f) return;
  if (f >= 0.999f) {
    c.strokeEllipse(ctr, r, r, fg, w);
    return;
  }
  const float pi = 3.14159265f;
  float a = f * 2.0f * pi - pi * 0.5f;
  Point end{ctr.x + r * std::cos(a), ctr.y + r * std::sin(a)};
  c.strokePath(
      [&](ID2D1GeometrySink* sink) {
        sink->BeginFigure(D2D1::Point2F(ctr.x, ctr.y - r), D2D1_FIGURE_BEGIN_HOLLOW);
        D2D1_ARC_SEGMENT arc{};
        arc.point = D2D1::Point2F(end.x, end.y);
        arc.size = D2D1::SizeF(r, r);
        arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
        arc.arcSize = f > 0.5f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
        sink->AddArc(arc);
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
      },
      fg, w);
}

// .desk-win: white rounded window with a 34 px title bar. Returns the content origin (below the bar).
Point deskWindow(Canvas& c, const Rect& r, const wchar_t* title) {
  softShadow(c, r, 9, 30, 60, Color::rgb(0x1f324a, 0.22f));
  c.fillRRect(r, 9, light::surface);
  c.pushClipRRect(r.inset(1), 8);
  Rect bar{r.x + 1, r.y + 1, r.w - 2, 34};
  c.fillRect(bar, Color::rgb(0xf3f6fa));
  c.fillRect(Rect{bar.x, bar.bottom() - 1, bar.w, 1}, light::border);
  const Color dots[3] = {Color::rgb(0xff6b6b), Color::rgb(0xf7b955), Color::rgb(0x6ccb5f)};
  for (int i = 0; i < 3; ++i) c.fillEllipse({bar.x + 12 + 4 + static_cast<float>(i) * 15.0f, bar.y + 16.5f}, 4, 4, dots[i]);
  c.text(title, Rect{bar.x + 65, bar.y, bar.w - 80, 33}, ts(11.5f, Color::rgb(0x333a44)));
  c.popClip();
  c.strokeRRect(r, 9, light::accent.withAlpha(0.16f));
  return {r.x + 1, r.y + 1 + 34};
}

void drawSheet(Canvas& c, Point origin) {
  const wchar_t* rows[7][5] = {{L"项目", L"Q1", L"Q2", L"Q3", L"Q4"},
                               {L"显示模组", L"1,240", L"1,560", L"1,820", L"2,040"},
                               {L"编码网关", L"860", L"910", L"1,120", L"1,280"},
                               {L"无线模块", L"2,100", L"2,340", L"2,520", L"2,980"},
                               {L"配件", L"420", L"460", L"505", L"560"},
                               {L"软件授权", L"310", L"360", L"410", L"470"},
                               {L"服务", L"180", L"200", L"220", L"260"}};
  // .cell-a highlighted cells
  const bool hi[7][5] = {{false, false, false, false, false}, {false, false, true, false, false},
                         {false, false, false, true, false},  {false, false, false, false, true},
                         {false, false, false, false, false}, {false, true, false, false, false},
                         {false, false, false, false, false}};
  const float colW[5] = {90, 109, 109, 109, 109};
  float y = origin.y + 14;
  for (int r = 0; r < 7; ++r) {
    float x = origin.x + 16;
    for (int col = 0; col < 5; ++col) {
      Rect cell{x, y, colW[col], 30};
      if (r == 0) c.fillRect(cell, Color::rgb(0xf5f7fa));
      c.fillRect(Rect{cell.x, cell.bottom() - 1, cell.w, 1}, Color::rgb(0xeef1f5));
      c.fillRect(Rect{cell.right() - 1, cell.y, 1, cell.h}, Color::rgb(0xf0f2f6));
      Color fg = col == 0 ? Color::rgb(0x6d7682) : r == 0 ? Color::rgb(0x14181d) : Color::rgb(0x333a44);
      bool bold = r == 0;
      if (hi[r][col]) {
        fg = light::accent;
        bold = true;
      }
      c.text(rows[r][col], Rect{cell.x + 8, cell.y, cell.w - 8, cell.h - 1}, ts(11, fg, bold, true));
      x += colW[col];
    }
    y += 30;
  }
}

void drawTaskManager(Canvas& c, Point origin) {
  const float pct[12] = {34, 52, 44, 68, 58, 80, 62, 74, 48, 56, 70, 64};
  float x0 = origin.x + 16, y0 = origin.y + 14;
  const float areaH = 294.0f, barsW = 354.0f, gap = 7.0f;
  float bw = (barsW - gap * 11) / 12.0f;
  for (int i = 0; i < 12; ++i) {
    float h = std::round(areaH * pct[i] / 100.0f);
    Rect b{x0 + static_cast<float>(i) * (bw + gap), y0 + areaH - h, bw, h};
    c.pushClip(b);
    c.fillRRectGradient(Rect{b.x, b.y, b.w, h + 4}, 3, Color::rgb(0x2b88d8), Color::rgb(0x2b88d8, 0.25f), 180);
    c.popClip();
  }
  // .ring-stat: 118 px wide column, ring 86 + gap 6 + 14 px caption, centred vertically.
  float rx = x0 + barsW + 14;
  float top = y0 + (areaH - 106.0f) * 0.5f;
  Point ctr{rx + 59.0f, top + 43.0f};
  float k = 86.0f / 36.0f;
  drawRing(c, ctr, 15 * k, 3 * k, (94.2f - 66.0f) / 94.2f, Color::rgb(0xe4e9f0), light::accent);
  TextStyle cs = ts(10.5f, light::muted);
  cs.h = HAlign::Center;
  c.text(L"GPU 30% · CPU 12%", Rect{rx - 10, top + 92, 138, 14}, cs);
}

void drawTaskbar(Canvas& c, const Rect& area) {
  // padding 10, 4 icons of 32, gap 6, separator (1 px + 2x3 margin), 1 px border
  const float w = 1 + 10 + 32 * 4 + 6 * 4 + 7 + 10 + 1 + 1, h = 46;
  Rect tb{std::round(area.cx() - w * 0.5f) + 1, area.bottom() - 13 - h, w, h};
  softShadow(c, tb, 12, 8, 24, Color::rgb(0x1f324a, 0.14f));
  c.fillRRect(tb, 12, Color::rgb(0xffffff, 0.78f));
  c.strokeRRect(tb, 12, light::accent.withAlpha(0.16f));
  float x = tb.x + 1 + 10 + 1;
  float cy = tb.cy();
  struct Item {
    Icon icon;
    bool on;
  };
  const Item items[] = {{Icon::Grid, false}, {Icon::Monitor, true}, {Icon::Disc, false}, {Icon::Taskbar, false}};
  for (int i = 0; i < 4; ++i) {
    if (i == 3) {
      c.fillRect(Rect{x + 3, cy - 9, 1, 18}, Color::rgb(0x000000, 0.12f));
      x += 7 + 6;
    }
    Rect ti{x, cy - 16, 32, 32};
    if (items[i].on) {
      c.fillRRect(ti, 7, light::accentSoft);
      c.strokeRRect(ti, 7, light::accent.withAlpha(0.22f));
    }
    drawIcon(c, items[i].icon, {ti.cx() - 8.5f, ti.cy() - 8.5f}, 17.0f, items[i].on ? light::accent : Color::rgb(0x3a424d),
             1.8f);
    x += 32 + 6;
  }
}

}  // namespace

void softShadow(Canvas& c, const Rect& r, float radius, float dy, float blur, Color color) {
  // N equiprobable slices of N(0,1): layer i is grown by sigma * z_i, so the number of layers covering a point at
  // distance t outside the edge follows the gaussian tail.
  constexpr int N = 48;
  const float sigma = blur * 0.5f;
  const float a = color.a / static_cast<float>(N);
  for (int i = 0; i < N; ++i) {
    float p = (static_cast<float>(i) + 0.5f) / static_cast<float>(N);  // 0..1
    // Winitzki approximation of erfinv(2p - 1) * sqrt(2)
    float x = 2.0f * p - 1.0f;
    float ln = std::log(1.0f - x * x);
    const float k = 0.147f;
    float t1 = 2.0f / (3.14159265f * k) + ln * 0.5f;
    float erfinv = (x < 0 ? -1.0f : 1.0f) * std::sqrt(std::sqrt(t1 * t1 - ln / k) - t1);
    float e = sigma * 1.41421356f * erfinv;  // outermost layers first (p small => e negative => draw last)
    Rect rr{r.x - e, r.y + dy - e, r.w + 2 * e, r.h + 2 * e};
    if (rr.w <= 0 || rr.h <= 0) continue;
    c.fillRRect(rr, std::max(0.0f, radius + e), color.withAlpha(a));
  }
}

void DemoFrameRenderer::paint(Canvas& c, const Rect& area) const {
  const float s = std::max(0.25f, area.h / kDesignH);

  // Wallpaper (CSS: three radial glows over a 150deg linear gradient).
  c.fillGradient(area, 0, 150, {{0.0f, Color::rgb(0xeef3fb)}, {0.55f, Color::rgb(0xf2f5fa)}, {1.0f, Color::rgb(0xe9eff8)}});
  c.fillRadial(area, {area.x + area.w * 0.60f, area.y + area.h * 0.30f}, 600 * s, 420 * s, Color::rgb(0x8260e6, 0.14f),
               0.65f);
  c.fillRadial(area, {area.x + area.w * 0.82f, area.y + area.h * 0.78f}, 760 * s, 520 * s, Color::rgb(0x14aad2, 0.22f),
               0.60f);
  c.fillRadial(area, {area.x + area.w * 0.22f, area.y + area.h * 0.18f}, 900 * s, 520 * s, Color::rgb(0x488cff, 0.30f),
               0.62f);

  ID2D1RenderTarget* rt = c.target();
  rt->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(area.x, area.y));
  const Rect d{0, 0, area.w / s, area.h / s};  // design space (>= kDesignW wide for 16:10 and wider screens)
  (void)kDesignW;

  // Grid 44 px, 1 px lines.
  const Color gl = light::accent.withAlpha(0.05f);
  for (float x = 0; x < d.w; x += 44) c.fillRect(Rect{x, 0, 1, d.h}, gl);
  for (float y = 0; y < d.h; y += 44) c.fillRect(Rect{0, y, d.w, 1}, gl);

  // dw1: spreadsheet window (left 120 top 92, 560x400)
  Rect r1{120, 92, 560, 400};
  Point o1 = deskWindow(c, r1, L"季度汇报.xlsx — 从电脑主屏拖到这里的窗口");
  c.pushClipRRect(r1.inset(1), 8);
  drawSheet(c, o1);
  c.popClip();

  // dw2: task manager (left 560 top 210, 520x360)
  Rect r2{560, 210, 520, 360};
  Point o2 = deskWindow(c, r2, L"任务管理器 — 性能");
  c.pushClipRRect(r2.inset(1), 8);
  drawTaskManager(c, o2);
  c.popClip();

  if (area.w >= 1100.0f) drawTaskbar(c, d);  // mockup v3 has none in the small window
  rt->SetTransform(D2D1::Matrix3x2F::Identity());
}

}  // namespace ed::display
