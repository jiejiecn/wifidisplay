// SPDX-License-Identifier: GPL-3.0-only
#import "controls.h"

#include <algorithm>
#include <cmath>

using namespace ed::mac;

@implementation EDView
- (BOOL)isFlipped {
  return YES;
}
- (void)setFrame:(NSRect)frame {
  [super setFrame:frame];
  self.needsLayout = YES;
  self.needsDisplay = YES;
}
@end

@implementation EDLabel
+ (instancetype)label:(NSString*)text font:(NSFont*)font color:(NSColor*)color {
  EDLabel* l = [[self alloc] initWithFrame:NSZeroRect];
  l.font = font;
  l.color = color;
  l.text = text;
  return l;
}
- (void)setText:(NSString*)text {
  _text = [text copy];
  self.needsDisplay = YES;
}
- (CGFloat)preferredWidth {
  return textWidth(self.text, self.font);
}
- (CGFloat)heightForWidth:(CGFloat)width {
  return wrappedHeight(self.text, self.font, width, self.lineHeight);
}
- (void)drawRect:(NSRect)dirty {
  if (self.wrap)
    drawWrapped(self.text, self.bounds, self.font, self.color, self.lineHeight, self.align);
  else
    drawLine(self.text, self.bounds, self.font, self.color, self.align);
}
- (BOOL)isAccessibilityElement {
  return self.text.length > 0;
}
- (NSAccessibilityRole)accessibilityRole {
  return NSAccessibilityStaticTextRole;
}
- (id)accessibilityValue {
  return self.text;
}
@end

@implementation EDStatus
- (void)setText:(NSString*)text {
  _text = [text copy];
  self.needsDisplay = YES;
}
- (void)setLit:(BOOL)lit {
  _lit = lit;
  self.needsDisplay = YES;
}
- (void)setHollow:(BOOL)hollow {
  _hollow = hollow;
  self.needsDisplay = YES;
}
// 7 points and 8 to the word in the list, 8 and 9 under a single name.
- (BOOL)small {
  return self.fontSize > 0 && self.fontSize < 15;
}
- (CGFloat)dot {
  return [self small] ? 7 : 8;
}
- (NSPoint)dotCentre {
  return NSMakePoint(5 + [self dot] / 2, NSMidY(self.bounds));
}
- (CGFloat)ringDiameter {
  return [self dot] + 2;
}
- (void)drawRect:(NSRect)dirty {
  const CGFloat y = NSMidY(self.bounds);
  [NSGraphicsContext saveGraphicsState];
  if (self.lit) {
    NSShadow* glow = [NSShadow new];
    glow.shadowColor = rgb(0x54f4d4, 0.47);
    glow.shadowBlurRadius = 10;
    [glow set];
  }
  const CGFloat dot = [self dot], x = 5 + dot + ([self small] ? 8 : 9);
  if (self.hollow) {
    const CGFloat line = [self small] ? 1.8 : 2, r = (self.ringDiameter - line) / 2;
    NSBezierPath* ring = [NSBezierPath bezierPathWithOvalInRect:NSMakeRect(5 + dot / 2 - r, y - r, 2 * r, 2 * r)];
    ring.lineWidth = line;
    [theme::lit() setStroke];
    [ring stroke];
  } else {
    fillCircle(NSMakePoint(5 + dot / 2, y), dot / 2, self.lit ? theme::lit() : theme::idle());
  }
  [NSGraphicsContext restoreGraphicsState];
  drawLine(self.text, NSMakeRect(x, 0, self.bounds.size.width - x, self.bounds.size.height),
           uiFont(self.fontSize ?: 15), self.lit || self.hollow ? theme::lit() : theme::hint());
}
- (BOOL)isAccessibilityElement {
  return YES;
}
- (NSAccessibilityRole)accessibilityRole {
  return NSAccessibilityStaticTextRole;
}
- (id)accessibilityValue {
  return self.text;
}
@end

@implementation EDPing {
  CGFloat _diameter;
}
- (BOOL)isFlipped {
  return YES;
}
- (NSView*)hitTest:(NSPoint)point {
  return nil;
}
- (BOOL)isAccessibilityElement {
  return NO;
}
- (void)placeAt:(NSPoint)centre diameter:(CGFloat)diameter {
  _diameter = diameter;
  self.frame = NSMakeRect(centre.x - 14, centre.y - 14, 28, 28);  // the ring at its widest, 2.4 times
  self.needsDisplay = YES;
}
- (void)setScale:(CGFloat)scale {
  _scale = scale;
  self.needsDisplay = YES;
}
- (void)setOpacity:(CGFloat)opacity {
  _opacity = opacity;
  self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)dirty {
  if (self.opacity <= 0) return;
  // A 1 point line at the size of the dot, scaled with it.
  const CGFloat r = (_diameter - 1) / 2 * self.scale;
  NSBezierPath* ring = [NSBezierPath
      bezierPathWithOvalInRect:NSMakeRect(NSMidX(self.bounds) - r, NSMidY(self.bounds) - r, 2 * r, 2 * r)];
  ring.lineWidth = self.scale;
  [[theme::lit() colorWithAlphaComponent:self.opacity] setStroke];
  [ring stroke];
}
@end

@implementation EDControl {
  NSTrackingArea* _area;
}
- (instancetype)initWithFrame:(NSRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.bordered = NO;
    self.title = @"";
    self.target = self;
    self.action = @selector(fire:);
    _corner = 8;
  }
  return self;
}
- (BOOL)isFlipped {
  return YES;
}
- (BOOL)mouseDownCanMoveWindow {
  return NO;
}
- (BOOL)acceptsFirstMouse:(NSEvent*)event {
  return YES;
}
- (BOOL)acceptsFirstResponder {
  return self.focusable ? self.focusable() : [super acceptsFirstResponder];
}
- (NSTrackingAreaOptions)trackingActivity {
  return NSTrackingActiveInKeyWindow;
}
- (BOOL)becomeFirstResponder {
  [self scrollRectToVisible:self.bounds];  // in a list that scrolls
  return [super becomeFirstResponder];
}
- (void)fire:(id)sender {
  if (self.onClicked) self.onClicked();
}
- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (_area) [self removeTrackingArea:_area];
  _area = [[NSTrackingArea alloc]
      initWithRect:NSZeroRect
           options:NSTrackingMouseEnteredAndExited | [self trackingActivity] | NSTrackingInVisibleRect
             owner:self
          userInfo:nil];
  [self addTrackingArea:_area];
}
- (void)mouseEntered:(NSEvent*)event {
  // Not under a dialog.
  NSView* frame = self.window.contentView.superview;
  if ([frame hitTest:event.locationInWindow] != self || !self.enabled) return;
  _hovered = YES;
  self.needsDisplay = YES;
}
- (void)mouseExited:(NSEvent*)event {
  _hovered = NO;
  self.needsDisplay = YES;
}
- (void)viewDidHide {
  [super viewDidHide];
  _hovered = NO;
}
- (void)setFrame:(NSRect)frame {
  [super setFrame:frame];
  self.needsDisplay = YES;
}
- (void)setEnabled:(BOOL)enabled {
  [super setEnabled:enabled];
  if (!enabled) _hovered = NO;
  self.needsDisplay = YES;
}
- (void)resetCursorRects {
  if (self.enabled) [self addCursorRect:self.bounds cursor:NSCursor.pointingHandCursor];
}
- (void)drawFocusRingMask {
  fillRounded(self.bounds, self.corner, NSColor.blackColor);
}
- (NSRect)focusRingMaskBounds {
  return self.bounds;
}
@end

@implementation EDButton
+ (instancetype)button:(NSString*)title style:(EDButtonStyle)style icon:(Icon)icon {
  EDButton* b = [[EDButton alloc] initWithFrame:NSZeroRect];
  b.title = title;
  b.style = style;
  b.icon = icon;
  b.iconSize = style == EDButtonAdd || style == EDButtonGo ? 20 : style == EDButtonIcon ? 19 : 17;
  b.fontSize = style == EDButtonGo ? 16 : style == EDButtonText || style == EDButtonDanger ? 14 : 15;
  return b;
}
- (void)setStyle:(EDButtonStyle)style {
  _style = style;
  self.needsDisplay = YES;
}
- (void)setIcon:(Icon)icon {
  _icon = icon;
  self.needsDisplay = YES;
}
- (NSFont*)textFont {
  if (self.compact) return uiFont(self.fontSize);
  return uiFont(self.fontSize, self.style == EDButtonGo && !self.light ? NSFontWeightBold
                               : self.style == EDButtonText || self.style == EDButtonDanger ? NSFontWeightRegular
                                                                                              : NSFontWeightMedium);
}
- (CGFloat)gap {
  return self.compact ? 7 : self.style == EDButtonGo ? 10 : 8;
}
- (CGFloat)contentWidth {
  if (self.style == EDButtonIcon) return self.iconSize;
  return textWidth(self.title, [self textFont]) + (self.icon == Icon::None ? 0 : self.iconSize + [self gap]);
}
- (CGFloat)preferredWidth {
  switch (self.style) {
    case EDButtonGo: return [self contentWidth] + 44;
    case EDButtonQuiet:
    case EDButtonAdd: return [self contentWidth] + 48;
    case EDButtonText:
    case EDButtonDanger: return [self contentWidth] + 12;
    case EDButtonIcon: return 36;
  }
  return 0;
}
- (void)drawRect:(NSRect)dirty {
  const NSRect b = self.bounds;
  const CGFloat radius = b.size.height / 2;
  self.corner = self.style == EDButtonText || self.style == EDButtonDanger ? 8 : radius;
  const BOOL pressed = self.highlighted, hover = self.hovered;
  NSColor* fg = theme::ink();
  switch (self.style) {
    case EDButtonGo:
      if (self.enabled) {
        fillRounded(b, radius, pressed ? rgb(0x57dfc3) : hover ? rgb(0xa8fff0) : theme::accent());
        fg = theme::onAccent();
      } else {
        fillRounded(b, radius, theme::soft());
        strokeRounded(b, radius, theme::line());
        fg = theme::sub();
      }
      break;
    case EDButtonQuiet:
    case EDButtonAdd:
      fillRounded(b, radius, rgb(0xffffff, pressed ? 0.18 : hover ? 0.12 : self.style == EDButtonAdd ? 0.035 : 0.043));
      strokeRounded(b, radius,
                    rgb(0xffffff, hover ? 0.42 : self.style == EDButtonAdd ? 0.22 : 0.15));
      fg = !self.enabled ? theme::idle() : self.style == EDButtonAdd ? rgb(0xe0ebff) : theme::ink();
      break;
    case EDButtonText:
    case EDButtonDanger:
      if (pressed || hover) fillRounded(b, 8, rgb(0xffffff, pressed ? 0.14 : 0.08));
      fg = self.style == EDButtonDanger ? theme::warn() : hover ? theme::ink() : self.textColor ?: theme::sub();
      break;
    case EDButtonIcon:
      fillRounded(b, radius, rgb(0xffffff, pressed ? 0.18 : hover ? 0.12 : 0));
      strokeRounded(b, radius, rgb(0xffffff, hover ? 0.42 : 0.13));
      fg = hover ? theme::ink() : theme::hint();
      break;
  }
  CGFloat x = std::round(NSMidX(b) - std::min([self contentWidth], b.size.width) / 2);
  if (self.icon != Icon::None) {
    drawIcon(self.icon, NSMakePoint(x, NSMidY(b) - self.iconSize / 2), self.iconSize, fg);
    x += self.iconSize + [self gap];
  }
  if (self.style != EDButtonIcon)
    drawLine(self.title, NSMakeRect(x, 0, NSMaxX(b) - x, b.size.height), [self textFont], fg);
}
@end

@implementation EDToggle
+ (instancetype)toggle:(NSString*)accessibleName {
  EDToggle* t = [[EDToggle alloc] initWithFrame:NSMakeRect(0, 0, 36, 20)];
  [t setButtonType:NSButtonTypeSwitch];
  t.title = @"";
  t.accessibilityLabel = accessibleName;
  t.corner = 10;
  return t;
}
- (BOOL)on {
  return self.state == NSControlStateValueOn;
}
- (void)setOn:(BOOL)on {
  self.state = on ? NSControlStateValueOn : NSControlStateValueOff;
  self.needsDisplay = YES;
}
- (void)fire:(id)sender {
  self.needsDisplay = YES;
  if (self.onChanged) self.onChanged(self.on);
}
- (void)drawRect:(NSRect)dirty {
  const NSRect r = NSMakeRect(0, 0, 36, 20);
  const BOOL lively = self.hovered || self.highlighted;
  if (self.on) {
    fillRounded(r, 10, lively ? rgb(0xa8fff0) : theme::accent());
  } else {
    const BOOL dim = self.dimWhenOff;
    fillRounded(r, 10, rgb(0xffffff, lively ? 0.24 : dim ? 0x1f / 255.0 : 0.14));
    strokeRounded(r, 10, rgb(0xffffff, lively ? 0.5 : dim ? 0x33 / 255.0 : 0.32));
  }
  fillCircle(NSMakePoint((self.on ? 19.0 : 3.0) + 7.0, 10), self.highlighted ? 7.5 : 7,
             self.on ? theme::onAccent() : self.dimWhenOff ? theme::hint() : theme::ink());
}
@end

@implementation EDDropdown
+ (instancetype)dropdown:(NSString*)accessibleName {
  EDDropdown* d = [[EDDropdown alloc] initWithFrame:NSZeroRect];
  d.accessibilityLabel = accessibleName;
  d.items = @[];
  d.corner = 12;
  return d;
}
- (NSAccessibilityRole)accessibilityRole {
  return NSAccessibilityPopUpButtonRole;
}
- (id)accessibilityValue {
  return [self currentTitle];
}
- (NSString*)currentTitle {
  return self.selected >= 0 && self.selected < static_cast<NSInteger>(self.items.count) ? self.items[self.selected]
                                                                                      : @"";
}
- (void)setSelected:(NSInteger)selected {
  _selected = selected;
  self.needsDisplay = YES;
}
- (void)fire:(id)sender {
  [[self choices] popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, self.bounds.size.height + 4) inView:self];
}
- (NSMenu*)choices {
  NSMenu* menu = [NSMenu new];
  menu.autoenablesItems = NO;
  menu.minimumWidth = self.bounds.size.width;
  for (NSInteger i = 0; i < static_cast<NSInteger>(self.items.count); ++i) {
    NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:self.items[i] action:@selector(pick:) keyEquivalent:@""];
    item.target = self;
    item.tag = i;
    item.state = i == self.selected ? NSControlStateValueOn : NSControlStateValueOff;
    [menu addItem:item];
  }
  return menu;
}
- (void)pick:(NSMenuItem*)item {
  if (item.tag == self.selected) return;
  self.selected = item.tag;
  if (self.onChanged) self.onChanged(item.tag);
}
- (void)drawRect:(NSRect)dirty {
  const NSRect b = self.bounds;
  fillRounded(b, 12, self.highlighted ? rgb(0xffffff, 0.14) : self.hovered ? rgb(0xffffff, 0.09) : theme::soft());
  strokeRounded(b, 12, self.hovered ? rgb(0xffffff, 0.42) : theme::line());
  drawLine([self currentTitle], NSMakeRect(12, 0, b.size.width - 36, b.size.height), uiFont(13),
           self.enabled ? theme::ink() : theme::idle());
  // A chevron pointing down.
  const NSPoint m = NSMakePoint(NSMaxX(b) - 16, NSMidY(b));
  NSBezierPath* path = [NSBezierPath bezierPath];
  path.lineWidth = 1.5;
  [path moveToPoint:NSMakePoint(m.x - 4, m.y - 2)];
  [path lineToPoint:NSMakePoint(m.x, m.y + 2)];
  [path lineToPoint:NSMakePoint(m.x + 4, m.y - 2)];
  [(self.enabled ? theme::sub() : theme::idle()) setStroke];
  [path stroke];
}
@end

namespace {
constexpr double kMin = 2, kMax = 20, kStep = 0.5;
constexpr CGFloat kKnob = 8, kCaptionGap = 10;
}  // namespace

@implementation EDSlider {
  NSTrackingArea* _area;
  BOOL _hovered, _dragging;
}
- (instancetype)initWithFrame:(NSRect)frame {
  if ((self = [super initWithFrame:frame])) _value = 8;
  return self;
}
- (BOOL)isFlipped {
  return YES;
}
- (BOOL)mouseDownCanMoveWindow {
  return NO;
}
- (BOOL)acceptsFirstMouse:(NSEvent*)event {
  return YES;
}
- (BOOL)acceptsFirstResponder {
  return NSApp.fullKeyboardAccessEnabled;
}
- (void)setFrame:(NSRect)frame {
  [super setFrame:frame];
  self.needsDisplay = YES;
}
- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (_area) [self removeTrackingArea:_area];
  _area = [[NSTrackingArea alloc]
      initWithRect:NSZeroRect
           options:NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect
             owner:self
          userInfo:nil];
  [self addTrackingArea:_area];
}
- (void)mouseEntered:(NSEvent*)event {
  _hovered = YES;
  self.needsDisplay = YES;
}
- (void)mouseExited:(NSEvent*)event {
  _hovered = NO;
  self.needsDisplay = YES;
}
- (NSString*)valueText {
  return [NSString stringWithFormat:@"%g Mbps", self.value];
}
- (void)setValue:(double)v {
  _value = std::clamp(std::round(v / kStep) * kStep, kMin, kMax);
  self.needsDisplay = YES;
}
- (void)userSetValue:(double)v {
  const double before = self.value;
  self.value = v;
  if (self.value == before) return;
  NSAccessibilityPostNotification(self, NSAccessibilityValueChangedNotification);
  if (self.onChanged) self.onChanged(self.value);
}
- (NSRect)track {
  const CGFloat l = textWidth(@"更省网速", uiFont(12)) + kCaptionGap;
  const CGFloat r = textWidth(@"更清晰", uiFont(12)) + kCaptionGap;
  return NSMakeRect(l, NSMidY(self.bounds), self.bounds.size.width - l - r, 0);
}
- (void)dragTo:(NSEvent*)event {
  const CGFloat x = [self convertPoint:event.locationInWindow fromView:nil].x;
  const NSRect t = [self track];
  const double f = std::clamp((x - (t.origin.x + kKnob)) / std::max<CGFloat>(1, t.size.width - 2 * kKnob), 0.0, 1.0);
  [self userSetValue:kMin + f * (kMax - kMin)];
}
- (void)mouseDown:(NSEvent*)event {
  _dragging = YES;
  self.needsDisplay = YES;
  [self dragTo:event];
}
- (void)mouseDragged:(NSEvent*)event {
  [self dragTo:event];
}
- (void)mouseUp:(NSEvent*)event {
  _dragging = NO;
  self.needsDisplay = YES;
}
- (void)keyDown:(NSEvent*)event {
  const unichar key = event.charactersIgnoringModifiers.length
                          ? [event.charactersIgnoringModifiers characterAtIndex:0]
                          : 0;
  if (key == NSLeftArrowFunctionKey || key == NSDownArrowFunctionKey)
    [self userSetValue:self.value - kStep];
  else if (key == NSRightArrowFunctionKey || key == NSUpArrowFunctionKey)
    [self userSetValue:self.value + kStep];
  else
    [super keyDown:event];
}
- (void)drawFocusRingMask {
  fillRounded(self.bounds, 8, NSColor.blackColor);
}
- (NSRect)focusRingMaskBounds {
  return self.bounds;
}
- (void)drawRect:(NSRect)dirty {
  const NSRect t = [self track];
  const CGFloat cx = t.origin.x + kKnob + (t.size.width - 2 * kKnob) * (self.value - kMin) / (kMax - kMin);
  const CGFloat cy = t.origin.y;
  fillRounded(NSMakeRect(t.origin.x, cy - 2, t.size.width, 4), 2, theme::line());
  fillRounded(NSMakeRect(t.origin.x, cy - 2, cx - t.origin.x, 4), 2, theme::accent());
  if (_hovered || _dragging) fillCircle(NSMakePoint(cx, cy), 12, rgb(0x7cffe3, _dragging ? 0.35 : 0.22));
  fillCircle(NSMakePoint(cx, cy), 8, theme::accent());
  const CGFloat rw = textWidth(@"更清晰", uiFont(12));
  drawLine(@"更省网速", NSMakeRect(0, 0, t.origin.x, self.bounds.size.height), uiFont(12), theme::sub());
  drawLine(@"更清晰", NSMakeRect(self.bounds.size.width - rw, 0, rw + 1, self.bounds.size.height), uiFont(12),
           theme::sub());
}
- (BOOL)isAccessibilityElement {
  return YES;
}
- (NSAccessibilityRole)accessibilityRole {
  return NSAccessibilitySliderRole;
}
- (NSString*)accessibilityLabel {
  return @"占用网速";
}
- (id)accessibilityValue {
  return [self valueText];
}
- (BOOL)accessibilityPerformIncrement {
  [self userSetValue:self.value + kStep];
  return YES;
}
- (BOOL)accessibilityPerformDecrement {
  [self userSetValue:self.value - kStep];
  return YES;
}
@end

@implementation EDField
+ (instancetype)field:(NSString*)placeholder accessibleName:(NSString*)name {
  EDField* box = [[EDField alloc] initWithFrame:NSZeroRect];
  NSTextField* f = [[NSTextField alloc] initWithFrame:NSZeroRect];
  f.bordered = NO;
  f.drawsBackground = NO;
  f.focusRingType = NSFocusRingTypeNone;
  f.font = uiFont(14);
  f.textColor = theme::ink();
  f.placeholderAttributedString = [[NSAttributedString alloc]
      initWithString:placeholder
          attributes:@{NSFontAttributeName : uiFont(14), NSForegroundColorAttributeName : rgb(0x8b96ae)}];
  f.accessibilityLabel = name;
  f.cell.scrollable = YES;
  f.cell.wraps = NO;
  f.delegate = box;
  box->_field = f;
  [box addSubview:f];
  return box;
}
- (BOOL)mouseDownCanMoveWindow {
  return NO;
}
- (void)setFrame:(NSRect)frame {
  [super setFrame:frame];
  self.field.frame = NSMakeRect(12, std::round((frame.size.height - 19) / 2), frame.size.width - 24, 19);
}
- (BOOL)control:(NSControl*)control textView:(NSTextView*)view doCommandBySelector:(SEL)command {
  if (command == @selector(cancelOperation:) && self.onCancel) {
    self.onCancel();
    return YES;
  }
  if (command != @selector(insertNewline:)) return NO;
  if (self.onSubmit) self.onSubmit();
  return YES;
}
- (void)controlTextDidBeginEditing:(NSNotification*)note {
  self.needsDisplay = YES;
}
- (void)controlTextDidEndEditing:(NSNotification*)note {
  self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)dirty {
  const BOOL editing = self.field.currentEditor != nil;
  fillRounded(self.bounds, 14, theme::soft());
  strokeRounded(self.bounds, 14, editing ? theme::accent() : theme::line(), editing ? 1.5 : 1);
}
- (void)mouseDown:(NSEvent*)event {
  [self.window makeFirstResponder:self.field];
}
@end

@implementation EDList
- (instancetype)initWithFrame:(NSRect)frame {
  if (!(self = [super initWithFrame:frame])) return nil;
  self.drawsBackground = NO;
  self.hasVerticalScroller = YES;
  self.autohidesScrollers = YES;
  self.scrollerStyle = NSScrollerStyleOverlay;
  self.verticalScrollElasticity = NSScrollElasticityNone;
  _canvas = [[EDView alloc] initWithFrame:NSZeroRect];
  _side = 4;
  self.documentView = _canvas;
  return self;
}
- (void)place:(NSRect)visible contentHeight:(CGFloat)height {
  self.frame = NSInsetRect(visible, -self.side, -4);
  _canvas.frame = NSMakeRect(0, 0, visible.size.width + 2 * self.side, height + 8);
}
@end
