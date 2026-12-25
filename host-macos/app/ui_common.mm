// SPDX-License-Identifier: GPL-3.0-only
#import "ui_common.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace ed::mac {

NSString* ns(const std::wstring& text) {  // wchar_t is UTF-32 here
  return [[NSString alloc] initWithBytes:text.data()
                                  length:text.size() * sizeof(wchar_t)
                                encoding:NSUTF32LittleEndianStringEncoding]
             ?: @"";
}

std::wstring ws(NSString* text) {
  NSData* data = [text dataUsingEncoding:NSUTF32LittleEndianStringEncoding];
  return std::wstring(static_cast<const wchar_t*>(data.bytes), data.length / sizeof(wchar_t));
}

NSColor* rgb(unsigned value, CGFloat alpha) {
  return [NSColor colorWithSRGBRed:((value >> 16) & 0xff) / 255.0
                             green:((value >> 8) & 0xff) / 255.0
                              blue:(value & 0xff) / 255.0
                             alpha:alpha];
}

namespace theme {
NSColor* window() { return rgb(0x0b1120); }
NSColor* ink() { return rgb(0xf5f9ff); }
NSColor* sub() { return rgb(0xa1acc3); }
NSColor* hint() { return rgb(0xaab6d1); }
NSColor* idle() { return rgb(0x728097); }
NSColor* lit() { return rgb(0x54f4d4); }
NSColor* accent() { return rgb(0x7cffe3); }
NSColor* onAccent() { return rgb(0x06271f); }
NSColor* line() { return rgb(0xffffff, 0x26 / 255.0); }
NSColor* soft() { return rgb(0xffffff, 0x0b / 255.0); }
NSColor* warn() { return rgb(0xffc091); }
}  // namespace theme

NSFont* uiFont(CGFloat size, NSFontWeight weight) { return [NSFont systemFontOfSize:size weight:weight]; }

NSFont* digitFont(CGFloat size) {
  return [NSFont monospacedDigitSystemFontOfSize:size weight:NSFontWeightSemibold] ?: uiFont(size);
}

NSBezierPath* roundedPath(NSRect r, CGFloat radius) {
  return [NSBezierPath bezierPathWithRoundedRect:r xRadius:radius yRadius:radius];
}

void fillRounded(NSRect r, CGFloat radius, NSColor* color) {
  [color setFill];
  [roundedPath(r, radius) fill];
}

void strokeRounded(NSRect r, CGFloat radius, NSColor* color, CGFloat width) {
  NSBezierPath* path =
      roundedPath(NSInsetRect(r, width / 2, width / 2), std::max<CGFloat>(0, radius - width / 2));
  path.lineWidth = width;
  [color setStroke];
  [path stroke];
}

void fillCircle(NSPoint centre, CGFloat radius, NSColor* color) {
  [color setFill];
  [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(centre.x - radius, centre.y - radius, 2 * radius, 2 * radius)]
      fill];
}

void fillBox(NSRect r, NSColor* color) {
  [color setFill];
  NSRectFillUsingOperation(r, NSCompositingOperationSourceOver);
}

namespace {

NSDictionary* attributes(NSFont* font, NSColor* color, NSTextAlignment align, NSLineBreakMode mode,
                         CGFloat lineHeight) {
  NSMutableParagraphStyle* style = [NSMutableParagraphStyle new];
  style.alignment = align;
  style.lineBreakMode = mode;
  if (lineHeight > 0) style.minimumLineHeight = style.maximumLineHeight = lineHeight;
  // Simplified Chinese glyph forms and full width punctuation, whatever the system's language is.
  return @{
    NSFontAttributeName : font,
    NSForegroundColorAttributeName : color,
    NSParagraphStyleAttributeName : style,
    NSLanguageIdentifierAttributeName : @"zh-Hans"
  };
}

}  // namespace

CGFloat textWidth(NSString* text, NSFont* font) {
  return std::ceil([text sizeWithAttributes:attributes(font, theme::ink(), NSTextAlignmentLeft,
                                                       NSLineBreakByClipping, 0)]
                       .width);
}

CGFloat wrappedHeight(NSString* text, NSFont* font, CGFloat width, CGFloat lineHeight) {
  NSDictionary* a = attributes(font, theme::ink(), NSTextAlignmentLeft, NSLineBreakByWordWrapping, lineHeight);
  return std::ceil([text boundingRectWithSize:NSMakeSize(width, CGFLOAT_MAX)
                                      options:NSStringDrawingUsesLineFragmentOrigin
                                   attributes:a]
                       .size.height);
}

void drawLine(NSString* text, NSRect r, NSFont* font, NSColor* color, NSTextAlignment align) {
  NSDictionary* a = attributes(font, color, align, NSLineBreakByTruncatingTail, 0);
  const CGFloat h = std::ceil([text sizeWithAttributes:a].height);
  [text drawWithRect:NSMakeRect(r.origin.x, std::round(NSMidY(r) - h / 2), r.size.width, h)
             options:NSStringDrawingUsesLineFragmentOrigin | NSStringDrawingTruncatesLastVisibleLine
          attributes:a
             context:nil];
}

void drawWrapped(NSString* text, NSRect r, NSFont* font, NSColor* color, CGFloat lineHeight,
                 NSTextAlignment align) {
  [text drawWithRect:r
             options:NSStringDrawingUsesLineFragmentOrigin | NSStringDrawingTruncatesLastVisibleLine
          attributes:attributes(font, color, align, NSLineBreakByWordWrapping, lineHeight)
             context:nil];
}

// ------------------------------------------------------------------ icons
namespace {

// The part of SVG path syntax the icons use: M L H V C Q A Z, absolute and relative; arcs are circular.
NSBezierPath* svgPath(const char* d) {
  NSBezierPath* path = [NSBezierPath bezierPath];
  NSPoint at = NSZeroPoint, start = NSZeroPoint;
  char command = 0;
  const auto skip = [&] {
    while (*d == ' ' || *d == ',') ++d;
  };
  const auto number = [&]() -> CGFloat {
    skip();
    char* end = nullptr;
    // strtod would read "1.5.5" as one number; SVG means two.
    char buffer[32];
    size_t n = 0;
    bool dot = false;
    if (*d == '-' || *d == '+') buffer[n++] = *d++;
    while (n < sizeof buffer - 1 && ((*d >= '0' && *d <= '9') || (*d == '.' && !dot))) {
      dot = dot || *d == '.';
      buffer[n++] = *d++;
    }
    buffer[n] = 0;
    return std::strtod(buffer, &end);
  };
  while (true) {
    skip();
    if (!*d) break;
    if ((*d >= 'A' && *d <= 'Z') || (*d >= 'a' && *d <= 'z')) command = *d++;
    const bool relative = command >= 'a';
    const auto point = [&]() {
      const CGFloat x = number(), y = number();
      return relative ? NSMakePoint(at.x + x, at.y + y) : NSMakePoint(x, y);
    };
    switch (command & ~0x20) {
      case 'M':
        at = start = point();
        [path moveToPoint:at];
        command = relative ? 'l' : 'L';
        break;
      case 'L':
        at = point();
        [path lineToPoint:at];
        break;
      case 'H': {
        const CGFloat x = number();
        at.x = relative ? at.x + x : x;
        [path lineToPoint:at];
        break;
      }
      case 'V': {
        const CGFloat y = number();
        at.y = relative ? at.y + y : y;
        [path lineToPoint:at];
        break;
      }
      case 'C': {
        const NSPoint c1 = point(), c2 = point(), to = point();
        [path curveToPoint:to controlPoint1:c1 controlPoint2:c2];
        at = to;
        break;
      }
      case 'Q': {
        const NSPoint c = point(), to = point();
        [path curveToPoint:to
             controlPoint1:NSMakePoint(at.x + (c.x - at.x) * 2 / 3, at.y + (c.y - at.y) * 2 / 3)
             controlPoint2:NSMakePoint(to.x + (c.x - to.x) * 2 / 3, to.y + (c.y - to.y) * 2 / 3)];
        at = to;
        break;
      }
      case 'A': {
        CGFloat r = number();
        number();  // ry
        number();  // rotation
        const bool large = number() != 0, sweep = number() != 0;
        const NSPoint to = point();
        const CGFloat dx = (to.x - at.x) / 2, dy = (to.y - at.y) / 2, half = std::hypot(dx, dy);
        if (half > 0) {
          r = std::max(r, half);
          const CGFloat h = std::sqrt(std::max<CGFloat>(0, r * r - half * half)) / half * (large == sweep ? -1 : 1);
          const NSPoint c = NSMakePoint(at.x + dx - dy * h, at.y + dy + dx * h);
          [path appendBezierPathWithArcWithCenter:c
                                           radius:r
                                       startAngle:std::atan2(at.y - c.y, at.x - c.x) * 180 / M_PI
                                         endAngle:std::atan2(to.y - c.y, to.x - c.x) * 180 / M_PI
                                        clockwise:!sweep];
        }
        at = to;
        break;
      }
      case 'Z':
        [path closePath];
        at = start;
        break;
      default: return path;
    }
  }
  return path;
}

const char* shape(Icon icon) {
  switch (icon) {
    case Icon::Left: return "M14 6l-6 6 6 6";
    case Icon::Right: return "M9 6l6 6-6 6";
    case Icon::Laptop: return "M5 5h14q1 0 1 1v10H4V6q0-1 1-1ZM2 19h20";
    case Icon::Tv: return "M4 4.5h16q2 0 2 2v10q0 2-2 2H4q-2 0-2-2v-10q0-2 2-2ZM8 22h8M12 18.5V22";
    case Icon::Tablet: return "M7 2h10q2 0 2 2v16q0 2-2 2H7q-2 0-2-2V4q0-2 2-2ZM11 19h2";
    case Icon::Plus: return "M12 4v16M4 12h16";
    case Icon::Help:
      return "M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0ZM9 9a3 3 0 1 1 4 3c-1 .5-1 1-1 2m0 3v.1";
    case Icon::Layout:
      return "M3 4.5h11q1 0 1 1v10q0 1-1 1H3q-1 0-1-1v-10q0-1 1-1ZM18 8.5h3q1 0 1 1v9q0 1-1 1h-7q-1 0-1-1";
    case Icon::Sliders:
      return "M3 8h10M19 8h2M3 16h2M11 16h10M16 5a3 3 0 1 1 0 6 3 3 0 0 1 0-6ZM8 13a3 3 0 1 1 0 6 3 3 0 0 1 0-6Z";
    case Icon::Power: return "M12 3v9M7 6a8 8 0 1 0 10 0";
    case Icon::Bolt: return "M13 2.5 4.5 13.5H11L10 21.5l8.5-11H12Z";
    case Icon::Warn: return "M12 3a9 9 0 1 1 0 18 9 9 0 0 1 0-18ZM12 7.2v5.6M12 16.4v.1";
    case Icon::Close: return "M4 4l16 16M20 4 4 20";
    default: return "";
  }
}

// Not in the mockup: eight teeth around a hub.
NSBezierPath* gearPath() {
  NSBezierPath* path = [NSBezierPath bezierPath];
  for (int i = 0; i < 32; ++i) {
    const CGFloat radius = (i % 4 == 1 || i % 4 == 2) ? 10 : 7.4;
    const CGFloat angle = (i - 1.5) * M_PI / 16;
    const NSPoint p = NSMakePoint(12 + radius * std::cos(angle), 12 + radius * std::sin(angle));
    i == 0 ? [path moveToPoint:p] : [path lineToPoint:p];
  }
  [path closePath];
  [path appendBezierPathWithOvalInRect:NSMakeRect(9, 9, 6, 6)];
  return path;
}

}  // namespace

void drawIcon(Icon icon, NSPoint topLeft, CGFloat size, NSColor* color, CGFloat weight) {
  if (icon == Icon::None) return;
  NSBezierPath* path = icon == Icon::Gear ? gearPath() : svgPath(shape(icon));
  NSAffineTransform* place = [NSAffineTransform transform];
  [place translateXBy:topLeft.x yBy:topLeft.y];
  [place scaleBy:size / 24.0];
  [path transformUsingAffineTransform:place];
  path.lineWidth = weight * size / 24.0;
  path.lineCapStyle = NSLineCapStyleRound;
  path.lineJoinStyle = NSLineJoinStyleRound;
  [color setStroke];
  [path stroke];
}

Icon deviceIcon(const std::wstring& typeLabel) {
  return typeLabel.find(L"Windows") != std::wstring::npos ? Icon::Laptop : Icon::Tv;
}

}  // namespace ed::mac
