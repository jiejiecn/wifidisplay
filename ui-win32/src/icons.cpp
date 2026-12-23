// SPDX-License-Identifier: GPL-3.0-only
#include "ed/ui/icons.h"

namespace ed::ui {

namespace {

struct Pen {
  Canvas& c;
  float ox, oy, s;
  Color col;
  float w;

  D2D1_POINT_2F p(float x, float y) const { return D2D1::Point2F(ox + x * s, oy + y * s); }
  Point pt(float x, float y) const { return {ox + x * s, oy + y * s}; }

  void line(float x1, float y1, float x2, float y2) { c.line(pt(x1, y1), pt(x2, y2), col, w); }
  void poly(std::initializer_list<Point> pts) {
    std::vector<Point> v;
    for (auto q : pts) v.push_back(pt(q.x, q.y));
    c.polyline(v, col, w);
  }
  void rrect(float x, float y, float width, float height, float r) {
    Rect rc{ox + x * s, oy + y * s, width * s, height * s};
    // Centre-line stroke, so grow by half the pen width into a border-box rect.
    c.strokeRRect(Rect{rc.x - w * 0.5f, rc.y - w * 0.5f, rc.w + w, rc.h + w}, r * s + w * 0.5f, col, w);
  }
  void fillRRect(float x, float y, float width, float height, float r) {
    c.fillRRect(Rect{ox + x * s, oy + y * s, width * s, height * s}, r * s, col);
  }
  void circle(float cx, float cy, float r) { c.strokeEllipse(pt(cx, cy), r * s, r * s, col, w); }
  void dot(float cx, float cy, float r) { c.fillEllipse(pt(cx, cy), r * s, r * s, col); }
  // SVG arc "M x0 y0 a r r 0 large sweep x1 y1"
  void arc(float x0, float y0, float x1, float y1, float r, bool large, bool sweepCw) {
    c.strokePath(
        [&](ID2D1GeometrySink* sink) {
          sink->BeginFigure(p(x0, y0), D2D1_FIGURE_BEGIN_HOLLOW);
          D2D1_ARC_SEGMENT a{};
          a.point = p(x1, y1);
          a.size = D2D1::SizeF(r * s, r * s);
          a.rotationAngle = 0;
          a.sweepDirection = sweepCw ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
          a.arcSize = large ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
          sink->AddArc(a);
          sink->EndFigure(D2D1_FIGURE_END_OPEN);
        },
        col, w);
  }
};

}  // namespace

void drawIcon(Canvas& c, Icon icon, Point tl, float size, Color color, float strokeUnits) {
  float s = size / 24.0f;
  Pen g{c, tl.x, tl.y, s, color, strokeUnits * s};
  switch (icon) {
    case Icon::Monitor:
      g.rrect(3, 4, 18, 12, 2);
      g.line(8, 20, 16, 20);
      g.line(12, 16, 12, 20);
      break;
    case Icon::Arrange:
      g.rrect(2, 5, 13, 10, 2);
      g.rrect(16, 8, 6, 9, 1.5f);
      break;
    case Icon::Wifi:
      g.arc(5, 12, 19, 12, 10, false, true);
      g.arc(8, 15, 16, 15, 6, false, true);
      g.dot(12, 18.5f, 1.2f);
      break;
    case Icon::Info:
      g.circle(12, 12, 9);
      g.line(12, 11, 12, 16);
      g.dot(12, 8, 0.9f);
      break;
    case Icon::Trend:
      g.poly({{3, 17}, {8, 12}, {12, 15}, {18, 7}, {21, 10}});
      break;
    case Icon::Power:
      g.line(12, 3, 12, 12);
      g.arc(7, 6.5f, 17, 6.5f, 8, true, false);
      break;
    case Icon::Clock:
      g.circle(12, 12, 9);
      g.poly({{12, 7}, {12, 12}, {15, 14}});
      break;
    case Icon::Lines:
      g.line(4, 7, 20, 7);
      g.line(4, 12, 20, 12);
      g.line(4, 17, 14, 17);
      break;
    case Icon::Chip:
      g.rrect(4, 4, 16, 16, 2);
      g.rrect(9, 9, 6, 6, 0.3f);
      break;
    case Icon::Window:
      g.rrect(3, 4, 18, 16, 2);
      break;
    case Icon::TitledWindow:
      g.rrect(3, 4, 18, 16, 2);
      g.line(3, 9, 21, 9);
      break;
    case Icon::Taskbar:
      g.poly({{4, 6}, {20, 6}, {20, 18}, {4, 18}, {4, 6}});
      g.line(4, 10, 20, 10);
      break;
    case Icon::Grid:
      g.fillRRect(3, 3, 8, 8, 1.6f);
      g.fillRRect(13, 3, 8, 8, 1.6f);
      g.fillRRect(3, 13, 8, 8, 1.6f);
      g.fillRRect(13, 13, 8, 8, 1.6f);
      break;
    case Icon::Disc:
      g.circle(12, 12, 8);
      g.circle(12, 12, 3);
      break;
    case Icon::Play:
      g.rrect(3, 5, 18, 14, 2);
      g.poly({{10, 9.5f}, {10, 14.5f}, {14.5f, 12}, {10, 9.5f}});
      break;
    case Icon::Sliders:
      g.line(4, 7, 13, 7);
      g.line(17, 7, 20, 7);
      g.line(4, 17, 7, 17);
      g.line(11, 17, 20, 17);
      g.circle(15, 7, 2);
      g.circle(9, 17, 2);
      break;
    case Icon::Laptop:
      g.rrect(5, 5, 14, 10, 1.6f);
      g.line(2.5f, 19, 21.5f, 19);
      break;
    case Icon::Close:
      g.line(6, 6, 18, 18);
      g.line(18, 6, 6, 18);
      break;
  }
}

void drawCaptionGlyph(Canvas& c, int kind, Point m, Color col) {
  const float h = 5.0f;
  switch (kind) {
    case 0:
      c.line({m.x - h, m.y + 0.5f}, {m.x + h, m.y + 0.5f}, col, 1.0f);
      break;
    case 1:
      c.strokeRect(Rect{m.x - h, m.y - h, 2 * h, 2 * h}, col, 1.0f);
      break;
    case 2:
      c.strokeRect(Rect{m.x - h, m.y - h + 2, 2 * h - 2, 2 * h - 2}, col, 1.0f);
      c.polyline({{m.x - h + 2, m.y - h + 2}, {m.x - h + 2, m.y - h}, {m.x + h, m.y - h}, {m.x + h, m.y + h - 2},
                  {m.x + h - 2, m.y + h - 2}},
                 col, 1.0f);
      break;
    default:
      c.line({m.x - h, m.y - h}, {m.x + h, m.y + h}, col, 1.0f);
      c.line({m.x - h, m.y + h}, {m.x + h, m.y - h}, col, 1.0f);
      break;
  }
}

void drawChevron(Canvas& c, Point m, bool down, Color col, float size, float w) {
  float d = down ? 1.0f : -1.0f;
  c.polyline({{m.x - size, m.y - d * size * 0.5f}, {m.x, m.y + d * size * 0.5f}, {m.x + size, m.y - d * size * 0.5f}},
             col, w);
}

}  // namespace ed::ui
