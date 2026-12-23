// SPDX-License-Identifier: GPL-3.0-only
#import "pair_dialog.h"

#include <algorithm>
#include <cmath>
#include <string>

#import "art.h"

using namespace ed::mac;
using ed::host::PairDialogState;

namespace {
constexpr CGFloat kX = 495, kW = 355, kButtonW = 340, kBoxW = 49, kBoxH = 65, kBoxGap = 7, kGroupGap = 11;
constexpr std::size_t kDigits = 6;
NSString* const kPrompt = @"输入屏幕上显示的 6 位数字";
NSString* const kAfter = @"以后连接这块屏幕，不用再输数字。";
}  // namespace

@implementation EDPairDialog {
  ed::host::IHostViewModel* _vm;
  EDButton *_back, *_connect;
  std::wstring _digits, _submitted;
  unsigned _serial;
}

- (instancetype)initWithViewModel:(ed::host::IHostViewModel*)vm frame:(NSRect)frame {
  if (!(self = [super initWithFrame:frame])) return nil;
  _vm = vm;
  _pasteboard = NSPasteboard.generalPasteboard;
  const PairDialogState state = vm->pairDialog();
  _serial = state.serial;
  _digits = state.digits;
  _back = [EDButton button:@"返回" style:EDButtonText icon:Icon::Left];
  _back.iconSize = 19;
  _back.fontSize = 15;
  _connect = [EDButton button:@"连接" style:EDButtonGo icon:Icon::None];
  __weak EDPairDialog* weak = self;
  _back.onClicked = ^{
    [weak cancel];
  };
  _connect.onClicked = ^{
    [weak submit];
  };
  [self addSubview:_back];
  [self addSubview:_connect];
  [self refresh];
  return self;
}

- (BOOL)mouseDownCanMoveWindow {
  return NO;
}

// Window coordinates, as in the mockup, to the dialog's.
- (CGFloat)y:(CGFloat)window {
  return window - self.frame.origin.y;
}

// The view model may close the dialog from inside a call, which releases it: whatever goes on to use self
// holds it first.
- (void)cancel {
  EDPairDialog* __attribute__((objc_precise_lifetime)) alive = self;
  _vm->closePairDialog();
}

// Each group of six goes out once.
- (void)submit {
  EDPairDialog* __attribute__((objc_precise_lifetime)) alive = self;
  if (_digits.size() != kDigits || _digits == _submitted || [self sync].busy) return;
  _submitted = _digits;
  _vm->submitCode(std::wstring(_digits));
}

- (PairDialogState)sync {
  const PairDialogState state = _vm->pairDialog();
  if (state.serial != _serial) {
    _serial = state.serial;
    _digits = state.digits;
    _submitted.clear();
  }
  return state;
}

- (void)refresh {
  const PairDialogState state = [self sync];
  _connect.title = state.busy ? @"正在配对…" : @"连接";
  _connect.enabled = !state.busy && _digits.size() == kDigits && _digits != _submitted;
  _back.frame = NSMakeRect(44, [self y:79], _back.preferredWidth, 38);
  const CGFloat lines = [self errorHeight:state];
  const CGFloat error = lines > 0 ? lines + 13 : 0;
  _connect.frame = NSMakeRect(kX, [self y:348 + error], kButtonW, 48);
  self.needsDisplay = YES;
}

// Of the error under the boxes: at most two lines, the button moves down with them.
- (CGFloat)errorHeight:(const PairDialogState&)state {
  if (state.busy || state.error.empty()) return 0;
  return std::min<CGFloat>(wrappedHeight(ns(state.error), uiFont(14), kButtonW, 20), 40);
}

- (NSString*)heading:(const PairDialogState&)state {
  return state.name.empty() ? @"连接屏幕" : [@"连接" stringByAppendingString:ns(state.name)];
}

- (void)drawRect:(NSRect)dirty {
  const PairDialogState state = [self sync];
  // The picture is the whole window's: without this it would cover the top bar (views do not clip by
  // themselves from macOS 14 on).
  [NSBezierPath clipRect:self.bounds];
  drawScene({Scene::Projected}, NSMakePoint(0, -self.frame.origin.y));
  // The six dots on the screen, as on the display that shows the number.
  [NSGraphicsContext saveGraphicsState];
  NSAffineTransform* skew = [NSAffineTransform transform];
  skew.transformStruct = {1, kProjectedSkew, 0, 1, kProjectedX, [self y:kProjectedY]};
  [skew concat];
  CGFloat dot = -66.5 + 6;
  for (std::size_t i = 0; i < kDigits; ++i, dot += i == 3 ? 33 : 22)
    fillCircle(NSMakePoint(dot, 0), 6, NSColor.whiteColor);
  [NSGraphicsContext restoreGraphicsState];

  drawLine([self heading:state], NSMakeRect(kX, [self y:140], kW, 43), uiFont(32, NSFontWeightBold), theme::ink());
  drawLine(kPrompt, NSMakeRect(kX, [self y:196], kW, 29), uiFont(16), theme::sub());
  CGFloat x = kX;
  const CGFloat top = [self y:254];
  for (std::size_t i = 0; i < kDigits; ++i, x += kBoxW + kBoxGap) {
    if (i == 3) x += kGroupGap;
    const NSRect box = NSMakeRect(x, top, kBoxW, kBoxH);
    const bool active = !state.busy && i == _digits.size();
    fillRounded(box, 13, theme::soft());
    strokeRounded(box, 13, active ? theme::accent() : theme::line(), active ? 2 : 1);
    if (i < _digits.size())
      drawLine(ns(_digits.substr(i, 1)), box, digitFont(32), state.busy ? theme::sub() : theme::ink(),
               NSTextAlignmentCenter);
    else if (active)
      fillBox(NSMakeRect(NSMidX(box) - 1, NSMidY(box) - 14, 2, 28), theme::accent());
  }
  if (const CGFloat h = [self errorHeight:state]; h > 0)
    drawWrapped(ns(state.error), NSMakeRect(kX, [self y:331], kButtonW, h), uiFont(14), theme::warn(), 20);
  drawLine(kAfter, NSMakeRect(kX, NSMaxY(_connect.frame) + 16, kButtonW, 20), uiFont(14), theme::sub(),
           NSTextAlignmentCenter);
}

// ---- input: the dialog takes every click and key.
- (NSView*)hitTest:(NSPoint)point {
  NSView* hit = [super hitTest:point];
  if (hit) return hit;
  return NSPointInRect(point, self.frame) ? self : nil;
}
- (void)mouseDown:(NSEvent*)event {
}
- (void)scrollWheel:(NSEvent*)event {
}
- (BOOL)acceptsFirstResponder {
  return YES;
}

- (void)append:(NSString*)text replace:(BOOL)replace {
  EDPairDialog* __attribute__((objc_precise_lifetime)) alive = self;
  if ([self sync].busy) return;
  std::wstring digits;
  for (wchar_t ch : ws(text)) {
    if (ch >= L'０' && ch <= L'９') ch = static_cast<wchar_t>(ch - L'０' + L'0');  // full width
    if (ch >= L'0' && ch <= L'9') digits.push_back(ch);
  }
  if (digits.empty()) return;
  if (replace) _digits.clear();
  for (wchar_t ch : digits)
    if (_digits.size() < kDigits) _digits.push_back(ch);
  NSAccessibilityPostNotification(self, NSAccessibilityValueChangedNotification);
  [self submit];
  [self refresh];
}

// 编辑 › 粘贴: a pasted code replaces what was typed.
- (void)paste:(id)sender {
  [self append:[self.pasteboard stringForType:NSPasteboardTypeString] ?: @"" replace:YES];
}

- (void)cancelOperation:(id)sender {
  [self cancel];
}

- (void)keyDown:(NSEvent*)event {
  EDPairDialog* __attribute__((objc_precise_lifetime)) alive = self;
  if (event.keyCode == 53) return [self cancel];  // Esc
  // Tab and ⇧Tab go round inside the dialog: the digits and, with full keyboard access, the buttons. Left to
  // the window they would reach the controls behind it. The buttons pass the key up to here.
  if (event.keyCode == 48) {
    NSMutableArray<NSResponder*>* stops = [NSMutableArray arrayWithObject:self];
    for (EDButton* b in @[ _connect, _back ])
      if (b.acceptsFirstResponder && b.enabled) [stops addObject:b];
    const NSUInteger now = [stops indexOfObject:self.window.firstResponder];
    const NSUInteger step = event.modifierFlags & NSEventModifierFlagShift ? stops.count - 1 : 1;
    [self.window makeFirstResponder:stops[now == NSNotFound ? 0 : (now + step) % stops.count]];
    return;
  }
  if ([self sync].busy) return;
  if (event.keyCode == 51) {  // Backspace
    if (!_digits.empty()) _digits.pop_back();
    _submitted.clear();
    [self refresh];
    return;
  }
  if (!(event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl)))
    [self append:event.characters ?: @"" replace:NO];
}

- (BOOL)isAccessibilityElement {
  return NO;
}
- (NSArray*)accessibilityChildren {
  NSAccessibilityElement* digits = [NSAccessibilityElement accessibilityElementWithRole:NSAccessibilityStaticTextRole
                                                                                  frame:NSZeroRect
                                                                                  label:nil
                                                                                 parent:self];
  const PairDialogState state = _vm->pairDialog();
  digits.accessibilityValue =
      [NSString stringWithFormat:@"%@。%@。已输入：%@。%@%@", [self heading:state], kPrompt, ns(_digits),
                                 state.busy ? @"正在配对…" : ns(state.error), kAfter];
  return @[ digits, _connect, _back ];
}
@end
