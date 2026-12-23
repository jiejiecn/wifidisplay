// SPDX-License-Identifier: GPL-3.0-only
// 选择屏幕: the radar, a card per nearby screen, and the address for those that are not found.
#import "pages.h"

#include <algorithm>
#include <cmath>
#include <string>

using namespace ed::mac;
using ed::host::IHostViewModel;
using ed::host::NearbyScreen;

namespace {
constexpr CGFloat kX = 495, kW = 355, kCardH = 77, kCardGap = 12;
constexpr CGFloat kTop = 70, kBottom = 540, kMiddle = 285.5;
NSString* const kLookHint = @"请确认两台设备连着同一个网络，并都已打开无线扩展屏。";
}  // namespace

// .choice: the whole card is the button.
@interface EDChoice : EDControl
@property(nonatomic) BOOL first;  // the first one that can be chosen
- (instancetype)initWithViewModel:(IHostViewModel*)vm;
- (void)show:(const NearbyScreen&)n;
@end

@implementation EDChoice {
  IHostViewModel* _vm;
  std::wstring _id;
  NSString *_name, *_status;
}
- (instancetype)initWithViewModel:(IHostViewModel*)vm {
  if (!(self = [super initWithFrame:NSZeroRect])) return nil;
  _vm = vm;
  self.corner = 18;
  __weak EDChoice* weak = self;
  self.onClicked = ^{
    [weak activate];
  };
  return self;
}
- (void)activate {
  const std::wstring id = _id;  // the card may show another one by the time the call returns
  _vm->activateNearby(id);
}
- (void)show:(const NearbyScreen&)n {
  _id = n.id;
  _name = ns(n.name);
  _status = ns(n.status);
  self.enabled = !n.action.empty();
  self.accessibilityLabel = n.action.empty()
                                ? [NSString stringWithFormat:@"%@，%@", _name, _status]
                                : [NSString stringWithFormat:@"%@“%@”", ns(n.action), _name];
  self.accessibilityHelp = _status;
  self.needsDisplay = YES;
}
- (void)setFirst:(BOOL)first {
  _first = first;
  self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)dirty {
  const NSRect b = self.bounds;
  const BOOL can = self.enabled, lively = self.hovered || self.highlighted;
  NSBezierPath* path = roundedPath(b, 18);
  NSGradient* face =
      self.first ? [[NSGradient alloc] initWithStartingColor:rgb(0x184349, 0x8c / 255.0)
                                                 endingColor:rgb(0x172b3a, 0x66 / 255.0)]
                 : [[NSGradient alloc] initWithStartingColor:rgb(0x1c2d43, can ? 0xaa / 255.0 : 0.3)
                                                 endingColor:rgb(0x172039, can ? 0x77 / 255.0 : 0.2)];
  [face drawInBezierPath:path angle:20];
  if (lively) fillRounded(b, 18, rgb(0xffffff, self.highlighted ? 0.12 : 0.06));
  strokeRounded(b, 18,
                self.first ? rgb(0x86ffed, lively ? 0.75 : 0x63 / 255.0)
                           : rgb(0xcadbff, lively ? 0.45 : can ? 0x26 / 255.0 : 0.08));
  NSColor* icon = !can ? theme::idle() : self.first ? theme::lit() : rgb(0xafbfff);
  drawIcon(Icon::Tv, NSMakePoint(21, NSMidY(b) - 13), 26, icon);
  const CGFloat room = b.size.width - 64 - (can ? 52 : 20);
  drawLine(_name, NSMakeRect(64, 15, room, 26), uiFont(18, NSFontWeightBold), can ? theme::ink() : theme::idle());
  drawLine(_status, NSMakeRect(64, 45, room, 18), uiFont(13), can ? theme::sub() : theme::idle());
  if (can) drawIcon(Icon::Right, NSMakePoint(b.size.width - 42, NSMidY(b) - 10.5), 21, rgb(0xb5c3d9));
}
@end

@implementation EDConnectPage {
  HostServices* _svc;
  EDLabel *_title, *_sub, *_searching, *_hint, *_notice, *_result;
  EDList* _list;
  std::vector<EDChoice*> _cards;
  size_t _shown;
  EDButton *_help, *_button;
  EDField* _field;
  BOOL _expanded;
}

- (instancetype)initWithServices:(HostServices*)services {
  if (!(self = [super initWithServices:services])) return nil;
  _svc = services;
  [self addBackButton];
  _title = [EDLabel label:@"选择屏幕" font:uiFont(32, NSFontWeightBold) color:theme::ink()];
  _sub = [EDLabel label:@"想把画面放在哪块屏幕上？" font:uiFont(16) color:theme::sub()];
  _searching = [EDLabel label:@"正在查找附近的屏幕…" font:uiFont(16, NSFontWeightSemibold) color:theme::ink()];
  _hint = [EDLabel label:kLookHint font:uiFont(14) color:theme::sub()];
  _notice = [EDLabel label:@"" font:uiFont(14) color:theme::warn()];
  _result = [EDLabel label:@"" font:uiFont(13) color:theme::sub()];
  for (EDLabel* l in @[ _hint, _notice, _result ]) {
    l.wrap = YES;
    l.lineHeight = 21;
  }
  _list = [EDList new];
  _help = [EDButton button:@"找不到屏幕？" style:EDButtonText icon:Icon::Help];
  _help.textColor = theme::hint();
  _field = [EDField field:@"地址，如 192.168.1.20" accessibleName:@"屏幕的地址"];
  _button = [EDButton button:@"连接" style:EDButtonGo icon:Icon::None];
  _button.fontSize = 15;
  __weak EDConnectPage* weak = self;
  _help.onClicked = ^{
    [weak expandAddress];
  };
  _button.onClicked = ^{
    [weak buttonClicked];
  };
  _field.onSubmit = ^{
    [weak submit];
  };
  _field.onCancel = ^{
    services->navigate(PageId::Screens);
  };
  for (NSView* v in @[ _title, _sub, _searching, _hint, _list, _notice, _help, _field, _button, _result ])
    [self addSubview:v];
  [self refresh];
  return self;
}

- (void)appear {
  _expanded = NO;
  [self refresh];
}

- (void)expandAddress {
  _expanded = YES;
  [self refresh];
  [self.window makeFirstResponder:_field.field];
}

- (void)buttonClicked {
  if (_svc->vm->connectStatus().busy) {
    _svc->vm->cancelConnect();
    _svc->changed();
  } else {
    [self submit];
  }
}

- (void)submit {
  if (_svc->vm->connectStatus().busy) return;
  _svc->vm->connectAddress(ws(_field.field.stringValue));
  _svc->changed();
}

- (SceneKey)scene {
  return {Scene::Radar, static_cast<int>(std::min<size_t>(_shown, 4))};
}

- (void)refresh {
  // Cards are only hidden, never destroyed: one of them may be handling the click that changed the list.
  const auto list = _svc->vm->nearby();
  while (_cards.size() < list.size()) {
    EDChoice* card = [[EDChoice alloc] initWithViewModel:_svc->vm];
    _cards.push_back(card);
    [_list.canvas addSubview:card];
  }
  bool first = true;
  for (size_t i = 0; i < _cards.size(); ++i) {
    _cards[i].hidden = i >= list.size();
    if (i >= list.size()) continue;
    [_cards[i] show:list[i]];
    _cards[i].first = first && !list[i].action.empty();
    if (!list[i].action.empty()) first = false;
  }
  _shown = list.size();
  _list.hidden = list.empty();
  _searching.hidden = _hint.hidden = !list.empty();
  _notice.text = ns(_svc->vm->nearbyMessage());
  _notice.hidden = _notice.text.length == 0;

  const auto status = _svc->vm->connectStatus();
  if (status.busy || !status.message.empty()) _expanded = YES;
  _help.hidden = _expanded;
  _field.hidden = _button.hidden = !_expanded;
  _button.title = status.busy ? @"取消" : @"连接";
  _button.style = status.busy ? EDButtonQuiet : EDButtonGo;
  _result.text = ns(status.message);
  _result.color = status.failed ? theme::warn() : theme::sub();
  _result.hidden = !_expanded || status.message.empty();
  [self place];
}

- (void)place {
  const CGFloat noticeH = _notice.hidden ? 0 : std::min<CGFloat>([_notice heightForWidth:kW], 42) + 10;
  const CGFloat resultH = _result.hidden ? 0 : std::min<CGFloat>([_result heightForWidth:kW], 42) + 8;
  const CGFloat footH = _expanded ? 44 + resultH : 34;
  const CGFloat fixed = 43 + 42 + 25 + noticeH + 13 + footH;
  const CGFloat wanted = _shown ? _shown * (kCardH + kCardGap) - kCardGap : 84;
  const CGFloat listH = _shown ? std::min(wanted, kBottom - kTop - fixed) : wanted;
  CGFloat y = std::round(std::max(kTop, std::min(kMiddle - (fixed + listH) / 2, kBottom - fixed - listH)));
  _title.frame = NSMakeRect(kX, y, kW, 43);
  _sub.frame = NSMakeRect(kX, y + 56, kW, 29);
  y += 43 + 42 + 25;
  _searching.frame = NSMakeRect(kX, y, kW, 24);
  _hint.frame = NSMakeRect(kX, y + 34, kW, 44);
  if (_shown) {
    for (size_t i = 0; i < _shown; ++i)
      _cards[i].frame = NSMakeRect(4, 4 + i * (kCardH + kCardGap), kW, kCardH);
    [_list place:NSMakeRect(kX, y, kW, listH) contentHeight:wanted];
  }
  y += listH;
  if (!_notice.hidden) _notice.frame = NSMakeRect(kX, y + 10, kW, noticeH - 10);
  y += noticeH + 13;
  _help.frame = NSMakeRect(kX - 6, y, _help.preferredWidth, 34);
  _field.frame = NSMakeRect(kX, y, kW - 100, 44);
  _button.frame = NSMakeRect(kX + kW - 90, y, 90, 44);
  _result.frame = NSMakeRect(kX, y + 52, kW, std::max<CGFloat>(0, resultH - 8));
}
@end
