// SPDX-License-Identifier: GPL-3.0-only
// Colours and drawing helpers of the "02 星轨" look, the values of docs/mockups/v4/flows/screen-journey.html.
// All views are flipped, 1 point = 1 mockup pixel.
#pragma once
#import <AppKit/AppKit.h>

#include <string>

namespace ed::mac {

NSString* ns(const std::wstring& text);
std::wstring ws(NSString* text);

NSColor* rgb(unsigned value, CGFloat alpha = 1.0);

namespace theme {
NSColor* window();  // behind the drawn background
NSColor* ink();
NSColor* sub();
NSColor* hint();
NSColor* idle();
NSColor* lit();
NSColor* accent();
NSColor* onAccent();
NSColor* line();
NSColor* soft();
NSColor* warn();
}  // namespace theme

NSFont* uiFont(CGFloat size, NSFontWeight weight = NSFontWeightRegular);
NSFont* digitFont(CGFloat size);

NSBezierPath* roundedPath(NSRect r, CGFloat radius);
void fillRounded(NSRect r, CGFloat radius, NSColor* color);
// As a CSS border: the stroke lies inside `r`.
void strokeRounded(NSRect r, CGFloat radius, NSColor* color, CGFloat width = 1.0);
void fillCircle(NSPoint centre, CGFloat radius, NSColor* color);
void fillBox(NSRect r, NSColor* color);

CGFloat textWidth(NSString* text, NSFont* font);
// Height of the text wrapped to `width`; lineHeight 0 = the font's own.
CGFloat wrappedHeight(NSString* text, NSFont* font, CGFloat width, CGFloat lineHeight = 0);
// One line, vertically centred in `r`, truncated with an ellipsis when it does not fit.
void drawLine(NSString* text, NSRect r, NSFont* font, NSColor* color,
              NSTextAlignment align = NSTextAlignmentLeft);
// Wrapped text from the top of `r`; what does not fit ends in an ellipsis.
void drawWrapped(NSString* text, NSRect r, NSFont* font, NSColor* color, CGFloat lineHeight = 0,
                 NSTextAlignment align = NSTextAlignmentLeft);

enum class Icon { None, Left, Right, Laptop, Tv, Tablet, Plus, Help, Layout, Gear, Sliders, Power, Bolt, Warn, Close };
// The mockup's 24x24 stroke icons scaled into the square at `topLeft`.
void drawIcon(Icon icon, NSPoint topLeft, CGFloat size, NSColor* color, CGFloat weight = 1.8);
// The icon of a screen: laptop for a Windows computer, tv otherwise.
Icon deviceIcon(const std::wstring& typeLabel);

}  // namespace ed::mac
