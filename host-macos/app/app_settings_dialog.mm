// SPDX-License-Identifier: GPL-3.0-only
// Sizes and colours: .dlg, .r, .why, .tip and setdlg of docs/mockups/style-cosmos-v9-host-low-latency.html.
#import "app_settings_dialog.h"

#include <algorithm>
#include <cmath>

using namespace ed::mac;

namespace {
constexpr CGFloat kWidth = 460, kHeight = 344, kHeightLow = 424, kFooter = 52, kBar = 56;
constexpr CGFloat kGroup = 80;  // what 画面 adds
constexpr NSTimeInterval kDwell = 0.3;
constexpr unsigned short kReturn = 36, kTab = 48, kSpace = 49, kEscape = 53, kKeypadEnter = 76;
NSString* const kAbout =
    @"通过局域网，把另一台设备变成这台电脑的扩展屏，像普通显示器一样使用。只传画面，不传声音，也不控制这台电脑。";
NSString* const kAutostartHelp = @"登录 macOS 后自动打开，留在菜单栏里";
NSString* const kLowHelp = @"画面延迟更低，可能更耗电";
NSString* const kTipTitle = @"专门针对 Intel 显卡";
NSString* const kTipText = @"使用 Intel 显卡编码时，画面延迟更低。用其他显卡或软件编码时不起作用。";
constexpr CGFloat kTipWidth = 250, kTipTextWidth = kTipWidth - 30;
constexpr CGFloat kShadowRoom = 40;  // around the bubble: views may clip what they draw (macOS 13)

NSColor* note() { return rgb(0x8793ab); }
}  // namespace

// Text and picture of the dialog: unlike elsewhere, dragging them does not move the window.
@interface EDAppLabel : EDLabel
@end
@implementation EDAppLabel
- (BOOL)mouseDownCanMoveWindow {
  return NO;
}
@end

@interface EDAppIcon : EDView
@end
@implementation EDAppIcon
- (BOOL)mouseDownCanMoveWindow {
  return NO;
}
- (void)drawRect:(NSRect)dirty {
  [[NSBundle.mainBundle imageForResource:@"AppIcon"] drawInRect:self.bounds
                                                       fromRect:NSZeroRect
                                                      operation:NSCompositingOperationSourceOver
                                                       fraction:1
                                                 respectFlipped:YES
                                                          hints:@{NSImageHintInterpolation : @(NSImageInterpolationHigh)}];
}
@end

// The contents of the panel; the dialog draws the panel itself, with its shadow.
@interface EDAppPanel : EDView {
 @public
  BOOL low;
}
@end
@implementation EDAppPanel
- (BOOL)mouseDownCanMoveWindow {
  return NO;
}
- (void)drawRect:(NSRect)dirty {
  const NSRect b = self.bounds;
  drawIcon(Icon::Power, NSMakePoint(21, 75), 16, theme::hint());
  if (low) drawIcon(Icon::Bolt, NSMakePoint(21, 148), 16, theme::hint());
  // The footer, inside the panel's round corners.
  const CGFloat top = NSHeight(b) - 1 - kFooter;
  [NSGraphicsContext saveGraphicsState];
  [roundedPath(NSInsetRect(b, 1, 1), 21) addClip];
  fillBox(NSMakeRect(1, top, NSWidth(b) - 2, kFooter), rgb(0xffffff, 0x08 / 255.0));
  fillBox(NSMakeRect(1, top, NSWidth(b) - 2, 1), rgb(0xb6ceff, 0x20 / 255.0));
  [NSGraphicsContext restoreGraphicsState];
}
- (BOOL)isAccessibilityElement {
  return YES;
}
- (NSAccessibilityRole)accessibilityRole {
  return NSAccessibilityGroupRole;
}
- (NSAccessibilitySubrole)accessibilitySubrole {
  return NSAccessibilityDialogSubrole;
}
- (NSString*)accessibilityLabel {
  return @"设置";
}
@end

// ✕
@interface EDCloseButton : EDControl
@end
@implementation EDCloseButton
- (void)drawRect:(NSRect)dirty {
  const BOOL lively = self.hovered || self.highlighted;
  if (lively) fillRounded(self.bounds, 13, rgb(0xffffff, self.highlighted ? 0.18 : 0.1));
  drawIcon(Icon::Close, NSMakePoint(NSMidX(self.bounds) - 7, NSMidY(self.bounds) - 7), 14,
           lively ? theme::ink() : rgb(0xc3cbd9), 2);
}
@end

// The ! after 低延迟模式: 14 points drawn, 22 to hit. It only reports what happens to it.
@interface EDWhy : EDControl
@property(nonatomic, copy) void (^onPointer)(BOOL inside);
@property(nonatomic, copy) void (^onFocus)(BOOL focused);
@property(nonatomic) BOOL hot;  // the bubble is there for the pointer
@end
@implementation EDWhy
// Without an enter event (the dialog opened under the pointer) an exit is still due.
- (BOOL)pointerStartsInside {
  return self.window &&
         NSPointInRect([self convertPoint:self.window.mouseLocationOutsideOfEventStream fromView:nil], self.bounds);
}
// Also while the window is not the key one: otherwise activating the window would count as moving in again.
- (NSTrackingAreaOptions)trackingActivity {
  return [self pointerStartsInside] ? NSTrackingActiveAlways | NSTrackingAssumeInside : NSTrackingActiveAlways;
}
- (void)mouseEntered:(NSEvent*)event {
  [super mouseEntered:event];
  if (self.hovered && self.onPointer) self.onPointer(YES);
}
- (void)mouseExited:(NSEvent*)event {
  [super mouseExited:event];
  if (self.onPointer) self.onPointer(NO);
}
- (BOOL)becomeFirstResponder {
  if (![super becomeFirstResponder]) return NO;
  self.needsDisplay = YES;
  if (self.onFocus) self.onFocus(YES);
  return YES;
}
- (BOOL)resignFirstResponder {
  if (![super resignFirstResponder]) return NO;
  self.needsDisplay = YES;
  if (self.onFocus) self.onFocus(NO);
  return YES;
}
- (void)setHot:(BOOL)hot {
  _hot = hot;
  self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)dirty {
  const BOOL hot = self.hot || self.hovered;
  if (self.highlighted)
    fillRounded(self.bounds, 11, rgb(0x54f4d4, 0x59 / 255.0));
  else if (hot)
    fillRounded(self.bounds, 11, rgb(0x54f4d4, 0x1f / 255.0));
  // The ring is drawn here, not by AppKit, so that screenshots have it too.
  if (self.window.firstResponder == self) strokeRounded(self.bounds, 11, theme::accent(), 2);
  drawIcon(Icon::Warn, NSMakePoint(NSMidX(self.bounds) - 7, NSMidY(self.bounds) - 7), 14,
           self.highlighted ? theme::ink() : hot ? theme::lit() : theme::hint(), 2);
}
@end

// The bubble, to the right of the icon; its arrow points at it. Not clicked, not read out (the icon says it).
@interface EDTip : EDView
@end
@implementation EDTip
+ (CGFloat)textHeight {
  return wrappedHeight(kTipText, uiFont(12), kTipTextWidth, 18);
}
- (NSView*)hitTest:(NSPoint)point {
  return nil;
}
- (BOOL)isAccessibilityElement {
  return NO;
}
- (void)drawRect:(NSRect)dirty {
  // The view reaches kShadowRoom beyond the bubble on every side.
  const CGFloat x = kShadowRoom, y = kShadowRoom;
  const NSRect box = NSInsetRect(self.bounds, kShadowRoom, kShadowRoom);
  NSColor* fill = rgb(0x1b2942);
  NSColor* edge = rgb(0xffffff, 0x3d / 255.0);
  [NSGraphicsContext saveGraphicsState];
  NSShadow* shadow = [NSShadow new];
  shadow.shadowColor = rgb(0x020719, 0.65);
  shadow.shadowOffset = NSMakeSize(0, -10);
  shadow.shadowBlurRadius = 28;
  [shadow set];
  fillRounded(box, 12, fill);
  [NSGraphicsContext restoreGraphicsState];
  strokeRounded(box, 12, edge);
  // The arrow's middle is 40 below the top, level with the icon.
  NSBezierPath* arrow = [NSBezierPath bezierPath];
  [arrow moveToPoint:NSMakePoint(x + 1.5, y + 33)];
  [arrow lineToPoint:NSMakePoint(x - 6.5, y + 40)];
  [arrow lineToPoint:NSMakePoint(x + 1.5, y + 47)];
  [fill setFill];
  [arrow fill];
  arrow.lineWidth = 1;
  [edge setStroke];
  [arrow stroke];
  drawLine(kTipTitle, NSMakeRect(x + 15, y + 11, kTipTextWidth, 18), uiFont(12.5, NSFontWeightBold), theme::ink());
  drawWrapped(kTipText, NSMakeRect(x + 15, y + 32, kTipTextWidth, [EDTip textHeight]), uiFont(12), rgb(0xb9c4da),
              18);
}
@end

@implementation EDAppSettingsDialog {
  ed::host::IHostViewModel* _vm;
  BOOL _low;
  EDAppPanel* _box;
  EDToggle *_autostart, *_lowLatency;
  EDWhy* _why;
  EDTip* _tip;
  EDCloseButton* _close;
  EDButton* _done;
  NSArray<EDControl*>* _stops;  // in the order of Tab
  NSTimer* _timer;
  BOOL _byHover, _byClick, _byFocus;  // why the bubble is there
}

- (instancetype)initWithViewModel:(ed::host::IHostViewModel*)vm frame:(NSRect)frame {
  if (!(self = [super initWithFrame:frame])) return nil;
  _vm = vm;
  _low = vm->lowLatencyAvailable();
  _keyboardNavigation = ^BOOL {
    return NSApp.fullKeyboardAccessEnabled;
  };
  __weak EDAppSettingsDialog* weak = self;
  _pointerLocation = ^NSPoint {
    NSWindow* window = weak.window;
    return window ? window.mouseLocationOutsideOfEventStream : NSMakePoint(-1, -1);
  };
  const CGFloat height = _low ? kHeightLow : kHeight;
  _panel = NSMakeRect(std::round((frame.size.width - kWidth) / 2), std::round((frame.size.height - height) / 2),
                      kWidth, height);
  _box = [[EDAppPanel alloc] initWithFrame:_panel];
  _box->low = _low;
  [self addSubview:_box];

  const auto label = [self](NSString* text, NSFont* font, NSColor* color, NSRect r) {
    EDLabel* l = [EDAppLabel label:text font:font color:color];
    l.frame = r;
    [self->_box addSubview:l];
    return l;
  };
  const auto group = [&](NSString* text, CGFloat y) {
    label(text, uiFont(11.5, NSFontWeightBold), theme::lit(), NSMakeRect(21, y, 200, 16));
  };

  label(@"设置", uiFont(16, NSFontWeightBold), theme::ink(), NSMakeRect(21, 1, 200, 48));
  group(@"启动", 49);
  label(@"开机自动启动", uiFont(12.5), theme::ink(), NSMakeRect(47, 68, 300, 16));
  label(kAutostartHelp, uiFont(11), note(), NSMakeRect(47, 84, 300, 15));
  _autostart = [EDToggle toggle:@"开机自动启动"];
  _autostart.accessibilityHelp = kAutostartHelp;
  _autostart.dimWhenOff = YES;
  _autostart.frame = NSMakeRect(403, 73, 36, 20);
  _autostart.onChanged = ^(BOOL on) {
    [weak setAutostart:on];
  };
  [_box addSubview:_autostart];

  if (_low) {
    group(@"画面", 122);
    EDLabel* title = label(@"低延迟模式", uiFont(12.5), theme::ink(), NSZeroRect);
    title.frame = NSMakeRect(47, 141, title.preferredWidth, 16);
    label(kLowHelp, uiFont(11), note(), NSMakeRect(47, 157, 300, 15));
    _why = [[EDWhy alloc] initWithFrame:NSMakeRect(std::max<CGFloat>(111, NSMaxX(title.frame) + 1), 139, 22, 22)];
    _why.corner = 11;
    _why.focusRingType = NSFocusRingTypeNone;
    _why.accessibilityLabel = [NSString stringWithFormat:@"%@。%@", kTipTitle, kTipText];
    _why.onClicked = ^{
      [weak clickedWhy];
    };
    _why.onPointer = ^(BOOL inside) {
      [weak pointerOnWhy:inside];
    };
    _why.onFocus = ^(BOOL focused) {
      [weak focusOnWhy:focused];
    };
    [_box addSubview:_why];
    _lowLatency = [EDToggle toggle:@"低延迟模式"];
    _lowLatency.accessibilityHelp = kLowHelp;
    _lowLatency.dimWhenOff = YES;
    _lowLatency.frame = NSMakeRect(403, 146, 36, 20);
    _lowLatency.onChanged = ^(BOOL on) {
      [weak setLowLatency:on];
    };
    [_box addSubview:_lowLatency];
  }

  const CGFloat d = _low ? kGroup : 0;
  group(@"关于", 115 + d);
  EDAppIcon* icon = [[EDAppIcon alloc] initWithFrame:NSMakeRect(21, 141 + d, 48, 48)];
  [_box addSubview:icon];
  label(@"无线扩展屏", uiFont(16, NSFontWeightBold), theme::ink(), NSMakeRect(83, 144 + d, 300, 22));
  label([@"电脑端 · 版本 " stringByAppendingString:ns(vm->appVersion())], uiFont(12), note(),
        NSMakeRect(83, 169 + d, 300, 17));
  EDLabel* about = label(kAbout, uiFont(12.5), theme::sub(), NSMakeRect(21, 205 + d, 418, 42));
  about.wrap = YES;
  about.lineHeight = 20;
  label(@"本软件以 GPL-3.0 许可证开源", uiFont(12), note(), NSMakeRect(21, 253 + d, 418, 20));
  label(@"修改后立即生效", uiFont(11.5), note(), NSMakeRect(21, height - 52, 220, 51));

  _close = [[EDCloseButton alloc] initWithFrame:NSMakeRect(421, 12, 26, 26)];
  _close.accessibilityLabel = @"关闭";
  _close.corner = 13;
  _done = [EDButton button:@"完成" style:EDButtonGo icon:Icon::None];
  _done.fontSize = 13;
  const CGFloat w = textWidth(@"完成", uiFont(13, NSFontWeightBold)) + 40;
  _done.frame = NSMakeRect(439 - w, height - 43, w, 32);
  _close.onClicked = ^{
    [weak close];
  };
  _done.onClicked = ^{
    [weak close];
  };
  [_box addSubview:_close];
  [_box addSubview:_done];

  _stops = _low ? @[ _autostart, _why, _lowLatency, _close, _done ] : @[ _autostart, _close, _done ];
  for (EDControl* c in _stops)
    c.focusable = ^BOOL {
      EDAppSettingsDialog* me = weak;
      return me && me.keyboardNavigation();
    };

  if (_low) {
    // Over the panel; 20 right of the icon's middle.
    const NSPoint mark = NSMakePoint(_panel.origin.x + NSMidX(_why.frame), _panel.origin.y + NSMidY(_why.frame));
    _tip = [[EDTip alloc] initWithFrame:NSInsetRect(NSMakeRect(mark.x + 20, mark.y - 40, kTipWidth,
                                                               [EDTip textHeight] + 44),
                                                    -kShadowRoom, -kShadowRoom)];
    _tip.hidden = YES;
    [self addSubview:_tip];
  }
  [self refresh];
  return self;
}

- (void)dealloc {
  [_timer invalidate];
}

- (void)setAutostart:(BOOL)on {
  _vm->setAutostart(on);
  [self refresh];  // shows what the system took
}

- (void)setLowLatency:(BOOL)on {
  _vm->setLowLatency(on);
  [self refresh];
}

- (void)refresh {
  _autostart.on = _vm->autostart();
  _lowLatency.on = _vm->lowLatency();
}

- (void)close {
  if (self.onClose) self.onClose();
}

// Esc: the bubble first, then the dialog.
- (void)cancel {
  if (self.tipShown)
    [self dismissTip];
  else
    [self close];
}

// ---- the bubble
- (BOOL)tipShown {
  return _tip && !_tip.hidden;
}

- (NSTimer*)tipTimer {
  return _timer.valid ? _timer : nil;
}

- (void)updateTip {
  _tip.hidden = !(_byHover || _byClick || _byFocus);
  _why.hot = _byHover || _byClick;
}

- (void)stopTimer {
  [_timer invalidate];
  _timer = nil;
}

- (BOOL)pointerIsOnWhy {
  return _why && NSPointInRect([_why convertPoint:self.pointerLocation() fromView:nil], _why.bounds);
}

// Opened under the pointer, there is no enter event. Looked at once: doing it with the tracking areas would bring
// the bubble back after Esc.
- (void)viewDidMoveToWindow {
  [super viewDidMoveToWindow];
  if (self.window && [self pointerIsOnWhy]) [self pointerOnWhy:YES];
}

- (void)pointerOnWhy:(BOOL)inside {
  [self stopTimer];
  if (inside) {
    __weak EDAppSettingsDialog* weak = self;
    _timer = [NSTimer timerWithTimeInterval:kDwell
                                    repeats:NO
                                      block:^(NSTimer*) {
                                        [weak dwelled];
                                      }];
    [NSRunLoop.mainRunLoop addTimer:_timer forMode:NSRunLoopCommonModes];
  } else {
    _byHover = _byClick = NO;
    [self updateTip];
  }
}

- (void)dwelled {
  _byHover = YES;
  [self updateTip];
}

// By where the pointer is, not by the enter events: there is none when the dialog opens under the pointer.
- (void)clickedWhy {
  if (![self pointerIsOnWhy]) return;  // pressed with the keyboard or by VoiceOver
  [self stopTimer];
  _byClick = YES;
  [self updateTip];
}

- (void)focusOnWhy:(BOOL)focused {
  _byFocus = focused;
  [self updateTip];
}

- (void)showTip {
  if (!_tip) return;
  _byClick = YES;
  [self updateTip];
}

- (void)dismissTip {
  [self stopTimer];
  _byHover = _byClick = _byFocus = NO;
  [self updateTip];
}

- (void)mousePressed {
  if ([_stops containsObject:static_cast<EDControl*>(self.window.firstResponder)])
    [self.window makeFirstResponder:self];
}

// ---- input: the dialog takes every click and key.
- (BOOL)mouseDownCanMoveWindow {
  return NO;
}
- (void)mouseDown:(NSEvent*)event {
  // The empty title bar, under the mask, still moves the window.
  if ([self convertPoint:event.locationInWindow fromView:nil].y < kBar)
    [self.window performWindowDragWithEvent:event];
}
- (void)scrollWheel:(NSEvent*)event {
}
- (BOOL)acceptsFirstResponder {
  return YES;
}
- (void)cancelOperation:(id)sender {
  [self cancel];
}

// Keys of the controls come up to here. Tab goes round inside the dialog; left to the window it would reach the
// controls behind it.
- (void)keyDown:(NSEvent*)event {
  const unsigned short code = event.keyCode;
  if (code == kEscape) return [self cancel];
  const NSUInteger now = [_stops indexOfObject:static_cast<EDControl*>(self.window.firstResponder)];
  if (code == kTab) {
    NSMutableArray<EDControl*>* stops = [NSMutableArray new];
    for (EDControl* c in _stops)
      if (c.acceptsFirstResponder && c.enabled) [stops addObject:c];
    if (!stops.count) return;
    const BOOL back = (event.modifierFlags & NSEventModifierFlagShift) != 0;
    NSUInteger at = [stops indexOfObject:static_cast<EDControl*>(self.window.firstResponder)];
    if (at == NSNotFound)
      at = back ? stops.count - 1 : 0;
    else
      at = (at + (back ? stops.count - 1 : 1)) % stops.count;
    [self.window makeFirstResponder:stops[at]];
  } else if (now != NSNotFound && (code == kSpace || code == kReturn || code == kKeypadEnter)) {
    [_stops[now] performClick:nil];
  }
}

- (void)drawRect:(NSRect)dirty {
  fillBox(self.bounds, rgb(0x051022, 0x99 / 255.0));
  [NSGraphicsContext saveGraphicsState];
  NSShadow* shadow = [NSShadow new];
  shadow.shadowColor = rgb(0x020719, 0x80 / 255.0);
  shadow.shadowOffset = NSMakeSize(0, -20);
  shadow.shadowBlurRadius = 60;
  [shadow set];
  fillRounded(_panel, 22, rgb(0x0f1a2d));
  [NSGraphicsContext restoreGraphicsState];
  strokeRounded(_panel, 22, rgb(0xffffff, 0x36 / 255.0));
}
@end
