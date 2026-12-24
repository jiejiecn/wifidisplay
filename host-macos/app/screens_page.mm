// SPDX-License-Identifier: GPL-3.0-only
// The first page: no screen, one screen, or the list of them, with the permission card on top.
#import "pages.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

#include "screen_order.h"

using namespace ed::mac;
using ed::host::ScreenInfo;
using ed::host::ScreenState;

namespace {

// The right column: of one screen or none, and of the list.
constexpr CGFloat kStackX = 495, kStackW = 355, kListX = 498, kListW = 337;
constexpr CGFloat kStackMiddle = 285.5, kBottom = 540, kRowH = 88;
constexpr CGFloat kPeek = 46;  // of the row the list is cut at
// The fill of a ready row reaches this far beyond the row on both sides and keeps this much free above and below.
constexpr CGFloat kOut = 14, kGap = 4;
// The list reaches this far beyond the rows: the fill, and its scroller outside of that.
constexpr CGFloat kListSide = kOut + 12;
constexpr double kMaxStep = 0.1;  // after a stall an animation carries on instead of jumping

NSString* stateText(const ScreenInfo& s) {
  // With why the last connection ended on the line below, the short word.
  if (ed::host::canConnect(s)) return s.error.empty() ? @"在线，可以直接连接" : @"在线";
  switch (s.state) {
    case ScreenState::Connected: return @"已连接";
    case ScreenState::Connecting: return @"正在连接…";
    case ScreenState::Reconnecting: return @"正在重新连接";
    case ScreenState::Disconnected: break;
  }
  return @"未连接";
}

// What the connect button of a screen says.
NSString* actionText(const ScreenInfo& s) {
  switch (s.state) {
    case ScreenState::Connected:
    case ScreenState::Reconnecting: return @"断开";
    case ScreenState::Connecting: return @"取消";
    case ScreenState::Disconnected: break;
  }
  return s.needsPairing ? @"配对" : @"连接";
}

void showAction(EDButton* button, const ScreenInfo& s) {
  button.title = actionText(s);
  button.accessibilityLabel = [NSString stringWithFormat:@"%@“%@”", button.title, ns(s.name)];
  // Filled only for what is likely to work: a ready screen, and 配对.
  const bool filled = s.state == ScreenState::Disconnected && (ed::host::canConnect(s) || s.needsPairing);
  button.style = filled ? EDButtonGo : EDButtonQuiet;
}

// The line under the state: why the last connection ended, or a note; at most two lines.
void showNote(EDLabel* label, const ScreenInfo& s) {
  label.text = ns(s.error.empty() ? s.note : s.error);
  label.color = s.error.empty() ? theme::sub() : theme::warn();
  label.hidden = label.text.length == 0;
}
EDLabel* noteLabel() {
  EDLabel* l = [EDLabel label:@"" font:uiFont(13) color:theme::sub()];
  l.wrap = YES;
  l.lineHeight = 19;
  return l;
}
CGFloat noteHeight(EDLabel* label, CGFloat width) {
  return label.hidden ? 0 : std::min<CGFloat>([label heightForWidth:width], 2 * 19);
}

void showStatus(EDStatus* status, const ScreenInfo& s) {
  status.text = stateText(s);
  status.lit = s.state == ScreenState::Connected;
  status.hollow = ed::host::canConnect(s);
}

// The ring at that many seconds after the screen became ready; a negative time is none.
void showRing(EDPing* ping, double seconds) {
  const auto at = ed::host::pingAt(seconds);
  ping.opacity = at ? at->opacity : 0;
  ping.scale = at ? at->scale : 1;
}

// A glow around a rounded box, outside of it only.
void drawGlow(NSRect box, CGFloat radius, CGFloat blur, NSColor* color) {
  [NSGraphicsContext saveGraphicsState];
  NSBezierPath* outside = [NSBezierPath bezierPathWithRect:NSInsetRect(box, -2 * blur, -2 * blur)];
  NSBezierPath* shape = [NSBezierPath bezierPathWithRoundedRect:box xRadius:radius yRadius:radius];
  [outside appendBezierPath:shape];
  outside.windingRule = NSWindingRuleEvenOdd;
  [outside addClip];
  NSShadow* shadow = [NSShadow new];
  shadow.shadowColor = color;
  shadow.shadowBlurRadius = blur;
  [shadow set];
  [NSColor.blackColor setFill];
  [shape fill];
  [NSGraphicsContext restoreGraphicsState];
}

void toggleConnection(HostServices* svc, int screenId) {
  for (const auto& s : svc->vm->screens()) {
    if (s.id != screenId) continue;
    if (s.state == ScreenState::Disconnected)
      svc->vm->connect(screenId);
    else
      svc->vm->disconnect(screenId);
    break;
  }
  svc->changed();
}

}  // namespace

// ---------------------------------------------------------- permission card
// Where Windows offers the driver: 还差一步：允许录制屏幕.
@interface EDPermissionCard : EDView
- (instancetype)initWithServices:(HostServices*)services;
- (void)refresh;
- (CGFloat)heightForWidth:(CGFloat)width;
@end

@implementation EDPermissionCard {
  HostServices* _svc;
  EDLabel *_title, *_text;
  EDButton* _button;
}
- (instancetype)initWithServices:(HostServices*)services {
  if (!(self = [super initWithFrame:NSZeroRect])) return nil;
  _svc = services;
  _title = [EDLabel label:@"" font:uiFont(14, NSFontWeightBold) color:theme::ink()];
  _text = [EDLabel label:@"" font:uiFont(12) color:theme::sub()];
  _text.wrap = YES;
  _text.lineHeight = 18;
  _button = [EDButton button:@"" style:EDButtonGo icon:Icon::None];
  _button.fontSize = 13;
  __weak EDPermissionCard* weak = self;
  _button.onClicked = ^{
    [weak install];
  };
  [self addSubview:_title];
  [self addSubview:_text];
  [self addSubview:_button];
  return self;
}
- (void)install {
  _svc->vm->installDriver();
  _svc->changed();
}
- (void)refresh {
  const auto s = _svc->vm->driverCard();
  self.hidden = !s.visible;
  _title.text = ns(s.title);
  _text.text = ns(s.text);
  _text.color = s.failed ? theme::warn() : theme::sub();
  _button.title = ns(s.button);
  _button.hidden = s.button.empty();
  _button.enabled = !s.busy;
}
- (CGFloat)buttonWidth {
  return _button.hidden ? 0 : _button.preferredWidth - 18;
}
- (CGFloat)textWidthIn:(CGFloat)width {
  return width - 28 - (_button.hidden ? 0 : [self buttonWidth] + 8);
}
- (CGFloat)heightForWidth:(CGFloat)width {
  return 14 + 20 + 4 + std::max<CGFloat>(18, [_text heightForWidth:[self textWidthIn:width]]) + 14;
}
- (void)layout {
  [super layout];
  const CGFloat w = [self textWidthIn:self.bounds.size.width];
  _title.frame = NSMakeRect(14, 14, w, 20);
  _text.frame = NSMakeRect(14, 38, w, self.bounds.size.height - 50);
  const CGFloat bw = [self buttonWidth];
  _button.frame = NSMakeRect(self.bounds.size.width - 14 - bw, std::round(NSMidY(self.bounds) - 17), bw, 34);
}
- (void)drawRect:(NSRect)dirty {
  fillRounded(self.bounds, 18, rgb(0xffc091, 0x14 / 255.0));
  strokeRounded(self.bounds, 18, rgb(0xffc091, 0x40 / 255.0));
}
@end

// ------------------------------------------------------------------- Row
// One screen of the list: icon, name, state, the line under it, 画面设置 and connect. Its frame is kOut wider
// on each side than what it says, for the fill of a ready one.
@interface EDScreenRow : EDView
@property(nonatomic, readonly) int screenId;
@property(nonatomic, readonly) BOOL ready;
- (instancetype)initWithServices:(HostServices*)services screen:(int)screenId;
- (void)show:(const ScreenInfo&)s line:(BOOL)line;
- (CGFloat)heightForWidth:(CGFloat)width;  // of the content
- (void)showRingAt:(double)seconds;
@end

@implementation EDScreenRow {
  HostServices* _svc;
  BOOL _line;
  EDPing* _ping;
  Icon _icon;
  EDLabel *_name, *_note;
  EDStatus* _status;
  EDButton *_gear, *_connect;
}
- (instancetype)initWithServices:(HostServices*)services screen:(int)screenId {
  if (!(self = [super initWithFrame:NSZeroRect])) return nil;
  _svc = services;
  _screenId = screenId;
  _ping = [EDPing new];
  _name = [EDLabel label:@"" font:uiFont(18, NSFontWeightBold) color:theme::ink()];
  _status = [EDStatus new];
  _status.fontSize = 13;
  _note = noteLabel();
  _gear = [EDButton button:@"" style:EDButtonIcon icon:Icon::Gear];
  _connect = [EDButton button:@"连接" style:EDButtonGo icon:Icon::None];
  _connect.fontSize = 15;
  _connect.light = YES;
  __weak EDScreenRow* weak = self;
  _gear.onClicked = ^{
    [weak settings];
  };
  _connect.onClicked = ^{
    [weak connectClicked];
  };
  for (NSView* v in @[ _name, _status, _ping, _note, _gear, _connect ]) [self addSubview:v];
  return self;
}
- (void)settings {
  _svc->openSettings(_screenId);
}
- (void)connectClicked {
  toggleConnection(_svc, _screenId);
}
- (void)show:(const ScreenInfo&)s line:(BOOL)line {
  _line = line;
  _ready = ed::host::canConnect(s);
  _icon = deviceIcon(s.typeLabel);
  _name.text = ns(s.name);
  showStatus(_status, s);
  showNote(_note, s);
  showAction(_connect, s);
  _gear.accessibilityLabel = [NSString stringWithFormat:@"“%@”的画面设置", _name.text];
  self.needsLayout = YES;
  self.needsDisplay = YES;
}
- (CGFloat)pad {
  return _ready ? kGap : 0;
}
- (CGFloat)heightForWidth:(CGFloat)width {
  return 2 * [self pad] + (_note.hidden ? kRowH : 72 + noteHeight(_note, width - 45) + 12);
}
- (void)layout {
  [super layout];
  const CGFloat x = kOut, y = [self pad];
  const CGFloat w = self.bounds.size.width - 2 * kOut, room = w - 45 - 80 - 8 - 36 - 10;
  _name.frame = NSMakeRect(x + 45, y + 19, room, 25);
  _status.frame = NSMakeRect(x + 40, y + 49, room + 5, 18);
  [_ping placeAt:NSMakePoint(x + 40 + _status.dotCentre.x, y + 58) diameter:_status.ringDiameter];
  _note.frame = NSMakeRect(x + 45, y + 72, w - 45, noteHeight(_note, w - 45));
  _gear.frame = NSMakeRect(x + w - 80 - 8 - 36, y + 26, 36, 36);
  _connect.frame = NSMakeRect(x + w - 80, y + 26, 80, 36);
}
- (void)showRingAt:(double)seconds {
  showRing(_ping, seconds);
}
- (void)drawRect:(NSRect)dirty {
  const CGFloat y = [self pad], w = self.bounds.size.width - 2 * kOut;
  if (_ready) {
    const NSRect box = NSMakeRect(0, y, self.bounds.size.width, self.bounds.size.height - 2 * y);
    // No wider than the list leaves around the first row, or it would end in an edge.
    drawGlow(box, 18, 8, rgb(0x54f4d4, 0x14 / 255.0));
    NSBezierPath* shape = [NSBezierPath bezierPathWithRoundedRect:box xRadius:18 yRadius:18];
    [[[NSGradient alloc] initWithStartingColor:rgb(0x54f4d4, 0.14) endingColor:rgb(0x54f4d4, 0.05)]
        drawInBezierPath:shape
                   angle:0];
    strokeRounded(box, 18, rgb(0x54f4d4, 0.35));
  } else if (_line) {
    fillBox(NSMakeRect(kOut, 0, w, 1), rgb(0xb6ceff, 0x20 / 255.0));
  }
  drawIcon(_icon, NSMakePoint(kOut, y + 30), 28, _ready ? theme::lit() : rgb(0xbdcadf), 1.65);
  if (_connect.style == EDButtonGo)
    drawGlow(_connect.frame, _connect.frame.size.height / 2, 18, rgb(0x7cffe3, 0.2));
}
@end

// The device icon and 我的屏幕 above the name of the only screen.
@interface EDKicker : EDLabel
@property(nonatomic) ed::mac::Icon icon;
@end
@implementation EDKicker
- (void)drawRect:(NSRect)dirty {
  drawIcon(self.icon, NSMakePoint(0, NSMidY(self.bounds) - 11), 22, theme::lit());
  drawLine(self.text, NSMakeRect(33, 0, self.bounds.size.width - 33, self.bounds.size.height), self.font, self.color);
}
@end

// ------------------------------------------------------------------- Page
namespace {
// Puts the rows of a list in the order of `context` (screen ids), so that VoiceOver and Tab go as one sees them.
NSComparisonResult byPlace(__kindof NSView* a, __kindof NSView* b, void* context) {
  const auto& ids = *static_cast<const std::vector<int>*>(context);
  const auto place = [&ids](NSView* row) {
    return std::find(ids.begin(), ids.end(), static_cast<EDScreenRow*>(row).screenId) - ids.begin();
  };
  const auto x = place(a), y = place(b);
  return x < y ? NSOrderedAscending : x > y ? NSOrderedDescending : NSOrderedSame;
}
}  // namespace

@implementation EDScreensPage {
  HostServices* _svc;
  EDPermissionCard* _permission;
  // no screen
  EDLabel *_hello, *_helloText;
  EDButton* _addFirst;
  // one screen
  EDKicker* _kicker;
  EDLabel *_name, *_note;
  EDStatus* _status;
  EDButton *_adjust, *_connect, *_addOne, *_settings;
  // the list
  EDLabel* _title;
  EDList* _list;
  EDButton *_add, *_arrange;
  std::map<int, EDScreenRow*> _rows;  // by screen id
  int _only;                          // the screen shown alone
  NSInteger _count;
  EDPing* _ping;                      // of the screen shown alone
  std::vector<int> _shown;            // the screens in the order shown
  BOOL _held;                         // not sorted: the pointer was on the rows
  std::map<int, bool> _wasReady;
  std::map<int, double> _pings;       // seconds since the screen became ready, while the ring spreads
  // While rows slide: seconds since they changed places, where each was, and how far that is from where it goes.
  double _slide;
  std::map<int, CGFloat> _from, _offset, _home;
  NSTimer* _timer;
  CFTimeInterval _at;  // up to when the timer has moved things
  NSTrackingArea* _area;
}

- (instancetype)initWithServices:(HostServices*)services {
  if (!(self = [super initWithServices:services])) return nil;
  _svc = services;
  _slide = -1;
  _ping = [EDPing new];
  __weak EDScreensPage* page = self;
  _onScreen = ^BOOL {
    NSWindow* window = page.window;
    return window.visible && !window.miniaturized;
  };
  _animationsOn = ^BOOL {
    return !NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
  };
  _pointer = ^NSValue* {
    NSWindow* window = page.window;
    if (!window.visible) return nil;
    const NSPoint at = NSEvent.mouseLocation;
    // Not where another window covers this one.
    if ([NSWindow windowNumberAtPoint:at belowWindowWithWindowNumber:0] != window.windowNumber) return nil;
    return [NSValue valueWithPoint:[page convertPoint:[window convertPointFromScreen:at] fromView:nil]];
  };
  _permission = [[EDPermissionCard alloc] initWithServices:services];

  _hello = [EDLabel label:@"多一块屏幕" font:uiFont(36, NSFontWeightBold) color:theme::ink()];
  _helloText = [EDLabel label:@"在电视或平板上打开「无线扩展屏」，\n再从这里添加。" font:uiFont(16) color:theme::sub()];
  _helloText.wrap = YES;
  _helloText.lineHeight = 29;
  _addFirst = [EDButton button:@"添加屏幕" style:EDButtonGo icon:Icon::Plus];

  _kicker = [EDKicker new];
  _kicker.font = uiFont(17, NSFontWeightBold);
  _kicker.color = theme::hint();
  _kicker.text = @"我的屏幕";
  _name = [EDLabel label:@"" font:uiFont(36, NSFontWeightBold) color:theme::ink()];
  _status = [EDStatus new];
  _note = noteLabel();
  _adjust = [EDButton button:@"调整位置" style:EDButtonGo icon:Icon::Layout];
  _adjust.fontSize = 15;
  _connect = [EDButton button:@"连接" style:EDButtonGo icon:Icon::None];
  _connect.fontSize = 15;
  _addOne = [EDButton button:@"添加屏幕" style:EDButtonText icon:Icon::Plus];
  _addOne.iconSize = 18;
  _settings = [EDButton button:@"画面设置" style:EDButtonText icon:Icon::Gear];
  _settings.iconSize = 18;

  _title = [EDLabel label:@"我的屏幕" font:uiFont(32, NSFontWeightBold) color:theme::ink()];
  _list = [EDList new];
  _add = [EDButton button:@"添加屏幕" style:EDButtonAdd icon:Icon::Plus];
  _arrange = [EDButton button:@"调整屏幕位置" style:EDButtonText icon:Icon::Layout];
  _arrange.textColor = rgb(0xc5d4e9);

  __weak EDScreensPage* weak = self;
  _addFirst.onClicked = _addOne.onClicked = _add.onClicked = ^{
    services->navigate(PageId::Connect);
  };
  _adjust.onClicked = _arrange.onClicked = ^{
    services->navigate(PageId::Arrange);
  };
  _connect.onClicked = ^{
    [weak connectClicked];
  };
  _settings.onClicked = ^{
    [weak settingsClicked];
  };
  for (NSView* v in @[
         _permission, _hello, _helloText, _addFirst, _kicker, _name, _status, _ping, _note, _adjust, _connect,
         _addOne, _settings, _title, _list, _add, _arrange
       ])
    [self addSubview:v];
  _list.side = kListSide;
  [self refresh];
  return self;
}

- (void)connectClicked {
  toggleConnection(_svc, _only);
}
- (void)settingsClicked {
  _svc->openSettings(_only);
}

- (SceneKey)scene {
  return {_count == 0 ? Scene::HoloStart : _count == 1 ? Scene::HoloHome : Scene::HoloMulti};
}

- (void)dealloc {
  [_timer invalidate];
}

- (BOOL)canAnimate {
  return !self.hiddenOrHasHiddenAncestor && self.onScreen() && self.animationsOn();
}

// Over the part of the list that the rows take, fills included.
- (BOOL)pointerOnRows {
  if (_shown.size() < 2 || self.hiddenOrHasHiddenAncestor || !self.onScreen()) return NO;
  NSValue* value = self.pointer();
  if (!value) return NO;
  const NSPoint at = value.pointValue;
  // Not under the code dialog.
  NSView* root = self.superview;
  if (![[root hitTest:[self convertPoint:at toView:root.superview]] isDescendantOf:self]) return NO;
  NSRect rows = NSZeroRect;
  for (const int id : _shown) rows = NSUnionRect(rows, [_rows[id] convertRect:_rows[id].bounds toView:self]);
  rows = NSIntersectionRect(rows, [_list.contentView convertRect:_list.contentView.bounds toView:self]);
  return NSPointInRect(at, rows);
}

- (void)pointerMoved {
  if (!_held || [self pointerOnRows]) return;  // every move of the mouse comes here
  [self refresh];
  self.needsDisplay = YES;
}

- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (_area) [self removeTrackingArea:_area];
  _area = [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                       options:NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved |
                                               NSTrackingActiveAlways | NSTrackingInVisibleRect
                                         owner:self
                                      userInfo:nil];
  [self addTrackingArea:_area];
}
- (void)mouseEntered:(NSEvent*)event {
  [self pointerMoved];
}
- (void)mouseMoved:(NSEvent*)event {
  [self pointerMoved];
}
- (void)mouseExited:(NSEvent*)event {
  [self pointerMoved];
}

- (void)refresh {
  const auto saved = _svc->vm->screens();
  const auto sorted = ed::host::screenOrder(saved);
  const auto ids = [self pointerOnRows] ? ed::host::keptOrder(_shown, saved) : sorted;
  _held = ids != sorted;
  const bool animate = [self canAnimate];
  if (animate && ed::host::reordered(_shown, ids)) {
    for (const int id : _shown)
      if (EDScreenRow* row = _rows[id]; row && !row.hidden) _from[id] = row.frame.origin.y;
    _offset.clear();
    _slide = 0;
  }
  const auto list = ed::host::inOrder(saved, ids);
  std::map<int, double> pings;
  std::map<int, bool> ready;
  for (const auto& s : list) {
    const bool now = ed::host::canConnect(s);
    ready[s.id] = now;
    if (!now || !animate) continue;
    const auto was = _wasReady.find(s.id);
    if (was != _wasReady.end() && !was->second)
      pings[s.id] = 0;
    else if (const auto it = _pings.find(s.id); it != _pings.end())
      pings[s.id] = it->second;
  }
  _pings = std::move(pings);
  _wasReady = std::move(ready);
  const bool reorder = ids != _shown;
  _shown = ids;
  _count = static_cast<NSInteger>(list.size());
  [_permission refresh];
  const bool none = list.empty(), one = list.size() == 1, many = list.size() > 1;
  for (NSView* v in @[ _hello, _helloText, _addFirst ]) v.hidden = !none;
  for (NSView* v in @[ _kicker, _name, _status, _addOne, _settings ]) v.hidden = !one;
  for (NSView* v in @[ _title, _list, _add, _arrange ]) v.hidden = !many;
  _note.hidden = _adjust.hidden = _connect.hidden = _ping.hidden = !one;

  // Rows of removed screens are only hidden: one of them may be handling the click that removed it.
  for (auto& [id, row] : _rows) row.hidden = YES;
  if (one) {
    const ScreenInfo& s = list.front();
    _only = s.id;
    _kicker.icon = deviceIcon(s.typeLabel);
    _kicker.needsDisplay = YES;
    _name.text = ns(s.name);
    showStatus(_status, s);
    showNote(_note, s);
    showAction(_connect, s);
    _adjust.hidden = s.state != ScreenState::Connected;
    _adjust.accessibilityLabel = @"调整位置";
    _settings.accessibilityLabel = @"画面设置";
  }
  if (many) {
    bool first = true, previous = false;
    for (const auto& s : list) {
      EDScreenRow* __strong& row = _rows[s.id];
      if (!row) {
        row = [[EDScreenRow alloc] initWithServices:_svc screen:s.id];
        [_list.canvas addSubview:row];
      }
      row.hidden = NO;
      // No line beside the fill of a ready row.
      [row show:s line:!first && !previous && !ed::host::canConnect(s)];
      first = false;
      previous = ed::host::canConnect(s);
    }
    [_list.canvas sortSubviewsUsingFunction:byPlace context:&_shown];
  }
  [self place:list];
  // The key view loop follows the positions: rows are where they belong here, before they start to slide.
  if (reorder && many) {
    [self.window recalculateKeyViewLoop];
    NSAccessibilityPostNotification(self.window, NSAccessibilityLayoutChangedNotification);
  }
  [self slideRows];
  [self showRings];
  [self syncMotion];
}

- (void)place:(const std::vector<ScreenInfo>&)list {
  const bool many = list.size() > 1;
  const CGFloat x = many ? kListX : kStackX, w = many ? kListW : kStackW;
  CGFloat top = 56;  // of the room left for the column
  if (!_permission.hidden) {
    const CGFloat h = [_permission heightForWidth:w];
    _permission.frame = NSMakeRect(x, 66, w, h);
    _permission.needsLayout = YES;
    top = 66 + h + 12;
  }
  const auto middle = [top](CGFloat height) {
    return std::round(std::max(top, std::min(kStackMiddle - height / 2, kBottom - height)));
  };
  if (list.empty()) {
    CGFloat y = middle(197);
    _hello.frame = NSMakeRect(x, y, w, 47);
    _helloText.frame = NSMakeRect(x, y + 60, w, 60);
    _addFirst.frame = NSMakeRect(x, y + 149, std::max<CGFloat>(184, _addFirst.preferredWidth), 48);
  } else if (list.size() == 1) {
    const CGFloat note = noteHeight(_note, w), noteRoom = note > 0 ? note + 6 : 0;
    CGFloat y = middle(249 + noteRoom);
    _kicker.frame = NSMakeRect(x, y, w, 24);
    _name.frame = NSMakeRect(x, y + 41, w, 47);
    _status.frame = NSMakeRect(x - 5, y + 100, w, 22);
    [_ping placeAt:NSMakePoint(x - 5 + _status.dotCentre.x, y + 111) diameter:_status.ringDiameter];
    _note.frame = NSMakeRect(x, y + 126, w, note);
    y += 151 + noteRoom;
    CGFloat bx = x;
    if (!_adjust.hidden) {
      _adjust.frame = NSMakeRect(bx, y, _adjust.preferredWidth, 44);
      bx = NSMaxX(_adjust.frame) + 12;
    }
    // 连接 has one size, filled or outlined.
    const bool idle = list.front().state == ScreenState::Disconnected;
    const CGFloat cw = std::max<CGFloat>(idle ? 132 : 78, _connect.preferredWidth - 10);
    _connect.frame = NSMakeRect(bx, y, cw, 44);
    // Text buttons have 6 points of padding.
    _addOne.frame = NSMakeRect(x - 6, y + 61, _addOne.preferredWidth, 38);
    _settings.frame = NSMakeRect(NSMaxX(_addOne.frame) + 16, y + 61, _settings.preferredWidth, 38);
  } else {
    const CGFloat y = _permission.hidden ? 122 : top;
    _title.frame = NSMakeRect(x, y, w, 42);
    const CGFloat rows = y + 42 + (_permission.hidden ? 26 : 14);
    CGFloat height = 0;
    std::vector<CGFloat> tops;
    for (size_t i = 0; i < list.size(); ++i) {
      EDScreenRow* row = _rows[list[i].id];
      const CGFloat h = [row heightForWidth:w];
      row.frame = NSMakeRect(kListSide - kOut, 4 + height, w + 2 * kOut, h);
      row.needsLayout = YES;
      _home[list[i].id] = 4 + height;
      if (const auto from = _from.find(list[i].id); from != _from.end()) _offset[list[i].id] = from->second - 4 - height;
      tops.push_back(height + (row.ready ? kGap : 0));
      height += h;
    }
    // Everything above 添加屏幕 is the list's; only it scrolls.
    const CGFloat room = kBottom - 46 - 23 - rows;
    CGFloat visible = std::min(height, room);
    if (height > room) {
      // It ends inside a row, through its name and buttons, so that one sees there is more.
      for (const CGFloat t : tops)
        if (t > 0 && t + kPeek <= room) visible = t + kPeek;
    }
    [_list place:NSMakeRect(x, rows, w, visible) contentHeight:height];
    if (height > visible) [_list flashScrollers];  // there is more than what is seen
    _add.frame = NSMakeRect(x, rows + visible + 23, w, 46);
    _arrange.frame = NSMakeRect(157, 423, 152, 38);
  }
  _from.clear();
}

// ---------------------------------------------------------- what moves
- (void)slideRows {
  if (_slide < 0) return;
  const CGFloat left = 1 - ed::host::slideProgress(_slide);
  for (const int id : _shown) {
    EDScreenRow* row = _rows[id];
    if (!row) continue;
    const auto offset = _offset.find(id);
    [row setFrameOrigin:NSMakePoint(row.frame.origin.x,
                                    _home[id] + (offset == _offset.end() ? 0 : offset->second * left))];
  }
}

- (void)showRings {
  const auto at = [self](int id) {
    const auto it = _pings.find(id);
    return it == _pings.end() ? -1.0 : it->second;
  };
  for (auto& [id, row] : _rows) [row showRingAt:at(id)];
  showRing(_ping, _count == 1 ? at(_only) : -1.0);
}

- (void)endSlide {
  if (_slide < 0) return;
  _slide = ed::host::kSlideSeconds;
  [self slideRows];
  _slide = -1;
  _offset.clear();
  [self.window recalculateKeyViewLoop];
}

- (void)advance:(double)seconds {
  for (auto it = _pings.begin(); it != _pings.end();) {
    it->second += seconds;
    it = ed::host::pingAt(it->second) ? std::next(it) : _pings.erase(it);
  }
  [self showRings];
  if (_slide >= 0) {
    _slide += seconds;
    [self slideRows];
    if (_slide >= ed::host::kSlideSeconds) [self endSlide];
  }
  [self syncMotion];
}

- (BOOL)motionRunning {
  return _timer != nil;
}

// Starts or stops the timer: none is left when nothing moves.
- (void)syncMotion {
  const bool moving = _slide >= 0 || !_pings.empty();
  if (moving && ![self canAnimate]) {
    _pings.clear();
    [self showRings];
    [self endSlide];
  }
  // Under the code dialog it waits where it is; closing the dialog refreshes, which starts it again.
  if ((_slide < 0 && _pings.empty()) || _svc->vm->pairDialog().open) {
    [_timer invalidate];
    _timer = nil;
  } else if (!_timer) {
    _at = NSProcessInfo.processInfo.systemUptime;
    __weak EDScreensPage* weak = self;
    _timer = [NSTimer timerWithTimeInterval:1.0 / 60
                                    repeats:YES
                                      block:^(NSTimer* timer) {
                                        if (EDScreensPage* me = weak)
                                          [me tick];
                                        else
                                          [timer invalidate];
                                      }];
    [NSRunLoop.mainRunLoop addTimer:_timer forMode:NSRunLoopCommonModes];
  }
}

- (void)tick {
  // A window that was hidden or minimized since: nothing to move, only to put in place.
  if ([self canAnimate] && !_svc->vm->pairDialog().open) {
    const CFTimeInterval now = NSProcessInfo.processInfo.systemUptime;
    const double step = std::min(now - _at, kMaxStep);
    _at = now;
    [self advance:step];
  } else {
    [self syncMotion];
  }
}
@end
