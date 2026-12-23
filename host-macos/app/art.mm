// SPDX-License-Identifier: GPL-3.0-only
#import "art.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <tuple>
#include <vector>

namespace ed::mac {
namespace {

int gRenders = 0;

struct Stop {
  unsigned color;
  CGFloat alpha, at;
};

CGColorSpaceRef srgb() {
  static CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  return space;
}

CGColorRef cg(unsigned color, CGFloat alpha = 1) { return rgb(color, alpha).CGColor; }

struct Gradient {
  CGGradientRef ref;
  Gradient(std::initializer_list<Stop> stops) {
    std::vector<CGFloat> parts, locations;
    for (const Stop& s : stops) {
      parts.insert(parts.end(), {((s.color >> 16) & 0xff) / 255.0, ((s.color >> 8) & 0xff) / 255.0,
                                 (s.color & 0xff) / 255.0, s.alpha});
      locations.push_back(s.at);
    }
    ref = CGGradientCreateWithColorComponents(srgb(), parts.data(), locations.data(), locations.size());
  }
  ~Gradient() { CGGradientRelease(ref); }
  Gradient(const Gradient&) = delete;
};

constexpr CGGradientDrawingOptions kBoth =
    kCGGradientDrawsBeforeStartLocation | kCGGradientDrawsAfterEndLocation;

CGPathRef roundedCg(CGRect r, CGFloat radius) CF_RETURNS_RETAINED;
CGPathRef roundedCg(CGRect r, CGFloat radius) { return CGPathCreateWithRoundedRect(r, radius, radius, nullptr); }

// CSS linear-gradient(<deg>, ...) over a box, clipped to what the current path or clip holds.
void cssGradient(CGContextRef c, CGRect r, CGFloat deg, const Gradient& g) {
  const CGFloat a = deg * M_PI / 180, dx = std::sin(a), dy = -std::cos(a);
  const CGFloat half = (std::abs(r.size.width * dx) + std::abs(r.size.height * dy)) / 2;
  const CGFloat x = CGRectGetMidX(r), y = CGRectGetMidY(r);
  CGContextDrawLinearGradient(c, g.ref, CGPointMake(x - dx * half, y - dy * half),
                              CGPointMake(x + dx * half, y + dy * half), kBoth);
}

// SVG's objectBoundingBox gradient from (0,0) to (x2,y2) of `box`.
void boxGradient(CGContextRef c, CGRect box, CGFloat x2, CGFloat y2, const Gradient& g) {
  CGContextSaveGState(c);
  CGContextTranslateCTM(c, box.origin.x, box.origin.y);
  CGContextScaleCTM(c, box.size.width, box.size.height);
  CGContextDrawLinearGradient(c, g.ref, CGPointZero, CGPointMake(x2, y2), kBoth);
  CGContextRestoreGState(c);
}

void radialEllipse(CGContextRef c, CGPoint at, CGFloat rx, CGFloat ry, const Gradient& g) {
  CGContextSaveGState(c);
  CGContextTranslateCTM(c, at.x, at.y);
  CGContextScaleCTM(c, rx, ry);
  CGContextDrawRadialGradient(c, g.ref, CGPointZero, 0, CGPointZero, 1, 0);
  CGContextRestoreGState(c);
}

void circle(CGContextRef c, CGFloat x, CGFloat y, CGFloat r) {
  CGContextAddEllipseInRect(c, CGRectMake(x - r, y - r, 2 * r, 2 * r));
}
void fillDot(CGContextRef c, CGFloat x, CGFloat y, CGFloat r, CGColorRef color) {
  CGContextSetFillColorWithColor(c, color);
  circle(c, x, y, r);
  CGContextFillPath(c);
}
void strokeCircle(CGContextRef c, CGFloat x, CGFloat y, CGFloat r, CGColorRef color, CGFloat width) {
  CGContextSetStrokeColorWithColor(c, color);
  CGContextSetLineWidth(c, width);
  circle(c, x, y, r);
  CGContextStrokePath(c);
}

// CSS box-shadow of a rounded box: only the part outside. Shadows are given in device space.
void outerShadow(CGContextRef c, CGRect r, CGFloat radius, CGFloat dy, CGFloat blur, CGColorRef color,
                 CGFloat scale) {
  CGContextSaveGState(c);
  CGPathRef path = roundedCg(r, radius);
  CGContextAddRect(c, CGRectInset(r, -3 * blur - 20, -3 * blur - 20));
  CGContextAddPath(c, path);
  CGContextEOClip(c);
  CGContextSetShadowWithColor(c, CGSizeMake(0, -dy * scale), blur * scale, color);
  CGContextSetFillColorWithColor(c, cg(0x000000));
  CGContextAddPath(c, path);
  CGContextFillPath(c);
  CGPathRelease(path);
  CGContextRestoreGState(c);
}

// box-shadow: inset.
void innerShadow(CGContextRef c, CGRect r, CGFloat radius, CGSize offset, CGFloat blur, CGColorRef color,
                 CGFloat scale) {
  CGContextSaveGState(c);
  CGPathRef path = roundedCg(r, radius);
  CGContextAddPath(c, path);
  CGContextClip(c);
  CGContextSetShadowWithColor(c, CGSizeMake(offset.width * scale, -offset.height * scale), blur * scale, color);
  CGContextAddRect(c, CGRectInset(r, -2 * blur - 20, -2 * blur - 20));
  CGContextAddPath(c, path);
  CGContextSetFillColorWithColor(c, cg(0x000000));
  CGContextEOFillPath(c);
  CGPathRelease(path);
  CGContextRestoreGState(c);
}

// A transparent sRGB bitmap with the origin at the top left, in points of `scale` pixels.
CGContextRef bitmap(CGFloat width, CGFloat height, CGFloat scale) CF_RETURNS_RETAINED;
CGContextRef bitmap(CGFloat width, CGFloat height, CGFloat scale) {
  CGContextRef c = CGBitmapContextCreate(nullptr, static_cast<size_t>(std::lround(width * scale)),
                                         static_cast<size_t>(std::lround(height * scale)), 8, 0, srgb(),
                                         static_cast<uint32_t>(kCGImageAlphaPremultipliedLast));
  CGContextTranslateCTM(c, 0, std::lround(height * scale));
  CGContextScaleCTM(c, scale, -scale);
  return c;
}

void drawImageAt(CGContextRef c, CGImageRef image, CGRect r) {
  CGContextSaveGState(c);
  CGContextTranslateCTM(c, r.origin.x, r.origin.y + r.size.height);
  CGContextScaleCTM(c, 1, -1);
  CGContextSetInterpolationQuality(c, kCGInterpolationHigh);
  CGContextDrawImage(c, CGRectMake(0, 0, r.size.width, r.size.height), image);
  CGContextRestoreGState(c);
}

// Three box blurs make a close enough Gaussian; outside the bitmap is transparent.
void blur(CGContextRef c, CGFloat sigma) {
  const int width = static_cast<int>(CGBitmapContextGetWidth(c)),
            height = static_cast<int>(CGBitmapContextGetHeight(c));
  const size_t row = CGBitmapContextGetBytesPerRow(c);
  auto* data = static_cast<std::uint8_t*>(CGBitmapContextGetData(c));
  const int radius = std::max(1, static_cast<int>(std::lround(sigma * 1.88 / 2)));
  std::vector<std::uint8_t> line(static_cast<size_t>(std::max(width, height)));
  const auto pass = [&](std::uint8_t* first, size_t step, int count) {
    for (int i = 0; i < count; ++i) line[static_cast<size_t>(i)] = first[static_cast<size_t>(i) * step];
    int sum = 0;
    for (int i = 0; i < std::min(radius, count); ++i) sum += line[static_cast<size_t>(i)];
    for (int i = 0; i < count; ++i) {
      if (i + radius < count) sum += line[static_cast<size_t>(i + radius)];
      if (i - radius - 1 >= 0) sum -= line[static_cast<size_t>(i - radius - 1)];
      first[static_cast<size_t>(i) * step] = static_cast<std::uint8_t>(sum / (2 * radius + 1));
    }
  };
  for (int n = 0; n < 3; ++n)
    for (int channel = 0; channel < 4; ++channel) {
      for (int y = 0; y < height; ++y) pass(data + static_cast<size_t>(y) * row + channel, 4, width);
      for (int x = 0; x < width; ++x) pass(data + static_cast<size_t>(x) * 4 + channel, row, height);
    }
}

// ------------------------------------------------------------- background
void background(CGContextRef c) {
  cssGradient(c, CGRectMake(0, 0, kWindowWidth, kWindowHeight), 126,
              Gradient{{0x080f1e, 1, 0}, {0x0c1121, 1, 0.66}, {0x0d1322, 1, 1}});
  radialEllipse(c, CGPointMake(0.24 * kWindowWidth, 0.47 * kWindowHeight), 0.47 * kWindowWidth,
                0.74 * kWindowHeight, Gradient{{0x142a48, 1, 0}, {0x142a48, 0, 1}});
}

// --------------------------------------------------------------- hologram
// One glass panel, 226x146 at its own origin.
void panel(CGContextRef c, bool aqua, CGAffineTransform place, CGFloat scale) {
  const Gradient indigo{{0xb7baff, 1, 0}, {0x6768ef, 1, 0.28}, {0x28348f, 1, 0.7}, {0x0c1238, 1, 1}};
  const Gradient teal{{0xe0fffa, 0.9, 0}, {0x43e5e6, 0.86, 0.26}, {0x127da0, 0.86, 0.63}, {0x10294c, 0.9, 1}};
  const Gradient indigoEdge{{0xffffff, 1, 0}, {0xafaaff, 1, 0.4}, {0x706bff, 1, 0.78}, {0xc1c5ff, 1, 1}};
  const Gradient aquaEdge{{0xffffff, 1, 0}, {0x89fff0, 1, 0.46}, {0x3db9dd, 1, 0.8}, {0xd5fffc, 1, 1}};
  const Gradient sheen{{0xffffff, 0.27, 0}, {0xffffff, 0, 0.48}, {0xffffff, 0.12, 1}};
  const Gradient& face = aqua ? teal : indigo;
  const Gradient& edge = aqua ? aquaEdge : indigoEdge;
  const CGFloat fx = aqua ? 0.8 : 1, ex = aqua ? 0.7 : 0.6;
  const CGRect body = CGRectMake(0, 0, 226, 146);

  const auto fill = [&](CGRect r, CGFloat radius, const Gradient& g, CGFloat x2, CGFloat y2) {
    CGContextSaveGState(c);
    CGPathRef path = roundedCg(r, radius);
    CGContextAddPath(c, path);
    CGContextClip(c);
    boxGradient(c, r, x2, y2, g);
    CGPathRelease(path);
    CGContextRestoreGState(c);
  };
  // A stroke painted with a gradient over `box`; the path is consumed from the context.
  const auto stroke = [&](CGPathRef path, CGRect box, CGFloat width, const Gradient& g, CGFloat x2, CGFloat y2) {
    CGContextSaveGState(c);
    CGContextAddPath(c, path);
    CGContextSetLineWidth(c, width);
    CGContextReplacePathWithStrokedPath(c);
    CGContextClip(c);
    boxGradient(c, box, x2, y2, g);
    CGContextRestoreGState(c);
  };
  const auto outline = [&](CGRect r, CGFloat width) {
    CGPathRef path = roundedCg(r, 17);
    stroke(path, r, width, edge, ex, 1);
    CGPathRelease(path);
  };

  // The halo is smooth: a quarter of the resolution is plenty.
  const CGFloat low = scale / 4;
  CGContextRef halo = bitmap(kWindowWidth, kWindowHeight, low);
  CGContextConcatCTM(halo, place);
  CGPathRef shape = roundedCg(body, 17);
  CGContextAddPath(halo, shape);
  CGContextClip(halo);
  boxGradient(halo, body, fx, 1, face);
  CGPathRelease(shape);
  blur(halo, 25 * low);
  CGImageRef glow = CGBitmapContextCreateImage(halo);
  CGContextSaveGState(c);
  CGContextSetAlpha(c, 0.54);
  drawImageAt(c, glow, CGRectMake(0, 0, kWindowWidth, kWindowHeight));
  CGContextRestoreGState(c);
  CGImageRelease(glow);
  CGContextRelease(halo);

  CGContextSaveGState(c);
  CGContextConcatCTM(c, place);
  CGContextSaveGState(c);
  CGContextSetAlpha(c, 0.7);
  CGContextBeginTransparencyLayer(c, nullptr);
  const CGRect under = CGRectOffset(body, -4, 2);
  fill(under, 17, face, fx, 1);
  outline(under, 1);
  CGContextEndTransparencyLayer(c);
  CGContextRestoreGState(c);
  fill(body, 17, face, fx, 1);
  outline(body, 2);

  const CGRect glass = CGRectMake(4, 4, 218, 138);
  fill(glass, 14, sheen, 1, 0.3);
  CGPathRef rim = roundedCg(glass, 14);
  CGContextAddPath(c, rim);
  CGContextSetStrokeColorWithColor(c, cg(0xffffff, 0.25));
  CGContextSetLineWidth(c, 1);
  CGContextStrokePath(c);
  CGPathRelease(rim);

  CGContextSaveGState(c);
  CGPathRef clip = roundedCg(CGRectMake(1, 1, 224, 144), 16);
  CGContextAddPath(c, clip);
  CGContextClip(c);
  CGPathRelease(clip);
  CGContextSetAlpha(c, 0.48);
  CGContextBeginTransparencyLayer(c, nullptr);
  for (int i = 0; i < 64; ++i) {
    CGMutablePathRef wave = CGPathCreateMutable();
    CGPathMoveToPoint(wave, nullptr, -10, 55 + i * 1.48);
    CGPathAddCurveToPoint(wave, nullptr, 60, 136 + i * 0.24, 161, -26 + i * 2.4, 242, 31 + i * 1.74);
    stroke(wave, CGPathGetPathBoundingBox(wave), 0.6, edge, ex, 1);
    CGPathRelease(wave);
  }
  CGContextEndTransparencyLayer(c);
  CGContextRestoreGState(c);

  CGMutablePathRef spark = CGPathCreateMutable();
  CGPathMoveToPoint(spark, nullptr, 17, 1);
  CGPathAddLineToPoint(spark, nullptr, 110, 1);
  CGPathMoveToPoint(spark, nullptr, 225, 34);
  CGPathAddLineToPoint(spark, nullptr, 225, 17);
  CGPathAddQuadCurveToPoint(spark, nullptr, 225, 1, 209, 1);
  CGPathAddLineToPoint(spark, nullptr, 180, 1);
  const Gradient light{{0xffffff, 0, 0}, {0xffffff, 1, 0.3}, {0xffffff, 0, 0.6}, {0xffffff, 1, 1}};
  stroke(spark, CGPathGetPathBoundingBox(spark), 2.4, light, 1, 0);
  CGPathRelease(spark);
  CGContextRestoreGState(c);
}

// The 484x500 drawing at (left, top).
void hologram(CGContextRef c, CGFloat left, CGFloat top, CGFloat scale) {
  CGContextSaveGState(c);
  CGContextTranslateCTM(c, left, top);
  for (int i = 0; i < 3; ++i) strokeCircle(c, 244, 256, 165 + i * 29, cg(0x93cef4, 0.15 - i * 0.045), 0.9);
  for (int i = 0; i < 126; ++i)
    fillDot(c, 236 + std::cos(i * 7.0) * std::sqrt(i) * 19, 252 + std::sin(i * 7.0) * std::sqrt(i) * 19,
            0.4 + (i % 4) * 0.16, cg(0xb7efff, 0.14 + (i % 6) * 0.073));
  CGContextSaveGState(c);
  const CGFloat dash[] = {1, 13};
  CGContextSetLineDash(c, 0, dash, 2);
  strokeCircle(c, 244, 256, 193, cg(0x9eefff, 0.54), 1);
  CGContextRestoreGState(c);
  struct Light {
    CGFloat x, y;
    unsigned color;
  };
  for (const Light& l :
       {Light{86, 135, 0xa9a1ff}, {399, 310, 0x79ffec}, {351, 130, 0xe6d7ff}, {126, 371, 0x7fffee}}) {
    radialEllipse(c, CGPointMake(l.x, l.y), 14, 14,
                  Gradient{{l.color, 0.7, 0}, {l.color, 0.5, 0.25}, {l.color, 0.16, 0.55}, {l.color, 0, 1}});
    fillDot(c, l.x, l.y, 2.5, cg(l.color));
  }
  CGContextRestoreGState(c);
  panel(c, false, CGAffineTransformMake(0.94, -0.27, 0, 1, left + 96, top + 177), scale);
  panel(c, true, CGAffineTransformMake(0.94, -0.27, 0, 1, left + 173, top + 243), scale);
}

// ------------------------------------------------------------------ radar
// The conic sweep with its radial mask, computed per pixel.
void sweep(CGContextRef c, CGPoint at, CGFloat scale) {
  constexpr CGFloat kRadius = 192;
  const int side = static_cast<int>(std::lround(2 * kRadius * scale));
  std::vector<std::uint8_t> pixels(static_cast<size_t>(side) * side * 4, 0);
  struct Key {
    double deg, r, g, b, a;
  };
  const Key keys[] = {{0, 0x5c, 0xff, 0xe8, 0},          {24, 0x5c, 0xff, 0xe8, 0x08},
                      {98, 0x56, 0xfb, 0xd5, 0x5c},      {99, 0x8c, 0xff, 0xf7, 0xb3},
                      {99.4, 0x8c, 0xff, 0xf7, 0}};
  for (int y = 0; y < side; ++y)
    for (int x = 0; x < side; ++x) {
      const double dx = (x + 0.5) / scale - kRadius, dy = (y + 0.5) / scale - kRadius, r = std::hypot(dx, dy);
      if (r > 195.5 || r > kRadius) continue;
      // CSS: 0 is up, clockwise; the gradient starts at 307 degrees.
      double deg = std::fmod(std::atan2(dx, -dy) * 180 / M_PI + 360 - 307 + 360, 360);
      if (deg >= 99.4) continue;
      size_t k = 1;
      while (deg > keys[k].deg) ++k;
      const Key &p = keys[k - 1], &q = keys[k];
      const double t = (deg - p.deg) / (q.deg - p.deg);
      const double mask = r <= 122 ? 1 : r <= 179 ? 1 - (r - 122) / 57 / 3 : 2.0 / 3 * (195.5 - r) / 16.5;
      const double pa = p.a / 255, qa = q.a / 255, a = pa + (qa - pa) * t;
      std::uint8_t* out = &pixels[(static_cast<size_t>(y) * side + x) * 4];
      // CSS interpolates premultiplied colours.
      out[0] = static_cast<std::uint8_t>((p.r * pa + (q.r * qa - p.r * pa) * t) * mask);
      out[1] = static_cast<std::uint8_t>((p.g * pa + (q.g * qa - p.g * pa) * t) * mask);
      out[2] = static_cast<std::uint8_t>((p.b * pa + (q.b * qa - p.b * pa) * t) * mask);
      out[3] = static_cast<std::uint8_t>(255 * a * mask);
    }
  CGDataProviderRef data = CGDataProviderCreateWithData(nullptr, pixels.data(), pixels.size(), nullptr);
  CGImageRef image =
      CGImageCreate(side, side, 8, 32, static_cast<size_t>(side) * 4, srgb(),
                    static_cast<uint32_t>(kCGImageAlphaPremultipliedLast), data, nullptr, false,
                    kCGRenderingIntentDefault);
  drawImageAt(c, image, CGRectMake(at.x - kRadius, at.y - kRadius, 2 * kRadius, 2 * kRadius));
  CGImageRelease(image);
  CGDataProviderRelease(data);
}

void radar(CGContextRef c, int devices, CGFloat scale) {
  const CGPoint m = CGPointMake(241, 298);  // .radar: 432x432 at (25, 82)
  CGContextSaveGState(c);
  circle(c, m.x, m.y, 216);
  CGContextClip(c);
  radialEllipse(c, m, 305.5, 305.5,
                Gradient{{0x15547e, 0x66 / 255.0, 0}, {0x184f78, 0x50 / 255.0, 0.39}, {0x184f78, 0, 0.71}});
  // repeating-radial-gradient: a soft ring every 48 points.
  for (int r = 47; r < 216; r += 48) strokeCircle(c, m.x, m.y, r, cg(0x7fcdff, 0x30 / 255.0), 1.4);
  CGContextSaveGState(c);
  const CGFloat dash[] = {3, 3};
  CGContextSetLineDash(c, 0, dash, 2);
  strokeCircle(c, m.x, m.y, 164.5, cg(0x73c9ff, 0x40 / 255.0), 1);
  CGContextRestoreGState(c);
  sweep(c, m, scale);
  CGContextRestoreGState(c);

  const CGPoint specks[] = {{94, 110}, {365, 280}, {248, 352}, {189, 65}, {57, 237}, {291, 271}};
  for (const CGPoint& s : specks) {
    const CGFloat x = 25 + s.x + 2, y = 82 + s.y + 2;
    radialEllipse(c, CGPointMake(x, y), 9, 9,
                  Gradient{{0x4ecdf8, 0.55, 0}, {0x4ecdf8, 0.45, 0.35}, {0x4ecdf8, 0, 1}});
    fillDot(c, x, y, 2, cg(0xbafff8));
  }

  // The computer in the middle.
  const CGRect beacon = CGRectMake(m.x - 41, m.y - 41, 82, 82);
  outerShadow(c, beacon, 41, 0, 45, cg(0x3dffe8, 0x3d / 255.0), scale);
  strokeCircle(c, m.x, m.y, 45, cg(0x5dffe5, 0x1a / 255.0), 8);
  CGContextSaveGState(c);
  circle(c, m.x, m.y, 41);
  CGContextClip(c);
  cssGradient(c, beacon, 145, Gradient{{0x2f737c, 1, 0}, {0x0b2238, 1, 1}});
  CGContextRestoreGState(c);
  strokeCircle(c, m.x, m.y, 40.5, cg(0x8cfff3, 0x99 / 255.0), 1);
  drawIcon(Icon::Laptop, NSMakePoint(m.x - 19, m.y - 19), 38, rgb(0xa6fff6), 1.6);

  // The screens found, in the mockup's two places and their mirror images.
  const CGPoint places[] = {{286, 91}, {76, 260}, {286, 290}, {76, 91}};
  for (int i = 0; i < std::min(devices, 4); ++i) {
    const bool teal = i % 2 == 0;
    const CGRect r = CGRectMake(25 + places[i].x, 82 + places[i].y, 56, 56);
    if (teal)
      outerShadow(c, r, 19, 0, 30, cg(0x4cfde9, 0x2b / 255.0), scale);
    else
      outerShadow(c, r, 19, 6, 16, cg(0x020719, 0x40 / 255.0), scale);
    CGContextSaveGState(c);
    CGPathRef path = roundedCg(r, 19);
    CGContextAddPath(c, path);
    CGContextClip(c);
    CGPathRelease(path);
    cssGradient(c, r, 150,
                teal ? Gradient{{0x28726d, 1, 0}, {0x0b344b, 1, 1}} : Gradient{{0x394973, 1, 0}, {0x121f41, 1, 1}});
    CGContextRestoreGState(c);
    strokeRounded(NSRectFromCGRect(r), 19, teal ? rgb(0x85fbe4, 0x90 / 255.0) : rgb(0xb6baff, 0x70 / 255.0));
    drawIcon(Icon::Tv, NSMakePoint(CGRectGetMidX(r) - 13.5, CGRectGetMidY(r) - 13.5), 27,
             teal ? rgb(0x8affef) : rgb(0xc2caff));
  }
}

// -------------------------------------------------------------- projected
void projected(CGContextRef c, CGFloat scale) {
  CGContextSaveGState(c);
  circle(c, kProjectedX, kProjectedY, 210);
  CGContextClip(c);
  for (int r = 40; r < 210; r += 41)
    strokeCircle(c, kProjectedX, kProjectedY, r + 0.5, cg(0xb8d9ff, 0x22 / 255.0), 1.4);
  CGContextRestoreGState(c);

  CGContextSaveGState(c);
  CGContextConcatCTM(c, CGAffineTransformMake(1, kProjectedSkew, 0, 1, kProjectedX, kProjectedY));
  const CGRect body = CGRectMake(-133.5, -82, 267, 164);
  outerShadow(c, body, 17, 0, 90, cg(0x466bea, 0x40 / 255.0), scale);
  outerShadow(c, body, 17, 0, 40, cg(0x4acfff, 0x3b / 255.0), scale);
  CGContextSaveGState(c);
  CGPathRef path = roundedCg(body, 17);
  CGContextAddPath(c, path);
  CGContextClip(c);
  CGPathRelease(path);
  cssGradient(c, body, 140, Gradient{{0x56ffed, 0x90 / 255.0, 0}, {0x154477, 0x9c / 255.0, 0.58},
                                     {0x6658cf, 0x96 / 255.0, 1}});
  CGContextRestoreGState(c);
  innerShadow(c, body, 17, CGSizeZero, 30, cg(0x80ffff, 0x30 / 255.0), scale);
  innerShadow(c, body, 17, CGSizeMake(0, 1), 3, cg(0xffffff, 0xa6 / 255.0), scale);
  strokeRounded(NSRectFromCGRect(body), 17, rgb(0xaef8ff), 1.5);
  strokeRounded(NSInsetRect(NSRectFromCGRect(body), 7.5, 7.5), 12, rgb(0xb3eafa, 0x4a / 255.0));
  // The foot.
  const CGRect foot = CGRectMake(-44, 82 + 13.5, 88, 5);
  outerShadow(c, foot, 2.5, 0, 15, cg(0x54ffeb, 0x7a / 255.0), scale);
  fillRounded(NSRectFromCGRect(foot), 2.5, rgb(0x9fedff));
  CGContextRestoreGState(c);
}

NSImage* render(SceneKey key, CGFloat scale) {
  ++gRenders;
  CGContextRef c = bitmap(kWindowWidth, kWindowHeight, scale);
  [NSGraphicsContext saveGraphicsState];
  NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:c flipped:YES];
  background(c);
  switch (key.scene) {
    case Scene::Plain: break;
    case Scene::HoloStart: hologram(c, 0, 33, scale); break;
    case Scene::HoloHome: hologram(c, -11, 32, scale); break;
    case Scene::HoloMulti: hologram(c, -11, 23, scale); break;
    case Scene::Radar: radar(c, key.devices, scale); break;
    case Scene::Projected: projected(c, scale); break;
  }
  [NSGraphicsContext restoreGraphicsState];
  CGImageRef image = CGBitmapContextCreateImage(c);
  NSImage* result = [[NSImage alloc] initWithCGImage:image size:NSMakeSize(kWindowWidth, kWindowHeight)];
  CGImageRelease(image);
  CGContextRelease(c);
  return result;
}

NSImage* sceneImage(SceneKey key) {
  CGContextRef c = NSGraphicsContext.currentContext.CGContext;
  const CGFloat scale =
      c ? std::max<CGFloat>(1, std::abs(CGContextConvertSizeToDeviceSpace(c, CGSizeMake(1, 1)).width)) : 1;
  static std::map<std::tuple<int, int, int>, NSImage*> cache;  // UI thread only
  const auto at = std::make_tuple(static_cast<int>(key.scene), key.devices, static_cast<int>(std::lround(scale * 100)));
  auto it = cache.find(at);
  if (it == cache.end()) it = cache.emplace(at, render(key, scale)).first;
  return it->second;
}

}  // namespace

void drawScene(SceneKey key, NSPoint origin) {
  [sceneImage(key) drawInRect:NSMakeRect(origin.x, origin.y, kWindowWidth, kWindowHeight)
                     fromRect:NSZeroRect
                    operation:NSCompositingOperationSourceOver
                     fraction:1
               respectFlipped:YES
                        hints:@{NSImageHintInterpolation : @(NSImageInterpolationHigh)}];
}

int sceneRenderCount() { return gRenders; }

}  // namespace ed::mac
