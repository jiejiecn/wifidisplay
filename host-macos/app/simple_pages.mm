// SPDX-License-Identifier: GPL-3.0-only
// The page base and the plain pages: 屏幕位置 and 关于.
#import "pages.h"

#include <algorithm>
#include <cmath>

using namespace ed::mac;
using ed::host::IHostViewModel;
using ed::host::MonitorBox;
using ed::host::ScreenState;

@implementation EDPage {
  ed::mac::HostServices* _services;
  EDButton* _back;
}
- (instancetype)initWithServices:(HostServices*)services {
  if (!(self = [super initWithFrame:NSMakeRect(0, 0, kWindowWidth, kWindowHeight)])) return nil;
  _services = services;
  return self;
}
- (void)addBackButton {
  _back = [EDButton button:@"返回" style:EDButtonText icon:Icon::Left];
  _back.iconSize = 19;
  _back.fontSize = 15;
  _back.frame = NSMakeRect(44, 79, _back.preferredWidth, 38);
  __weak EDPage* weak = self;
  _back.onClicked = ^{
    [weak goHome];
  };
  [self addSubview:_back];
}
- (void)goHome {
  _services->navigate(PageId::Screens);
}
- (void)refresh {
}
- (void)appear {
}
- (SceneKey)scene {
  return {};
}
@end

// ------------------------------------------------------------- LayoutMap
struct MapBox {
  NSString* name;
  NSString* res;
  CGFloat x, y, w, h;
  BOOL extended;  // otherwise one of the computer's own
  Icon icon;
};

@interface EDLayoutMap : EDView {
 @public
  std::vector<MapBox> boxes;  // in desktop coordinates
}
@end

@implementation EDLayoutMap
- (void)drawMonitor:(const MapBox&)m in:(NSRect)r {
  const CGFloat radius = std::min<CGFloat>(14, r.size.height / 6);
  NSColor* edge = m.extended ? rgb(0x76f8df) : rgb(0x939aff);
  NSColor* ink = m.extended ? rgb(0x7cffe3) : rgb(0xbbbaff);
  [NSGraphicsContext saveGraphicsState];
  if (m.extended) {
    NSShadow* glow = [NSShadow new];
    glow.shadowColor = rgb(0x73fdec, 0.11);
    glow.shadowBlurRadius = 21;
    [glow set];
  }
  fillRounded(r, radius, rgb(0x0c182b));
  [NSGraphicsContext restoreGraphicsState];
  NSGradient* face = m.extended ? [[NSGradient alloc] initWithStartingColor:rgb(0x71f8e7, 0.29)
                                                                endingColor:rgb(0x1678a3, 0.17)]
                                : [[NSGradient alloc] initWithStartingColor:rgb(0x8680ff, 0.31)
                                                                endingColor:rgb(0x364b9f, 0.14)];
  [face drawInBezierPath:roundedPath(r, radius) angle:45];
  strokeRounded(r, radius, edge, 1.5);
  const CGFloat w = r.size.width - 8;
  const bool icon = r.size.height >= 84 && w >= 60, res = r.size.height >= 40;
  const CGFloat height = (icon ? 40 : 0) + 18 + (res ? 16 : 0);
  CGFloat y = std::round(NSMidY(r) - height / 2);
  if (icon) {
    drawIcon(m.icon, NSMakePoint(NSMidX(r) - 17, y), 34, ink, 1.3);
    y += 40;
  }
  drawLine(m.name, NSMakeRect(r.origin.x + 4, y, w, 18), uiFont(13, NSFontWeightSemibold), theme::ink(),
           NSTextAlignmentCenter);
  if (res) drawLine(m.res, NSMakeRect(r.origin.x + 4, y + 18, w, 16), uiFont(11), ink, NSTextAlignmentCenter);
}

- (void)drawRect:(NSRect)dirty {
  const NSRect b = self.bounds;
  fillRounded(b, 26, rgb(0x0c182b));
  [NSGraphicsContext saveGraphicsState];
  [roundedPath(b, 26) addClip];
  // radial-gradient(ellipse at bottom, ...)
  [NSGraphicsContext saveGraphicsState];
  NSAffineTransform* t = [NSAffineTransform transform];
  [t translateXBy:NSMidX(b) yBy:b.size.height];
  [t scaleXBy:b.size.width * 0.7071 yBy:b.size.height * 1.4142];
  [t concat];
  NSGradient* glow = [[NSGradient alloc] initWithColorsAndLocations:rgb(0x163758, 0.5), 0.0, rgb(0x163758, 0), 0.78,
                                                                    rgb(0x163758, 0), 1.0, nil];
  [glow drawFromCenter:NSZeroPoint radius:0 toCenter:NSZeroPoint radius:1 options:0];
  [NSGraphicsContext restoreGraphicsState];
  for (CGFloat y = 7.5; y < b.size.height; y += 15)
    for (CGFloat x = 7.5; x < b.size.width; x += 15) fillCircle(NSMakePoint(x, y), 0.85, rgb(0xabdcff, 0.13));
  [NSGraphicsContext restoreGraphicsState];
  strokeRounded(b, 26, theme::line());
  if (boxes.empty()) return;

  CGFloat x1 = boxes[0].x, y1 = boxes[0].y, x2 = x1, y2 = y1;
  for (const MapBox& m : boxes) {
    x1 = std::min(x1, m.x);
    y1 = std::min(y1, m.y);
    x2 = std::max(x2, m.x + m.w);
    y2 = std::max(y2, m.y + m.h);
  }
  const CGFloat wide = std::max<CGFloat>(x2 - x1, 1), high = std::max<CGFloat>(y2 - y1, 1);
  const CGFloat s = std::min((b.size.width - 80) / wide, (b.size.height - 48) / high);
  const CGFloat x0 = NSMidX(b) - wide * s / 2, y0 = NSMidY(b) - high * s / 2;
  for (const MapBox& m : boxes)
    [self drawMonitor:m in:NSInsetRect(NSMakeRect(x0 + (m.x - x1) * s, y0 + (m.y - y1) * s, m.w * s, m.h * s), 4, 4)];
}

- (BOOL)isAccessibilityElement {
  return YES;
}
- (NSAccessibilityRole)accessibilityRole {
  return NSAccessibilityImageRole;
}
- (NSString*)accessibilityLabel {
  NSMutableArray<NSString*>* names = [NSMutableArray new];
  for (const MapBox& m : boxes) [names addObject:[NSString stringWithFormat:@"%@ %@", m.name, m.res]];
  return [@"屏幕摆放示意：" stringByAppendingString:[names componentsJoinedByString:@"，"]];
}
@end

// ------------------------------------------------------------ 屏幕位置
@implementation EDArrangePage {
  HostServices* _svc;
  EDLabel *_title, *_subtitle;
  EDLayoutMap* _map;
  EDButton* _open;
}

- (instancetype)initWithServices:(HostServices*)services {
  if (!(self = [super initWithServices:services])) return nil;
  _svc = services;
  [self addBackButton];
  _title = [EDLabel label:@"屏幕位置" font:uiFont(32, NSFontWeightBold) color:theme::ink()];
  _subtitle = [EDLabel label:@"" font:uiFont(16) color:theme::sub()];
  _title.align = _subtitle.align = NSTextAlignmentCenter;
  _map = [EDLayoutMap new];
  _open = [EDButton button:@"打开显示器设置" style:EDButtonGo icon:Icon::None];
  _open.onClicked = ^{
    [NSWorkspace.sharedWorkspace
        openURL:[NSURL URLWithString:@"x-apple.systempreferences:com.apple.Displays-Settings.extension"]];
  };
  for (NSView* v in @[ _title, _subtitle, _map, _open ]) [self addSubview:v];
  _title.frame = NSMakeRect(160, 90, kWindowWidth - 320, 42);
  _subtitle.frame = NSMakeRect(60, 142, kWindowWidth - 120, 28);
  _map.frame = NSMakeRect(92, 196, 712, 225);
  const CGFloat w = std::max<CGFloat>(220, _open.preferredWidth);
  _open.frame = NSMakeRect(std::round((kWindowWidth - w) / 2), 447, w, 44);
  [self refresh];
  return self;
}

- (void)refresh {
  const IHostViewModel& vm = *_svc->vm;
  const auto card = vm.driverCard();
  _subtitle.text = !card.visible || card.screensWork ? @"在「系统设置 › 显示器」里拖动调整"
                   : card.button.empty() ? @"这个系统版本不支持扩展屏，连接的屏幕会显示主屏画面。"
                                         : @"允许录制屏幕后，才能把画面送到屏幕上。";

  const auto list = vm.screens();
  const auto res = [](int w, int h) { return [NSString stringWithFormat:@"%d × %d", w, h]; };
  _map->boxes.clear();
  for (const MonitorBox& m : vm.monitors()) {
    const bool extended = m.kind == MonitorBox::Kind::Virtual1 || m.kind == MonitorBox::Kind::Virtual2;
    _map->boxes.push_back({ns(m.name), ns(m.res), CGFloat(m.x), CGFloat(m.y), CGFloat(m.w), CGFloat(m.h), extended,
                           m.kind == MonitorBox::Kind::Primary ? Icon::Laptop : Icon::Tv});
  }
  if (_map->boxes.empty()) {
    // Until the monitors are known: the primary screen, with what is connected beside it.
    const auto primary = vm.primaryScreen();
    const CGFloat pw = primary.width, ph = primary.height;
    _map->boxes.push_back({@"主屏幕", res(primary.width, primary.height), 0, 0, pw, ph, NO, Icon::Laptop});
    CGFloat right = pw, left = 0;
    for (const auto& s : list) {
      if (s.state != ScreenState::Connected) continue;
      const bool first = right == pw;
      if (first)
        right += s.width;
      else
        left -= s.width;
      _map->boxes.push_back({ns(s.name), res(s.width, s.height), first ? pw : left, 0, CGFloat(s.width),
                             CGFloat(s.height), YES, deviceIcon(s.typeLabel)});
    }
  }
  _map.needsDisplay = YES;
}
@end

// ----------------------------------------------------------------- 关于
namespace {
NSString* const kAbout =
    @"通过局域网，把另一台设备变成这台电脑的扩展屏，像普通显示器一样使用。只传画面，不传声音，也不控制这台电脑。";
NSString* const kAutostartHelp = @"登录 macOS 后自动打开，留在菜单栏里";
constexpr CGFloat kX = 495, kW = 355;
}  // namespace

@interface EDAboutIcon : EDView
@end
@implementation EDAboutIcon
- (void)drawRect:(NSRect)dirty {
  [[NSBundle.mainBundle imageForResource:@"AppIcon"] drawInRect:self.bounds
                                                       fromRect:NSZeroRect
                                                      operation:NSCompositingOperationSourceOver
                                                       fraction:1
                                                 respectFlipped:YES
                                                          hints:@{NSImageHintInterpolation : @(NSImageInterpolationHigh)}];
}
@end

@interface EDBox : EDView
@end
@implementation EDBox
- (void)drawRect:(NSRect)dirty {
  fillRounded(self.bounds, 18, theme::soft());
  strokeRounded(self.bounds, 18, theme::line());
}
@end

@implementation EDAboutPage {
  HostServices* _svc;
  EDToggle* _toggle;
}

- (instancetype)initWithServices:(HostServices*)services {
  if (!(self = [super initWithServices:services])) return nil;
  _svc = services;
  [self addBackButton];
  EDAboutIcon* icon = [EDAboutIcon new];
  EDLabel* title = [EDLabel label:@"无线扩展屏" font:uiFont(32, NSFontWeightBold) color:theme::ink()];
  EDLabel* version =
      [EDLabel label:[@"电脑端 · 版本 " stringByAppendingString:ns(services->vm->appVersion())]
                font:uiFont(14)
               color:theme::sub()];
  EDLabel* about = [EDLabel label:kAbout font:uiFont(14) color:theme::sub()];
  about.wrap = YES;
  about.lineHeight = 24;
  EDLabel* licence = [EDLabel label:@"本软件以 GPL-3.0 许可证开源" font:uiFont(13) color:theme::hint()];
  EDBox* box = [EDBox new];
  EDLabel* start = [EDLabel label:@"开机自动启动" font:uiFont(15, NSFontWeightMedium) color:theme::ink()];
  EDLabel* help = [EDLabel label:kAutostartHelp font:uiFont(12) color:theme::sub()];
  _toggle = [EDToggle toggle:@"开机自动启动"];
  _toggle.accessibilityHelp = kAutostartHelp;
  __weak EDAboutPage* weak = self;
  _toggle.onChanged = ^(BOOL on) {
    [weak setAutostart:on];
  };
  for (NSView* v in @[ icon, title, version, about, licence, box ]) [self addSubview:v];
  for (NSView* v in @[ start, help, _toggle ]) [box addSubview:v];

  icon.frame = NSMakeRect(kX, 92, 64, 64);
  title.frame = NSMakeRect(kX, 170, kW, 42);
  version.frame = NSMakeRect(kX, 216, kW, 20);
  about.frame = NSMakeRect(kX, 250, kW, [about heightForWidth:kW]);
  licence.frame = NSMakeRect(kX, NSMaxY(about.frame) + 14, kW, 18);
  box.frame = NSMakeRect(kX, NSMaxY(licence.frame) + 26, kW, 72);
  start.frame = NSMakeRect(18, 16, kW - 90, 20);
  help.frame = NSMakeRect(18, 40, kW - 90, 17);
  _toggle.frame = NSMakeRect(kW - 18 - 36, 26, 36, 20);
  [self refresh];
  return self;
}

- (void)setAutostart:(BOOL)on {
  _svc->vm->setAutostart(on);
  [self refresh];  // shows what the system took
}

- (void)refresh {
  _toggle.on = _svc->vm->autostart();
}

- (SceneKey)scene {
  return {Scene::HoloHome};
}
@end
