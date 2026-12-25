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
  if (c.culled({tl.x, tl.y, size, size})) return;
  float s = size / 24.0f;
  Pen g{c, tl.x, tl.y, s, color, strokeUnits * s};
  switch (icon) {
    case Icon::Monitor:
      g.rrect(3, 4, 18, 12, 2);
      g.line(8, 20, 16, 20);
      g.line(12, 16, 12, 20);
      break;
    case Icon::Tv:
      g.rrect(2, 4.5f, 20, 14, 2);
      g.line(8, 22, 16, 22);
      g.line(12, 18.5f, 12, 22);
      break;
    case Icon::Refresh:
      g.arc(20, 10, 6.3f, 6.3f, 8, false, false);
      g.line(6.3f, 6.3f, 3.5f, 9);
      g.poly({{3.5f, 3.5f}, {3.5f, 9}, {9, 9}});
      g.arc(4, 14, 17.7f, 17.7f, 8, false, false);
      g.line(17.7f, 17.7f, 20.5f, 15);
      g.poly({{20.5f, 20.5f}, {20.5f, 15}, {15, 15}});
      break;
    case Icon::Arrange:
      g.rrect(2, 4, 13, 10, 2);
      g.line(18, 9, 20, 9);
      g.arc(20, 9, 22, 11, 2, false, true);
      g.line(22, 11, 22, 18);
      g.arc(22, 18, 20, 20, 2, false, true);
      g.line(20, 20, 13, 20);
      g.arc(13, 20, 11, 18, 2, false, true);
      break;
    case Icon::Wifi:
      g.arc(2, 9, 22, 9, 15, false, true);
      g.arc(5.5f, 12.5f, 18.5f, 12.5f, 10, false, true);
      g.arc(9, 16, 15, 16, 4.5f, false, true);
      g.dot(12, 19.5f, 1.0f);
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
      g.line(3, 8, 13, 8);
      g.line(19, 8, 21, 8);
      g.line(3, 16, 5, 16);
      g.line(11, 16, 21, 16);
      g.circle(16, 8, 3);
      g.circle(8, 16, 3);
      break;
    case Icon::Laptop:
      g.rrect(4, 5, 16, 11, 1);
      g.line(2, 19, 22, 19);
      break;
    case Icon::Close:
      g.line(6, 6, 18, 18);
      g.line(18, 6, 6, 18);
      break;
    case Icon::Plus:
      g.line(12, 5, 12, 19);
      g.line(5, 12, 19, 12);
      break;
    case Icon::Back:
      g.poly({{15, 5}, {8, 12}, {15, 19}});
      break;
    case Icon::Resolution:
      g.rrect(3, 5, 18, 14, 1);
      g.poly({{7, 12}, {7, 9}, {10, 9}});
      g.poly({{17, 12}, {17, 15}, {14, 15}});
      break;
    case Icon::Lock:
      g.rrect(5, 11, 14, 9, 1);
      g.line(8, 11, 8, 8);
      g.arc(8, 8, 16, 8, 4, false, true);
      g.line(16, 8, 16, 11);
      break;
    case Icon::Bolt:
      g.poly({{13, 2.5f}, {4.5f, 13.5f}, {11, 13.5f}, {10, 21.5f}, {18.5f, 10.5f}, {12, 10.5f}, {13, 2.5f}});
      break;
    case Icon::Warn:
      g.circle(12, 12, 9);
      g.line(12, 7.2f, 12, 12.8f);
      g.line(12, 16.4f, 12, 16.5f);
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
