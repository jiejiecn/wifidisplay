// SPDX-License-Identifier: GPL-3.0-only
// 画面设置 of one screen; the projection screen on the left repeats the chosen size and frame rate.
#import "pages.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

using namespace ed::mac;
using ed::codec::EncoderKind;
using ed::host::GpuChoice;
using ed::host::ScreenInfo;
using ed::host::ScreenState;

namespace {

struct ResOption {
  int w, h;
  NSString* tag;
};
const ResOption kRes[] = {{1280, 720, @"高清"}, {1920, 1080, @"全高清"}, {2560, 1440, @"2K"}, {3840, 2160, @"4K"}};
const auto& kFps = ed::codec::kFrameRates;

// VideoToolbox picks the hardware itself: there are no vendor choices (section 3.4).
constexpr std::array<EncoderKind, 3> kEncoders{EncoderKind::Auto, EncoderKind::SystemHardware, EncoderKind::Software};
NSString* encoderText(EncoderKind k) {
  if (k == EncoderKind::SystemHardware) return @"系统硬件编码";
  if (k == EncoderKind::Software) return @"软件编码";
  return @"自动（推荐）";
}

constexpr CGFloat kX = 495, kW = 355, kLeft = 200, kGap = 12, kRight = kW - kLeft - kGap;
NSString* const kEncryptHelp = @"加密后更安全，会略微增加电脑负担";

EDLabel* fieldLabel(NSString* text) { return [EDLabel label:text font:uiFont(13) color:theme::sub()]; }

}  // namespace

@implementation EDSettingsPage {
  HostServices* _svc;
  EDLabel *_name, *_info, *_labRes, *_labFps, *_labSpeed, *_speed, *_labGpu, *_labEnc, *_encHelpText, *_encTitle,
      *_encHelp;
  EDDropdown *_res, *_fps, *_gpu, *_enc;
  EDSlider* _slider;
  EDToggle* _encrypt;
  EDButton *_apply, *_remove;
  std::vector<GpuChoice> _gpus;
  std::optional<ScreenInfo> _shown;  // stored settings last written into the controls
  ScreenInfo _written;               // what the controls said right after that
}

- (instancetype)initWithServices:(HostServices*)services {
  if (!(self = [super initWithServices:services])) return nil;
  _svc = services;
  [self addBackButton];
  _name = [EDLabel label:@"" font:uiFont(28, NSFontWeightBold) color:theme::ink()];
  _info = [EDLabel label:@"" font:uiFont(13) color:theme::sub()];
  _labRes = fieldLabel(@"分辨率");
  _labFps = fieldLabel(@"流畅度");
  _labSpeed = fieldLabel(@"占用网速");
  _speed = [EDLabel label:@"" font:digitFont(14) color:theme::accent()];
  _speed.align = NSTextAlignmentRight;
  _res = [EDDropdown dropdown:@"分辨率"];
  NSMutableArray* items = [NSMutableArray new];
  for (const auto& r : kRes) [items addObject:[NSString stringWithFormat:@"%d × %d（%@）", r.w, r.h, r.tag]];
  _res.items = items;
  _fps = [EDDropdown dropdown:@"流畅度"];
  items = [NSMutableArray new];
  for (int f : kFps) [items addObject:[NSString stringWithFormat:@"%d 帧/秒", f]];
  _fps.items = items;
  _slider = [EDSlider new];
  _labGpu = fieldLabel(@"使用显卡");
  _labEnc = fieldLabel(@"编码器");
  _gpu = [EDDropdown dropdown:@"使用显卡"];
  _enc = [EDDropdown dropdown:@"编码器"];
  items = [NSMutableArray new];
  for (EncoderKind k : kEncoders) [items addObject:encoderText(k)];
  _enc.items = items;
  _encHelpText = [EDLabel label:@"" font:uiFont(12) color:theme::sub()];
  _encTitle = [EDLabel label:@"视频加密" font:uiFont(14, NSFontWeightMedium) color:theme::ink()];
  _encHelp = [EDLabel label:kEncryptHelp font:uiFont(12) color:theme::sub()];
  _encrypt = [EDToggle toggle:@"视频加密"];
  _encrypt.accessibilityHelp = kEncryptHelp;
  _apply = [EDButton button:@"应用更改" style:EDButtonGo icon:Icon::None];
  _apply.hidden = YES;
  _remove = [EDButton button:@"删除" style:EDButtonDanger icon:Icon::None];
  _remove.hidden = YES;

  for (NSView* v in @[
         _name, _info, _labRes, _res, _labFps, _fps, _labSpeed, _speed, _slider, _labGpu, _gpu, _labEnc, _enc,
         _encHelpText, _encTitle, _encHelp, _encrypt, _apply, _remove
       ])
    [self addSubview:v];

  const CGFloat x2 = kX + kLeft + kGap;
  _name.frame = NSMakeRect(kX, 74, kW, 37);
  _info.frame = NSMakeRect(kX, 114, kW, 18);
  _labRes.frame = NSMakeRect(kX, 148, kLeft, 17);
  _labFps.frame = NSMakeRect(x2, 148, kRight, 17);
  _res.frame = NSMakeRect(kX, 170, kLeft, 36);
  _fps.frame = NSMakeRect(x2, 170, kRight, 36);
  _labSpeed.frame = NSMakeRect(kX, 220, 200, 17);
  _speed.frame = NSMakeRect(kX + 200, 220, kW - 200, 17);
  _slider.frame = NSMakeRect(kX, 241, kW, 30);
  _labGpu.frame = NSMakeRect(kX, 285, kLeft, 17);
  _labEnc.frame = NSMakeRect(x2, 285, kRight, 17);
  _gpu.frame = NSMakeRect(kX, 307, kLeft, 36);
  _enc.frame = NSMakeRect(x2, 307, kRight, 36);
  _encHelpText.frame = NSMakeRect(kX, 349, kW, 17);
  _encTitle.frame = NSMakeRect(kX, 382, kW - 50, 19);
  _encHelp.frame = NSMakeRect(kX, 402, kW - 50, 17);
  _encrypt.frame = NSMakeRect(kX + kW - 36, 391, 36, 20);
  _apply.frame = NSMakeRect(kX, 444, 180, 44);
  const CGFloat rw = _remove.preferredWidth + 12;
  _remove.frame = NSMakeRect(kX + kW - rw, 448, rw, 36);

  __weak EDSettingsPage* weak = self;
  _res.onChanged = _fps.onChanged = ^(NSInteger) {
    [weak controlsChanged];
  };
  _slider.onChanged = ^(double) {
    [weak controlsChanged];
  };
  _encrypt.onChanged = ^(BOOL) {
    [weak controlsChanged];
  };
  _gpu.onChanged = _enc.onChanged = ^(NSInteger) {
    [weak showEncoder:[weak selectedEncoder]];
    [weak controlsChanged];
  };
  _apply.onClicked = ^{
    [weak apply];
  };
  _remove.onClicked = ^{
    [weak removeScreen];
  };
  return self;
}

- (SceneKey)scene {
  return {Scene::Projected};
}

- (void)setScreenId:(int)screenId {
  if (_screenId != screenId) _shown.reset();
  _screenId = screenId;
}

- (std::optional<ScreenInfo>)screen {
  for (const auto& s : _svc->vm->screens())
    if (s.id == _screenId) return s;
  return std::nullopt;
}

- (BOOL)hasScreen {
  return [self screen].has_value();
}

- (void)discard {
  _shown.reset();
  _apply.hidden = YES;
}

- (void)setPendingMbps:(double)mbps {
  [_slider userSetValue:mbps];
}

- (void)removeScreen {
  _svc->vm->remove(_screenId);
  _svc->changed();  // goes home when the screen is gone
}

- (void)refresh {
  const auto s = [self screen];
  if (!s) return;
  _name.text = ns(s->name);
  _info.text = ns(s->typeLabel.empty() ? s->subtitle : s->typeLabel + L" · " + s->subtitle);
  _remove.hidden = !s->removable;
  _remove.accessibilityLabel = [NSString stringWithFormat:@"删除“%@”", _name.text];
  [self syncSettings:*s];
  [self controlsChanged];
}

// What the controls say now, on top of the stored values.
- (ScreenInfo)controls {
  ScreenInfo s = *_shown;
  const auto& r = kRes[static_cast<size_t>(_res.selected)];
  s.width = r.w;
  s.height = r.h;
  s.fps = kFps[static_cast<size_t>(_fps.selected)];
  s.mbps = static_cast<float>(_slider.value);
  if (_gpu.items.count) s.advanced.gpu = ws(_gpu.items[static_cast<NSUInteger>(_gpu.selected)]);
  s.advanced.encoder = [self selectedEncoder];
  s.advanced.encrypt = _encrypt.on;
  return s;
}

// Shows 应用更改 while the controls differ from what was last written into them.
- (void)controlsChanged {
  if (_shown) _apply.hidden = !ed::host::settingsDiffer(_written, [self controls]);
  _speed.text = _slider.valueText;
  self.needsDisplay = YES;  // the projection screen
}

// Writes the stored settings into the controls, but only when they changed: a status update must not
// throw away a choice that has not been applied yet.
- (void)syncSettings:(const ScreenInfo&)s {
  const auto gpus = _svc->vm->gpuChoices();
  bool gpusChanged = gpus.size() != _gpus.size();
  for (size_t i = 0; !gpusChanged && i < gpus.size(); ++i)
    gpusChanged = gpus[i].name != _gpus[i].name || gpus[i].vendor != _gpus[i].vendor;
  if (!gpusChanged && _shown && !ed::host::settingsDiffer(*_shown, s)) return;
  _shown = s;
  if (gpusChanged) {
    _gpus = gpus;
    NSMutableArray* items = [NSMutableArray new];
    for (const auto& g : _gpus) [items addObject:ns(g.name)];
    _gpu.items = items;
  }
  NSInteger ri = 1;
  for (size_t i = 0; i < std::size(kRes); ++i)
    if (kRes[i].w == s.width && kRes[i].h == s.height) ri = static_cast<NSInteger>(i);
  _res.selected = ri;
  NSInteger fi = 1;
  for (size_t i = 0; i < std::size(kFps); ++i)
    if (kFps[i] == s.fps) fi = static_cast<NSInteger>(i);
  _fps.selected = fi;
  _slider.value = s.mbps;
  _gpu.selected = 0;
  for (NSUInteger i = 0; i < _gpu.items.count; ++i)
    if (ws(_gpu.items[i]) == s.advanced.gpu) _gpu.selected = static_cast<NSInteger>(i);
  [self showEncoder:s.advanced.encoder];
  _encrypt.on = s.advanced.encrypt;
  _written = [self controls];
}

- (EncoderKind)selectedEncoder {
  const auto i = static_cast<size_t>(_enc.selected);
  return i < kEncoders.size() ? kEncoders[i] : EncoderKind::Auto;
}

// An unavailable choice becomes 自动.
- (void)showEncoder:(EncoderKind)wanted {
  const auto it = std::find(kEncoders.begin(), kEncoders.end(), wanted);
  _enc.selected = it == kEncoders.end() ? 0 : it - kEncoders.begin();
  const bool software = wanted == EncoderKind::Software;
  _gpu.enabled = !software;
  _encHelpText.text = software ? @"兼容性最好，但会增加电脑负担" : @"推荐用自动，画面更流畅";
}

// Stores what the controls say and shows what the view model kept of it.
- (void)apply {
  if (!_shown) return;
  // Onto the entry as it is now: _shown may hold an older state and texts.
  if (const auto s = [self screen]) _svc->vm->updateScreen(ed::host::withSettings(*s, [self controls]));
  _shown.reset();
  _svc->changed();
}

- (void)drawRect:(NSRect)dirty {
  NSAffineTransform* skew = [NSAffineTransform transform];
  skew.transformStruct = {1, kProjectedSkew, 0, 1, kProjectedX, kProjectedY};
  [skew concat];
  const auto& r = kRes[static_cast<size_t>(std::max<NSInteger>(0, _res.selected))];
  drawLine([NSString stringWithFormat:@"%d × %d", r.w, r.h], NSMakeRect(-125, -34, 250, 40), digitFont(32),
           theme::ink(), NSTextAlignmentCenter);
  drawLine([NSString stringWithFormat:@"%d 帧/秒", kFps[static_cast<size_t>(std::max<NSInteger>(0, _fps.selected))]],
           NSMakeRect(-125, 12, 250, 22), uiFont(16, NSFontWeightMedium), rgb(0xd8fff8), NSTextAlignmentCenter);
}
@end
