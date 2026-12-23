// SPDX-License-Identifier: GPL-3.0-only
// The first page: no screen, one screen, or the list of them, with the permission card on top.
#import "pages.h"

#include <algorithm>
#include <cmath>
#include <map>

using namespace ed::mac;
using ed::host::ScreenInfo;
using ed::host::ScreenState;

namespace {

// The right column: of one screen or none, and of the list.
constexpr CGFloat kStackX = 495, kStackW = 355, kListX = 498, kListW = 337;
constexpr CGFloat kStackMiddle = 285.5, kBottom = 540, kRowH = 88;
constexpr CGFloat kPeek = 46;  // of the row the list is cut at

NSString* stateText(ScreenState state) {
  switch (state) {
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
  button.style = s.state == ScreenState::Disconnected ? EDButtonGo : EDButtonQuiet;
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
// One screen of the list: icon, name, state, the line under it, 画面设置 and connect.
@interface EDScreenRow : EDView
- (instancetype)initWithServices:(HostServices*)services screen:(int)screenId;
- (void)show:(const ScreenInfo&)s first:(BOOL)first;
- (CGFloat)heightForWidth:(CGFloat)width;
@end

@implementation EDScreenRow {
  HostServices* _svc;
  int _id;
  BOOL _first;
  Icon _icon;
  EDLabel *_name, *_note;
  EDStatus* _status;
  EDButton *_gear, *_connect;
}
- (instancetype)initWithServices:(HostServices*)services screen:(int)screenId {
  if (!(self = [super initWithFrame:NSZeroRect])) return nil;
  _svc = services;
  _id = screenId;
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
  for (NSView* v in @[ _name, _status, _note, _gear, _connect ]) [self addSubview:v];
  return self;
}
- (void)settings {
  _svc->openSettings(_id);
}
- (void)connectClicked {
  toggleConnection(_svc, _id);
}
- (void)show:(const ScreenInfo&)s first:(BOOL)first {
  _first = first;
  _icon = deviceIcon(s.typeLabel);
  _name.text = ns(s.name);
  _status.text = stateText(s.state);
  _status.lit = s.state == ScreenState::Connected;
  showNote(_note, s);
  showAction(_connect, s);
  _gear.accessibilityLabel = [NSString stringWithFormat:@"“%@”的画面设置", _name.text];
  self.needsLayout = YES;
  self.needsDisplay = YES;
}
- (CGFloat)heightForWidth:(CGFloat)width {
  return _note.hidden ? kRowH : 72 + noteHeight(_note, width - 45) + 12;
}
- (void)layout {
  [super layout];
  const CGFloat w = self.bounds.size.width, room = w - 45 - 80 - 8 - 36 - 10;
  _name.frame = NSMakeRect(45, 19, room, 25);
  _status.frame = NSMakeRect(40, 49, room + 5, 18);
  _note.frame = NSMakeRect(45, 72, w - 45, noteHeight(_note, w - 45));
  _gear.frame = NSMakeRect(w - 80 - 8 - 36, 26, 36, 36);
  _connect.frame = NSMakeRect(w - 80, 26, 80, 36);
}
- (void)drawRect:(NSRect)dirty {
  if (!_first) fillBox(NSMakeRect(0, 0, self.bounds.size.width, 1), rgb(0xb6ceff, 0x20 / 255.0));
  drawIcon(_icon, NSMakePoint(0, 30), 28, rgb(0xbdcadf), 1.65);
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
}

- (instancetype)initWithServices:(HostServices*)services {
  if (!(self = [super initWithServices:services])) return nil;
  _svc = services;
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
         _permission, _hello, _helloText, _addFirst, _kicker, _name, _status, _note, _adjust, _connect, _addOne,
         _settings, _title, _list, _add, _arrange
       ])
    [self addSubview:v];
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

- (void)refresh {
  const auto list = _svc->vm->screens();
  _count = static_cast<NSInteger>(list.size());
  [_permission refresh];
  const bool none = list.empty(), one = list.size() == 1, many = list.size() > 1;
  for (NSView* v in @[ _hello, _helloText, _addFirst ]) v.hidden = !none;
  for (NSView* v in @[ _kicker, _name, _status, _addOne, _settings ]) v.hidden = !one;
  for (NSView* v in @[ _title, _list, _add, _arrange ]) v.hidden = !many;
  _note.hidden = _adjust.hidden = _connect.hidden = !one;

  // Rows of removed screens are only hidden: one of them may be handling the click that removed it.
  for (auto& [id, row] : _rows) row.hidden = YES;
  if (one) {
    const ScreenInfo& s = list.front();
    _only = s.id;
    _kicker.icon = deviceIcon(s.typeLabel);
    _kicker.needsDisplay = YES;
    _name.text = ns(s.name);
    _status.text = stateText(s.state);
    _status.lit = s.state == ScreenState::Connected;
    showNote(_note, s);
    showAction(_connect, s);
    _adjust.hidden = s.state != ScreenState::Connected;
    _adjust.accessibilityLabel = @"调整位置";
    _settings.accessibilityLabel = @"画面设置";
  }
  if (many) {
    BOOL first = YES;
    for (const auto& s : list) {
      EDScreenRow* __strong& row = _rows[s.id];
      if (!row) {
        row = [[EDScreenRow alloc] initWithServices:_svc screen:s.id];
        [_list.canvas addSubview:row];
      }
      row.hidden = NO;
      [row show:s first:first];
      first = NO;
    }
  }
  [self place:list];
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
    _note.frame = NSMakeRect(x, y + 126, w, note);
    y += 151 + noteRoom;
    CGFloat bx = x;
    if (!_adjust.hidden) {
      _adjust.frame = NSMakeRect(bx, y, _adjust.preferredWidth, 44);
      bx = NSMaxX(_adjust.frame) + 12;
    }
    const CGFloat cw = std::max<CGFloat>(_connect.style == EDButtonGo ? 132 : 78, _connect.preferredWidth - 10);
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
      row.frame = NSMakeRect(4, 4 + height, w, h);
      tops.push_back(height);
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
}
@end
