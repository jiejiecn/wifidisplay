// SPDX-License-Identifier: GPL-3.0-only
#import "host_window.h"

#include <array>

#import "app_settings_dialog.h"
#import "pair_dialog.h"

using namespace ed::mac;
using ed::host::IHostViewModel;

namespace {
constexpr CGFloat kBar = 56, kButtonsX = 19, kButtonsStep = 20;
}  // namespace

// The star-orbit mark and the name, after the window's own three buttons.
@interface EDBrand : EDView
@end
@implementation EDBrand
- (void)drawRect:(NSRect)dirty {
  // The 32x28 mark scaled into 29x26.
  [NSGraphicsContext saveGraphicsState];
  NSAffineTransform* place = [NSAffineTransform transform];
  [place translateXBy:0 yBy:(self.bounds.size.height - 28 * 0.906) / 2];
  [place scaleBy:0.906];
  [place concat];
  fillRounded(NSMakeRect(1, 3, 22, 16), 4, rgb(0x8988ff));
  fillRounded(NSMakeRect(9, 9, 22, 16), 4, rgb(0x7cffe3));
  NSBezierPath* over = [NSBezierPath bezierPath];
  [over moveToPoint:NSMakePoint(9, 19)];
  [over lineToPoint:NSMakePoint(9, 13)];
  [over curveToPoint:NSMakePoint(13, 9) controlPoint1:NSMakePoint(9, 10.33) controlPoint2:NSMakePoint(10.33, 9)];
  [over lineToPoint:NSMakePoint(23, 9)];
  [over lineToPoint:NSMakePoint(23, 15)];
  [over curveToPoint:NSMakePoint(19, 19) controlPoint1:NSMakePoint(23, 17.67) controlPoint2:NSMakePoint(21.67, 19)];
  [over closePath];
  [rgb(0xffffff, 0.42) setFill];
  [over fill];
  [NSGraphicsContext restoreGraphicsState];
  drawLine(@"无线扩展屏", NSMakeRect(39, 0, self.bounds.size.width - 39, self.bounds.size.height),
           uiFont(15, NSFontWeightBold), theme::ink());
}
- (BOOL)isAccessibilityElement {
  return YES;
}
- (NSAccessibilityRole)accessibilityRole {
  return NSAccessibilityStaticTextRole;
}
- (id)accessibilityValue {
  return @"无线扩展屏";
}
@end

// The window's content: the current page's picture, which VoiceOver does not see.
@interface EDRootView : EDView {
 @public
  SceneKey scene;
}
@end
@implementation EDRootView
- (void)drawRect:(NSRect)dirty {
  fillBox(self.bounds, theme::window());
  drawScene(scene, NSZeroPoint);
}
// The dialogs are modal for VoiceOver too: while one is there, nothing else is in the tree.
- (NSArray*)accessibilityChildren {
  for (NSView* view in self.subviews)
    if ([view isKindOfClass:EDPairDialog.class] || [view isKindOfClass:EDAppSettingsDialog.class])
      return NSAccessibilityUnignoredChildren(@[ view ]);
  return super.accessibilityChildren;
}
@end

// Esc that nothing else wanted goes back.
@interface EDWindow : NSWindow
@property(nonatomic, copy) void (^onEscape)(void);
@property(nonatomic, copy) void (^onEvent)(NSEvent*);  // before it is dispatched
@end
@implementation EDWindow
- (void)sendEvent:(NSEvent*)event {
  if (self.onEvent) self.onEvent(event);
  [super sendEvent:event];
}
- (void)cancelOperation:(id)sender {
  if (self.onEscape) self.onEscape();
}
- (void)keyDown:(NSEvent*)event {
  if (event.keyCode == 53)
    [self cancelOperation:nil];
  else
    [super keyDown:event];
}
@end

@implementation EDHostWindow {
  IHostViewModel* _vm;
  HostServices _services;
  EDWindow* _host;
  EDRootView* _root;
  EDButton* _settingsButton;
  std::array<EDPage*, 4> _pages;
  EDPairDialog* _dialog;
  EDAppSettingsDialog* _appSettings;
  __weak NSView* _focusBefore;  // of the 设置 dialog
  BOOL _placingButtons;
}

- (instancetype)initWithViewModel:(IHostViewModel*)vm {
  if (!(self = [super init])) return nil;
  _vm = vm;
  _host = [[EDWindow alloc] initWithContentRect:NSMakeRect(0, 0, kWindowWidth, kWindowHeight)
                                      styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                NSWindowStyleMaskMiniaturizable |
                                                NSWindowStyleMaskFullSizeContentView
                                        backing:NSBackingStoreBuffered
                                          defer:YES];
  _window = _host;
  _window.title = @"无线扩展屏 · 电脑端";
  _window.titleVisibility = NSWindowTitleHidden;
  _window.titlebarAppearsTransparent = YES;
  _window.movableByWindowBackground = YES;
  _window.releasedWhenClosed = NO;
  _window.restorable = NO;
  _window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
  _window.backgroundColor = theme::window();
  _window.collectionBehavior = NSWindowCollectionBehaviorFullScreenNone;
  _window.tabbingMode = NSWindowTabbingModeDisallowed;
  _window.delegate = self;
  _window.autorecalculatesKeyViewLoop = YES;  // Tab follows what is on the page
  _root = [[EDRootView alloc] initWithFrame:NSMakeRect(0, 0, kWindowWidth, kWindowHeight)];
  _window.contentView = _root;
  [_window center];

  __weak EDHostWindow* weak = self;
  _services.vm = vm;
  _services.navigate = [weak](PageId page) { [weak showPage:page]; };
  _services.openSettings = [weak](int screenId) { [weak openSettings:screenId]; };
  _services.changed = [weak] { [weak modelChanged]; };
  _host.onEscape = ^{
    [weak goBack];
  };
  _host.onEvent = ^(NSEvent* event) {
    [weak noteEvent:event];
  };
  self.bringToFront = ^{
    [weak open];
  };

  _pages = {[[EDScreensPage alloc] initWithServices:&_services], [[EDArrangePage alloc] initWithServices:&_services],
            [[EDConnectPage alloc] initWithServices:&_services],
            [[EDSettingsPage alloc] initWithServices:&_services]};
  for (EDPage* page : _pages) {
    page.hidden = YES;
    [_root addSubview:page];
  }
  // The top bar lies over the pages.
  EDBrand* brand = [[EDBrand alloc] initWithFrame:NSMakeRect(90, 12, 160, 32)];
  _settingsButton = [EDButton button:@"设置" style:EDButtonQuiet icon:Icon::Sliders];
  _settingsButton.iconSize = 15;
  _settingsButton.fontSize = 13;
  _settingsButton.compact = YES;
  _settingsButton.frame = NSMakeRect(kWindowWidth - 46 - 82, 11, 82, 34);
  _settingsButton.onClicked = ^{
    [weak openAppSettings];
  };
  [_root addSubview:brand];
  [_root addSubview:_settingsButton];

  [self placeButtons];
  // AppKit puts the three buttons back to the usual title bar whenever it lays the window out.
  NSView* close = [_window standardWindowButton:NSWindowCloseButton];
  for (NSView* v in @[ close, close.superview.superview ]) {
    v.postsFrameChangedNotifications = YES;
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(placeButtons)
                                               name:NSViewFrameDidChangeNotification
                                             object:v];
  }

  [self modelChanged];
  [self showPage:PageId::Screens];
  return self;
}

- (void)dealloc {
  [NSNotificationCenter.defaultCenter removeObserver:self];
}

// The close, minimize and zoom buttons in the middle of the 56 point top bar.
- (void)placeButtons {
  NSButton* close = [_window standardWindowButton:NSWindowCloseButton];
  NSView* bar = close.superview.superview;
  if (!bar || _placingButtons) return;
  _placingButtons = YES;
  bar.frame = NSMakeRect(bar.frame.origin.x, NSHeight(bar.superview.frame) - kBar, bar.frame.size.width, kBar);
  close.superview.frame = bar.bounds;
  int i = 0;
  for (NSWindowButton kind : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton}) {
    NSButton* b = [_window standardWindowButton:kind];
    [b setFrameOrigin:NSMakePoint(kButtonsX + kButtonsStep * i++, std::round((kBar - b.frame.size.height) / 2))];
  }
  _placingButtons = NO;
}

static void redisplay(NSView* view) {
  view.needsDisplay = YES;
  for (NSView* child in view.subviews) redisplay(child);
}

- (EDSettingsPage*)settings {
  return static_cast<EDSettingsPage*>(_pages[static_cast<size_t>(PageId::Settings)]);
}

- (void)updateScene {
  _root->scene = [_pages[static_cast<size_t>(_page)] scene];
}

- (void)modelChanged {
  for (EDPage* page : _pages) [page refresh];
  // The screen whose settings are open was removed.
  if (_page == PageId::Settings && ![self settings].hasScreen) [self followPage:PageId::Screens];
  [self updateScene];
  [self syncDialog];
  [_appSettings refresh];
  redisplay(_root);
}

// Opens or closes the code dialog as the view model says.
- (void)syncDialog {
  const bool wanted = _vm->pairDialog().open;
  if (wanted && !_dialog) {
    [self closeAppSettings:NO];
    _dialog = [[EDPairDialog alloc]
        initWithViewModel:_vm
                    frame:NSMakeRect(0, kBar, _root.bounds.size.width, _root.bounds.size.height - kBar)];
    [_root addSubview:_dialog];
    _settingsButton.hidden = YES;
    [_window makeFirstResponder:_dialog];  // the keyboard works at once
    NSAccessibilityPostNotification(_window, NSAccessibilityLayoutChangedNotification);
  } else if (!wanted && _dialog) {
    [_dialog removeFromSuperview];
    _dialog = nil;
    _settingsButton.hidden = NO;
    [_window makeFirstResponder:nil];
    NSAccessibilityPostNotification(_window, NSAccessibilityLayoutChangedNotification);
  } else {
    [_dialog refresh];
  }
}

- (void)openSettings:(int)screenId {
  [self settings].screenId = screenId;
  [self showPage:PageId::Settings];
}

- (void)goBack {
  if (_appSettings)
    [_appSettings cancel];
  else if (!_dialog && _page != PageId::Screens)
    [self showPage:PageId::Screens];
}

- (void)openAppSettings {
  if (_appSettings || _dialog || _vm->pairDialog().open) return;
  id before = _window.firstResponder;
  // While a text is typed the responder is the window's editor, not the field.
  if ([before isKindOfClass:NSTextView.class] && static_cast<NSTextView*>(before).fieldEditor)
    before = static_cast<NSTextView*>(before).delegate;
  _focusBefore = [before isKindOfClass:NSView.class] ? static_cast<NSView*>(before) : nil;
  _appSettings = [[EDAppSettingsDialog alloc] initWithViewModel:_vm frame:_root.bounds];
  __weak EDHostWindow* weak = self;
  _appSettings.onClose = ^{
    [weak closeAppSettings:YES];
  };
  if (self.pointerLocation) _appSettings.pointerLocation = self.pointerLocation;  // before it looks
  [_root addSubview:_appSettings];  // over the top bar too
  [_window makeFirstResponder:_appSettings];
  NSAccessibilityPostNotification(_window, NSAccessibilityLayoutChangedNotification);
}

- (void)closeAppSettings:(BOOL)restoreFocus {
  if (!_appSettings) return;
  // Autoreleased: one of its own buttons may be at work.
  __autoreleasing EDAppSettingsDialog* closing = _appSettings;
  _appSettings = nil;
  [closing dismissTip];
  [closing removeFromSuperview];
  NSView* before = _focusBefore;
  _focusBefore = nil;
  const BOOL usable = before.window == _window && !before.hiddenOrHasHiddenAncestor &&
                      (![before isKindOfClass:NSControl.class] || static_cast<NSControl*>(before).enabled);
  [_window makeFirstResponder:restoreFocus && usable ? before : nil];
  NSAccessibilityPostNotification(_window, NSAccessibilityLayoutChangedNotification);
}

- (void)showLowLatencyTip {
  [_appSettings showTip];
}

- (void)noteEvent:(NSEvent*)event {
  if (event.type == NSEventTypeLeftMouseDown) [_appSettings mousePressed];
}

+ (NSMenuItem*)appSettingsMenuItem {
  return [[NSMenuItem alloc] initWithTitle:@"设置…" action:@selector(showAppSettings:) keyEquivalent:@","];
}

- (void)showAppSettings:(id)sender {
  if (_dialog || _vm->pairDialog().open) return;
  if ((!_window.visible || _window.miniaturized) && self.bringToFront) self.bringToFront();
  [self openAppSettings];
}

- (BOOL)validateMenuItem:(NSMenuItem*)item {
  return item.action != @selector(showAppSettings:) || (!_dialog && !_vm->pairDialog().open);
}

- (void)showPage:(PageId)page {
  [self closeAppSettings:NO];
  [self switchTo:page];
}

- (void)followPage:(PageId)page {
  if (page != _page) [self closeAppSettings:NO];
  [self switchTo:page];
}

// The page only; what becomes of the 设置 dialog is the caller's matter.
- (void)switchTo:(PageId)page {
  if (page == PageId::Settings && ![self settings].hasScreen) {
    const auto screens = _vm->screens();
    if (screens.empty())
      page = PageId::Screens;
    else
      [self settings].screenId = screens.front().id;
  }
  const bool changed = page != _page || _pages[static_cast<size_t>(page)].hidden;
  // Leaving the settings gives up what was not applied.
  if (_page == PageId::Settings && page != PageId::Settings) [[self settings] discard];
  _page = page;
  if (!_dialog && !_appSettings) [_window makeFirstResponder:nil];  // a hidden page keeps no focus
  for (size_t i = 0; i < _pages.size(); ++i) _pages[i].hidden = i != static_cast<size_t>(page);
  _vm->setConnectPageVisible(page == PageId::Connect);
  EDPage* shown = _pages[static_cast<size_t>(page)];
  if (changed)
    [shown appear];
  [shown refresh];
  [self updateScene];
  redisplay(_root);
  NSAccessibilityPostNotification(_window, NSAccessibilityLayoutChangedNotification);
}

- (void)expandAddress {
  [static_cast<EDConnectPage*>(_pages[static_cast<size_t>(PageId::Connect)]) expandAddress];
}

- (void)setPendingMbps:(double)mbps {
  [[self settings] setPendingMbps:mbps];
}

- (BOOL)windowShouldClose:(NSWindow*)sender {
  if (!self.hidesOnClose) {
    if (self.onClosed) self.onClosed();
    return NO;
  }
  [_appSettings dismissTip];
  [_window orderOut:nil];
  // Nobody looks at the 选择屏幕 page of a hidden window.
  _vm->setConnectPageVisible(false);
  [self screensPointerMoved];
  if (self.onHidden) self.onHidden();
  return NO;
}

- (void)windowDidBecomeKey:(NSNotification*)note {
  [self placeButtons];
}
- (void)windowDidResignKey:(NSNotification*)note {
  [_appSettings dismissTip];  // activating the window again does not bring it back
  [self placeButtons];
}
- (void)windowDidDeminiaturize:(NSNotification*)note {
  [self placeButtons];
}

- (void)open {
  [NSApp unhide:nil];
  if (_window.miniaturized) [_window deminiaturize:nil];
  [_window makeKeyAndOrderFront:nil];
  [self placeButtons];
  [NSApp activateIgnoringOtherApps:YES];
  if (_page == PageId::Connect) _vm->setConnectPageVisible(true);
  if (_dialog) [_window makeFirstResponder:_dialog];
  [self screensPointerMoved];
}

// A window hidden or shown again takes the new order of the screens at once.
- (void)screensPointerMoved {
  [static_cast<EDScreensPage*>(_pages[static_cast<size_t>(PageId::Screens)]) pointerMoved];
}

- (BOOL)renderToPng:(NSString*)path width:(int)width height:(int)height scale:(int)scale {
  const bool custom = width > 0 && height > 0;
  const NSSize size = custom ? NSMakeSize(width, height) : NSMakeSize(kWindowWidth, kWindowHeight);
  if (custom) [_window setContentSize:size];
  [_root layoutSubtreeIfNeeded];
  // `scale` pixels per point, whatever the screen's scale.
  NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                                                                  pixelsWide:static_cast<NSInteger>(size.width) * scale
                                                                  pixelsHigh:static_cast<NSInteger>(size.height) * scale
                                                               bitsPerSample:8
                                                             samplesPerPixel:4
                                                                    hasAlpha:YES
                                                                    isPlanar:NO
                                                              colorSpaceName:NSDeviceRGBColorSpace
                                                                 bytesPerRow:0
                                                                bitsPerPixel:0];
  rep = [rep bitmapImageRepByRetaggingWithColorSpace:NSColorSpace.sRGBColorSpace];
  rep.size = size;
  [_root cacheDisplayInRect:_root.bounds toBitmapImageRep:rep];
  NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
  return [png writeToFile:path atomically:YES];
}
@end
