// SPDX-License-Identifier: GPL-3.0-only
// The Host window with a recording mock view model, driven by synthetic events and accessibility actions.
// The window is never ordered front, nothing is read from or written to the user's clipboard or login items.
#import <AppKit/AppKit.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#import "app_settings_dialog.h"
#import "host_window.h"
#import "pair_dialog.h"
#include "mock_scene.h"

using ed::host::MockOptions;
using ed::host::SceneOptions;
using ed::host::SceneViewModel;
using ed::host::ScreenState;
using ed::host::ScreenInfo;
using ed::mac::PageId;
using ed::mac::ns;
using ed::mac::ws;

namespace {

class Recorder : public SceneViewModel {
 public:
  using SceneViewModel::SceneViewModel;

  std::vector<std::string> calls;
  std::vector<std::wstring> codes, addresses;
  std::vector<ScreenInfo> updates;
  std::vector<ScreenInfo>& saved() { return list_; }
  bool connectBusy = false;
  bool connectVisible = false;
  bool addressNeedsCode = false;
  bool silentAboutCodes = false;  // the dialog stays as it is after a code
  bool closeOnCode = false;       // the dialog is closed from inside submitCode
  std::optional<bool> offered;    // replaces whether 低延迟模式 is offered
  bool lowLatencyAvailable() const override { return offered ? *offered : SceneViewModel::lowLatencyAvailable(); }
  void setLowLatency(bool on) override {
    calls.push_back(on ? "low latency on" : "low latency off");
    SceneViewModel::setLowLatency(on);
  }

  void updateScreen(const ScreenInfo& s) override {
    calls.push_back("update " + std::to_string(s.id));
    updates.push_back(s);
    SceneViewModel::updateScreen(s);
  }
  void connect(int id) override {
    calls.push_back("connect " + std::to_string(id));
    SceneViewModel::connect(id);
  }
  void disconnect(int id) override {
    calls.push_back("disconnect " + std::to_string(id));
    SceneViewModel::disconnect(id);
  }
  void remove(int id) override {
    calls.push_back("remove " + std::to_string(id));
    SceneViewModel::remove(id);
  }
  void submitCode(const std::wstring& code) override {
    codes.push_back(code);
    if (closeOnCode) {
      // Its own pool: what AppKit only autoreleases is gone before this returns.
      @autoreleasepool {
        SceneViewModel::closePairDialog();
      }
    } else if (!silentAboutCodes)
      SceneViewModel::submitCode(code);
  }
  void activateNearby(const std::wstring& id) override {
    calls.push_back("activate " + std::to_string(id.empty() ? 0 : std::stoi(id)));
    SceneViewModel::activateNearby(id);
  }
  void closePairDialog() override {
    calls.push_back("closePairDialog");
    SceneViewModel::closePairDialog();
  }
  void installDriver() override { calls.push_back("installDriver"); }
  void setAutostart(bool on) override {
    calls.push_back(on ? "autostart on" : "autostart off");
    SceneViewModel::setAutostart(on);
  }
  void setConnectPageVisible(bool visible) override { connectVisible = visible; }
  void connectAddress(const std::wstring& address) override {
    addresses.push_back(address);
    if (addressNeedsCode) activateNearby(L"1");
  }
  ConnectStatus connectStatus() const override { return {connectBusy, false, {}}; }
  void cancelConnect() override { calls.push_back("cancelConnect"); }
};

void collect(NSView* view, Class type, std::vector<NSView*>& out) {
  if (view.hidden) return;
  if ([view isKindOfClass:type]) out.push_back(view);
  for (NSView* child in view.subviews) collect(child, type, out);
}

class Ui : public testing::Test {
 protected:
  void open(const MockOptions& options = {}, const SceneOptions& scene = {}) {
    if (vm) vm->onChanged = nullptr;
    vm = std::make_unique<Recorder>(options, scene);
    win = [[EDHostWindow alloc] initWithViewModel:vm.get()];
    // Not wherever this computer's pointer happens to be.
    win.pointerLocation = ^NSPoint {
      return NSMakePoint(-100, -100);
    };
    EDHostWindow* w = win;
    vm->onChanged = [w] { [w modelChanged]; };
    layout();
  }
  void TearDown() override {
    EXPECT_FALSE(win.window.visible);
    if (vm) vm->onChanged = nullptr;
  }

  void layout() { [win.window.contentView layoutSubtreeIfNeeded]; }

  template <class T>
  std::vector<T*> all(NSView* root = nil) {
    layout();
    std::vector<NSView*> found;
    collect(root ?: win.window.contentView, [T class], found);
    std::vector<T*> out;
    for (NSView* v : found) out.push_back(static_cast<T*>(v));
    return out;
  }
  // The visible control with this title, or this accessibility label.
  template <class T>
  T* named(NSString* name, NSView* root = nil) {
    for (T* v : all<T>(root)) {
      if ([v isKindOfClass:NSButton.class] && [static_cast<NSButton*>(static_cast<NSView*>(v)).title isEqual:name])
        return v;
      if ([v.accessibilityLabel isEqual:name]) return v;
    }
    return nil;
  }
  // Whether a text is on the current page.
  bool shows(NSString* text) {
    for (EDLabel* l : all<EDLabel>())
      if ([l.text isEqual:text]) return true;
    for (NSView* v : all<NSView>())
      if ([v isKindOfClass:NSClassFromString(@"EDStatus")] && [[v accessibilityValue] isEqual:text]) return true;
    return false;
  }
  std::vector<NSView*> ofClass(NSString* name) {
    layout();
    std::vector<NSView*> found;
    collect(win.window.contentView, NSClassFromString(name), found);
    return found;
  }
  NSView* row(size_t index) {
    const auto rows = ofClass(@"EDScreenRow");
    return index < rows.size() ? rows[index] : nil;
  }
  EDPairDialog* dialog() {
    auto found = all<EDPairDialog>();
    return found.empty() ? nil : found[0];
  }

  // ---- events
  NSPoint centre(NSView* view) {
    return [view convertPoint:NSMakePoint(NSMidX(view.bounds), NSMidY(view.bounds)) toView:nil];
  }
  // From the window's frame view, so that the title bar is in the way if it covers something.
  NSView* hit(NSPoint inWindow) { return [win.window.contentView.superview hitTest:inWindow]; }
  NSEvent* mouse(NSEventType type, NSPoint at) {
    return [NSEvent mouseEventWithType:type
                              location:at
                         modifierFlags:0
                             timestamp:NSProcessInfo.processInfo.systemUptime
                          windowNumber:win.window.windowNumber
                               context:nil
                           eventNumber:0
                            clickCount:1
                              pressure:1];
  }
  // A click where the control is on the screen: it must not be covered or cut off.
  void click(NSView* view) {
    ASSERT_NE(view, nil);
    [view scrollRectToVisible:view.bounds];
    layout();
    const NSPoint at = centre(view);
    ASSERT_EQ(hit(at), view) << "covered: " << view.description.UTF8String;
    // Not mouseDown: a button does not track the mouse in a window without a window number, which only a
    // window that was on the screen has.
    [static_cast<NSButton*>(view) performClick:nil];
    layout();
  }
  void press(NSString* name, NSView* root = nil) {
    EDControl* button = named<EDControl>(name, root);
    ASSERT_NE(button, nil) << name.UTF8String;
    click(button);
  }
  void key(NSString* characters, unsigned short code = 0, NSEventModifierFlags flags = 0) {
    NSEvent* event = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                      location:NSZeroPoint
                                 modifierFlags:flags
                                     timestamp:NSProcessInfo.processInfo.systemUptime
                                  windowNumber:win.window.windowNumber
                                       context:nil
                                    characters:characters
                   charactersIgnoringModifiers:characters
                                     isARepeat:NO
                                       keyCode:code];
    [win.window sendEvent:event];  // to the first responder, as typing does
  }
  void type(NSString* text) {
    for (NSUInteger i = 0; i < text.length; ++i) key([text substringWithRange:NSMakeRange(i, 1)]);
  }
  void escape() { key(@"\x1b", 53); }
  void backspace() { key(@"\x7f", 51); }
  void enter() { key(@"\r", 36); }
  void paste(NSString* text) {
    NSPasteboard* board = [NSPasteboard pasteboardWithUniqueName];
    [board clearContents];
    [board setString:text forType:NSPasteboardTypeString];
    dialog().pasteboard = board;
    // As 编辑 › 粘贴 sends it: along the responder chain.
    EXPECT_TRUE([win.window.firstResponder tryToPerform:@selector(paste:) with:nil]);
    [board releaseGlobally];
  }
  void choose(EDDropdown* dropdown, NSInteger index) {
    ASSERT_NE(dropdown, nil);
    NSMenu* menu = [dropdown choices];
    [menu performActionForItemAtIndex:index];
    layout();
  }
  EDDropdown* dropdown(NSString* name) { return named<EDDropdown>(name); }
  void openSettings() {  // of the first of two screens
    press(@"“客厅电视”的画面设置");
    ASSERT_EQ(win.page, PageId::Settings);
  }
  void openConnect() {
    press(@"添加屏幕");
    ASSERT_EQ(win.page, PageId::Connect);
  }
  void openDialog() {
    if (win.page != PageId::Connect) openConnect();
    press(@"配对“会议室投影”");
    ASSERT_NE(dialog(), nil);
    ASSERT_EQ(win.window.firstResponder, dialog());
  }
  EDAppSettingsDialog* settingsDialog() {
    auto found = all<EDAppSettingsDialog>();
    return found.empty() ? nil : found[0];
  }
  static bool isWhyOverItsLine(NSView* why, NSView* line) {
    return [why isKindOfClass:NSClassFromString(@"EDWhy")] &&
           [line.accessibilityValue isEqual:@"画面延迟更低，可能更耗电"];
  }
  // Nothing of the page, or of `root`, lies on something else or outside the window.
  void expectTidy(const char* what, NSView* root = nil) {
    std::vector<NSView*> found;
    for (NSString* name in @[ @"EDLabel", @"EDStatus", @"EDControl" ])
      collect(root ?: win.window.contentView, NSClassFromString(name), found);
    layout();
    std::vector<std::pair<NSRect, NSView*>> boxes;
    for (NSView* v : found) {
      // What the lists it is in leave to see of it (-visibleRect is not filled in off screen).
      NSRect r = [v convertRect:v.bounds toView:nil];
      for (NSView* up = v.superview; up; up = up.superview)
        if ([up isKindOfClass:NSClipView.class]) r = NSIntersectionRect(r, [up convertRect:up.bounds toView:nil]);
      if (NSIsEmptyRect(r)) continue;
      EXPECT_TRUE(NSContainsRect(NSMakeRect(0, 0, 896, 560), r)) << what << " " << v.description.UTF8String;
      boxes.push_back({r, v});
    }
    for (size_t i = 0; i < boxes.size(); ++i)
      for (size_t k = i + 1; k < boxes.size(); ++k) {
        // The 22 points to hit of the ! icon reach over the line under its row's name, as in the mockup.
        if (isWhyOverItsLine(boxes[i].second, boxes[k].second) || isWhyOverItsLine(boxes[k].second, boxes[i].second))
          continue;
        const NSRect both = NSIntersectionRect(boxes[i].first, boxes[k].first);
        EXPECT_TRUE(both.size.width < 1 || both.size.height < 1)
            << what << ": " << NSStringFromRect(boxes[i].first).UTF8String << " "
            << boxes[i].second.description.UTF8String << " / " << NSStringFromRect(boxes[k].first).UTF8String << " "
            << boxes[k].second.description.UTF8String;
      }
  }

  std::unique_ptr<Recorder> vm;
  EDHostWindow* win = nil;
};

TEST_F(Ui, Navigation) {
  open();
  NSArray<NSString*>* classes =
      @[ @"EDScreensPage", @"EDArrangePage", @"EDConnectPage", @"EDSettingsPage" ];
  const auto expectPage = [&](PageId page) {
    EXPECT_EQ(win.page, page);
    for (NSUInteger i = 0; i < classes.count; ++i)
      EXPECT_EQ(ofClass(classes[i]).size(), i == static_cast<NSUInteger>(page) ? 1u : 0u)
          << static_cast<int>(page) << " " << classes[i].UTF8String;
    EXPECT_EQ(vm->connectVisible, page == PageId::Connect);
  };
  expectPage(PageId::Screens);
  press(@"调整屏幕位置");
  expectPage(PageId::Arrange);
  press(@"返回");
  expectPage(PageId::Screens);
  press(@"添加屏幕");
  expectPage(PageId::Connect);
  press(@"返回");
  press(@"设置");
  ASSERT_NE(settingsDialog(), nil);
  EXPECT_TRUE(shows(@"无线扩展屏"));
  expectPage(PageId::Screens);  // over the page
  escape();
  EXPECT_EQ(settingsDialog(), nil);
  expectPage(PageId::Screens);
  press(@"“书房平板”的画面设置");
  expectPage(PageId::Settings);
  EXPECT_TRUE(shows(@"书房平板"));
  escape();
  expectPage(PageId::Screens);
  escape();  // nowhere further back
  expectPage(PageId::Screens);
  [named<EDButton>(@"设置") accessibilityPerformPress];  // returns NO for a button that did act
  EXPECT_NE(settingsDialog(), nil);
}

TEST_F(Ui, HomeForEveryNumberOfScreens) {
  for (int count = 0; count <= 3; ++count) {
    SceneOptions scene;
    scene.screens = count;
    open({}, scene);
    EXPECT_EQ(shows(@"多一块屏幕"), count == 0) << count;
    EXPECT_EQ(shows(@"我的屏幕"), count > 0) << count;
    EXPECT_EQ(ofClass(@"EDScreenRow").size(), count > 1 ? static_cast<size_t>(count) : 0u) << count;
    EXPECT_NE(named<EDButton>(@"添加屏幕"), nil) << count;
    EXPECT_EQ(named<EDButton>(@"调整位置") != nil, count == 1) << count;
    EXPECT_EQ(named<EDButton>(@"调整屏幕位置") != nil, count > 1) << count;
    EXPECT_EQ(named<EDButton>(@"画面设置") != nil, count == 1) << count;
    click(named<EDButton>(@"添加屏幕"));
    EXPECT_EQ(win.page, PageId::Connect);
  }
}

TEST_F(Ui, TheOnlyScreen) {
  SceneOptions scene;
  scene.screens = 1;
  open({}, scene);
  EXPECT_TRUE(shows(@"已连接"));
  press(@"调整位置");
  EXPECT_EQ(win.page, PageId::Arrange);
  press(@"返回");
  press(@"断开");
  EXPECT_TRUE(shows(@"未连接"));
  EXPECT_EQ(named<EDButton>(@"调整位置"), nil);
  press(@"连接");
  EXPECT_TRUE(shows(@"已连接"));
  EXPECT_EQ(vm->calls, (std::vector<std::string>{"disconnect 1", "connect 1"}));
  press(@"画面设置");
  EXPECT_EQ(win.page, PageId::Settings);

  scene.screenCase = L"needs-pairing";
  open({}, scene);
  EXPECT_NE(named<EDButton>(@"配对“客厅电视”"), nil);
  scene.screenCase = L"reconnecting";
  open({}, scene);
  EXPECT_TRUE(shows(@"正在重新连接"));
  EXPECT_TRUE(shows(@"连接中断了，正在重新连接…"));
  EXPECT_NE(named<EDButton>(@"断开"), nil);
}

TEST_F(Ui, NothingOverlaps) {
  for (const wchar_t* driver : {L"", L"permission", L"reopen", L"unsupported"})
    for (const wchar_t* state : {L"", L"needs-pairing", L"error", L"reconnecting"})
      for (int count = 0; count <= 3; ++count)
        for (bool longName : {false, true}) {
          MockOptions mock;
          mock.driver = driver;
          SceneOptions scene;
          scene.screens = count;
          scene.screenCase = state;
          scene.longName = longName;
          scene.removable = true;
          open(mock, scene);
          const std::string what = std::to_string(count) + " " + ed::mac::ns(driver).UTF8String + " " +
                                   ed::mac::ns(state).UTF8String + (longName ? " long" : "");
          expectTidy(what.c_str());
          [win showPage:PageId::Settings];
          expectTidy(what.c_str());
        }
  MockOptions all;
  all.allNearby = true;
  open(all);
  [win showPage:PageId::Connect];
  expectTidy("connect");
  [win expandAddress];
  expectTidy("address");
  [win showPage:PageId::Arrange];
  expectTidy("arrange");
  for (const wchar_t* low : {L"none", L"off"}) {
    MockOptions mock;
    mock.lowLatency = low;
    open(mock);
    [win openAppSettings];
    ASSERT_NE(settingsDialog(), nil);
    expectTidy("app settings", settingsDialog());
  }
}

TEST_F(Ui, LongNamesKeepTheButtons) {
  SceneOptions scene;
  scene.longName = true;
  open({}, scene);
  for (size_t i = 0; i < 2; ++i) {
    NSButton* gear = nil;
    for (EDButton* b : all<EDButton>(row(i)))
      if ([b.accessibilityLabel hasSuffix:@"的画面设置"]) gear = b;
    ASSERT_NE(gear, nil);
    for (EDLabel* l : all<EDLabel>(row(i)))
      EXPECT_LE(NSMaxX(l.frame), l.frame.origin.y < 70 ? NSMinX(gear.frame) : NSWidth(row(i).frame));
    click(gear);
    EXPECT_EQ(win.page, PageId::Settings);
    press(@"返回");
  }
  press(@"断开", row(0));
  press(@"连接", row(1));
}

TEST_F(Ui, TheListUsesTheRoomThereIs) {
  const auto list = [&] { return static_cast<NSScrollView*>(ofClass(@"EDList")[0]); };
  // How much of a row is seen, of its height.
  const auto seen = [&](size_t i) {
    NSView* clip = list().contentView;
    const NSRect r = [row(i) convertRect:row(i).bounds toView:clip];
    return NSHeight(NSIntersectionRect(r, clip.bounds));
  };
  SceneOptions scene;
  scene.screens = 3;
  open({}, scene);
  for (size_t i = 0; i < 3; ++i) EXPECT_EQ(seen(i), NSHeight(row(i).frame)) << i;
  EXPECT_LE(NSHeight(list().documentView.frame), NSHeight(list().contentView.bounds));

  MockOptions permission;
  permission.driver = L"permission";
  open(permission, scene);  // the card is small enough to leave room for three
  for (size_t i = 0; i < 3; ++i) EXPECT_EQ(seen(i), NSHeight(row(i).frame)) << i;
  EXPECT_LE(NSMaxY([named<EDButton>(@"添加屏幕") frame]), 540);
  expectTidy("three with the card");

  for (int count : {3, 4}) {
    scene.screens = count;
    scene.screenCase = count == 3 ? L"error" : L"";  // lines under the rows make them taller
    open(count == 3 ? permission : MockOptions{}, scene);
    ASSERT_GT(NSHeight(list().documentView.frame), NSHeight(list().contentView.bounds)) << count;
    size_t cut = 0;
    while (cut < static_cast<size_t>(count) && seen(cut) == NSHeight(row(cut).frame)) ++cut;
    ASSERT_LT(cut, static_cast<size_t>(count));
    EXPECT_GE(seen(cut), 36) << count;  // a part of the next row that cannot be overlooked
    EXPECT_LE(seen(cut), 60) << count;
    EXPECT_LE(NSMaxY([named<EDButton>(@"添加屏幕") frame]), 540) << count;
  }
}

TEST_F(Ui, TheTopBarUnderTheTitleBar) {
  open();
  NSButton* close = [win.window standardWindowButton:NSWindowCloseButton];
  EXPECT_EQ(NSHeight(close.superview.superview.frame), 56);
  const NSPoint onClose = centre(close);
  EXPECT_DOUBLE_EQ(onClose.y, 560 - 28);
  EXPECT_EQ(hit(onClose), close);
  EDButton* settings = named<EDButton>(@"设置");
  EXPECT_EQ(hit(centre(settings)), settings);
  EXPECT_TRUE(NSEqualRects(settings.frame, NSMakeRect(768, 11, 82, 34)));
  for (CGFloat x : {300.0, 500.0, 700.0})
    EXPECT_FALSE([hit(NSMakePoint(x, 560 - 28)) isKindOfClass:NSControl.class]) << x;
}

// The mark and name at the left of the top bar, as pixels of a screenshot at scale 2.
NSData* brandPixels(EDHostWindow* win) {
  NSString* path = [NSTemporaryDirectory() stringByAppendingPathComponent:@"ed-ui-brand.png"];
  if (![win renderToPng:path width:0 height:0 scale:2]) return nil;
  NSBitmapImageRep* png = [NSBitmapImageRep imageRepWithData:[NSData dataWithContentsOfFile:path]];
  [NSFileManager.defaultManager removeItemAtPath:path error:nullptr];
  NSMutableData* pixels = [NSMutableData new];
  for (NSInteger y = 24; y < 88; ++y)
    [pixels appendBytes:png.bitmapData + y * png.bytesPerRow + 180 * png.samplesPerPixel
                 length:(500 - 180) * png.samplesPerPixel];
  return pixels;
}

TEST_F(Ui, TheCodeDialogLeavesTheTopBarAlone) {
  open();
  NSData* home = brandPixels(win);
  ASSERT_GT(home.length, 0u);
  openDialog();
  NSData* pairing = brandPixels(win);
  ASSERT_EQ(pairing.length, home.length);
  const auto* a = static_cast<const unsigned char*>(home.bytes);
  const auto* b = static_cast<const unsigned char*>(pairing.bytes);
  size_t differ = 0;
  int brightest = 0;
  for (size_t i = 0; i < home.length; ++i) {
    differ += std::abs(a[i] - b[i]) > 3 ? 1 : 0;  // the pictures behind are not quite the same
    brightest = std::max(brightest, static_cast<int>(b[i]));
  }
  EXPECT_EQ(differ, 0u);
  EXPECT_GT(brightest, 200);  // the name is there
}

TEST_F(Ui, TheDialogMayBeClosedFromInsideSubmitCode) {
  for (int way = 0; way < 2; ++way) {
    @autoreleasepool {
      open();
      openDialog();
    }
    vm->closeOnCode = true;
    // No reference of the test keeps the dialog alive while it works.
    __unsafe_unretained EDPairDialog* d = nil;
    NSPasteboard* board = [NSPasteboard pasteboardWithUniqueName];
    [board clearContents];
    [board setString:@"123456" forType:NSPasteboardTypeString];
    @autoreleasepool {
      dialog().pasteboard = board;
      d = dialog();
    }
    if (way == 0) {
      [d performSelector:@selector(paste:) withObject:nil];
    } else {
      @autoreleasepool {
        type(@"123456");
      }
    }
    EXPECT_EQ(vm->codes.size(), 1u) << way;
    EXPECT_EQ(dialog(), nil) << way;
    [board releaseGlobally];
  }
}

TEST_F(Ui, ALongErrorTakesTwoLinesAboveTheButton) {
  MockOptions mock;
  mock.dialog = L"empty";
  SceneOptions scene;
  const auto buttonTop = [&](const wchar_t* error) {
    scene.dialogError = error;
    open(mock, scene);
    return NSMinY([named<EDButton>(@"连接", dialog()) frame]);
  };
  const CGFloat none = buttonTop(L""), one = buttonTop(L"配对码不对，请再试一次"),
                two = buttonTop(L"连不上这台屏幕，请检查地址，并确认它已打开显示端程序");
  EXPECT_EQ(one - none, 33);
  EXPECT_EQ(two - one, 20);
}

TEST_F(Ui, ConnectAndDisconnect) {
  open();
  press(@"断开", row(0));
  EXPECT_EQ(vm->screens()[0].state, ScreenState::Disconnected);
  press(@"连接", row(0));
  EXPECT_EQ(vm->screens()[0].state, ScreenState::Connected);
  press(@"连接", row(1));
  std::vector<std::string> wanted;
  for (const auto& call : vm->calls)
    if (call.find("connect") != std::string::npos) wanted.push_back(call);
  EXPECT_EQ(wanted, (std::vector<std::string>{"disconnect 1", "connect 1", "connect 2"}));
}

TEST_F(Ui, ResolutionAndFrameRateNeedApply) {
  open();
  openSettings();
  EXPECT_EQ(named<EDButton>(@"应用更改"), nil);
  EDDropdown* res = dropdown(@"分辨率");
  choose(res, 2);
  ASSERT_NE(named<EDButton>(@"应用更改"), nil);
  choose(res, 1);  // back to what it was
  EXPECT_EQ(named<EDButton>(@"应用更改"), nil);
  choose(res, 2);
  choose(dropdown(@"流畅度"), 0);
  [win modelChanged];  // a status update keeps the choice
  EXPECT_EQ(res.selected, 2);
  vm->SceneViewModel::disconnect(1);  // and so does one that changes the screen's state
  [win modelChanged];
  EXPECT_EQ(res.selected, 2);
  EXPECT_NE(named<EDButton>(@"应用更改"), nil);
  EXPECT_TRUE(vm->updates.empty());
  press(@"应用更改");
  ASSERT_EQ(vm->updates.size(), 1u);
  EXPECT_EQ(vm->updates[0].width, 2560);
  EXPECT_EQ(vm->updates[0].height, 1440);
  EXPECT_EQ(vm->updates[0].fps, ed::codec::kFrameRates[0]);
  EXPECT_EQ(vm->updates[0].state, ScreenState::Disconnected);  // onto the screen as it is now
  EXPECT_EQ(named<EDButton>(@"应用更改"), nil);
}

TEST_F(Ui, BackGivesUpWhatWasNotApplied) {
  open();
  for (int way = 0; way < 3; ++way) {
    openSettings();
    EXPECT_EQ(dropdown(@"分辨率").selected, 1) << way;
    EXPECT_EQ(named<EDButton>(@"应用更改"), nil) << way;
    choose(dropdown(@"分辨率"), 3);
    ASSERT_NE(named<EDButton>(@"应用更改"), nil);
    if (way == 0)
      press(@"返回");
    else if (way == 1)
      escape();
    else
      [win showPage:PageId::Screens];  // as the menu bar does
    ASSERT_EQ(win.page, PageId::Screens);
  }
  EXPECT_TRUE(vm->updates.empty());
}

TEST_F(Ui, Slider) {
  open();
  openSettings();
  auto sliders = all<EDSlider>();
  ASSERT_EQ(sliders.size(), 1u);
  EDSlider* slider = sliders[0];
  const double before = slider.value;
  key(@"x");  // nothing has the focus
  const unichar right = NSRightArrowFunctionKey, left = NSLeftArrowFunctionKey;
  const auto arrow = [&](unichar c) {
    NSString* s = [NSString stringWithCharacters:&c length:1];
    [slider keyDown:[NSEvent keyEventWithType:NSEventTypeKeyDown
                                     location:NSZeroPoint
                                modifierFlags:0
                                    timestamp:0
                                 windowNumber:0
                                      context:nil
                                   characters:s
                  charactersIgnoringModifiers:s
                                    isARepeat:NO
                                      keyCode:0]];
  };
  arrow(right);
  EXPECT_DOUBLE_EQ(slider.value, before + 0.5);
  EXPECT_NE(named<EDButton>(@"应用更改"), nil);
  arrow(left);
  EXPECT_DOUBLE_EQ(slider.value, before);
  EXPECT_EQ(named<EDButton>(@"应用更改"), nil);
  EXPECT_TRUE([slider accessibilityPerformIncrement]);
  EXPECT_DOUBLE_EQ(slider.value, before + 0.5);
  EXPECT_TRUE([slider accessibilityPerformDecrement]);

  const NSPoint middle = centre(slider);
  ASSERT_EQ(hit(middle), slider);
  [slider mouseDown:mouse(NSEventTypeLeftMouseDown, middle)];
  EXPECT_NEAR(slider.value, 11, 1);
  [slider mouseDragged:mouse(NSEventTypeLeftMouseDragged, NSMakePoint(middle.x - 1000, middle.y))];
  EXPECT_DOUBLE_EQ(slider.value, 2);
  [slider mouseDragged:mouse(NSEventTypeLeftMouseDragged, NSMakePoint(middle.x + 1000, middle.y))];
  EXPECT_DOUBLE_EQ(slider.value, 20);
  press(@"应用更改");
  ASSERT_EQ(vm->updates.size(), 1u);
  EXPECT_FLOAT_EQ(vm->updates[0].mbps, 20);
}

TEST_F(Ui, EncoderAndEncryption) {
  open();
  EXPECT_EQ(named<EDToggle>(@"视频加密"), nil);
  openSettings();
  EDToggle* toggle = named<EDToggle>(@"视频加密");
  click(toggle);
  EXPECT_TRUE(toggle.on);
  ASSERT_NE(named<EDButton>(@"应用更改"), nil);
  [toggle accessibilityPerformPress];
  EXPECT_FALSE(toggle.on);
  EXPECT_EQ(named<EDButton>(@"应用更改"), nil);
  click(toggle);
  choose(dropdown(@"编码器"), 2);
  EXPECT_FALSE(dropdown(@"使用显卡").enabled);
  press(@"应用更改");
  ASSERT_EQ(vm->updates.size(), 1u);
  EXPECT_TRUE(vm->updates[0].advanced.encrypt);
  EXPECT_EQ(vm->updates[0].advanced.encoder, ed::codec::EncoderKind::Software);
}

TEST_F(Ui, AnUnavailableEncoderBecomesAutomatic) {
  open();
  auto screen = vm->screens()[0];
  screen.advanced.encoder = ed::codec::encoderKindFromId("nvenc");
  ASSERT_NE(screen.advanced.encoder, ed::codec::EncoderKind::Auto);
  vm->SceneViewModel::updateScreen(screen);
  openSettings();
  EXPECT_EQ(dropdown(@"编码器").selected, 0);
  EXPECT_EQ(named<EDButton>(@"应用更改"), nil);
}

TEST_F(Ui, RemoveAndPermissionCard) {
  MockOptions options;
  options.driver = L"permission";
  SceneOptions scene;
  scene.removable = true;
  open(options, scene);
  press(@"打开系统设置");
  press(@"“书房平板”的画面设置");
  press(@"删除“书房平板”");
  EXPECT_EQ(vm->calls, (std::vector<std::string>{"installDriver", "remove 2"}));
  EXPECT_EQ(win.page, PageId::Screens);  // the screen is gone
  EXPECT_FALSE(shows(@"书房平板"));
}

TEST_F(Ui, ScreensThatCannotBeChosen) {
  MockOptions options;
  options.allNearby = true;
  open(options);
  openConnect();
  for (NSString* name in @[ @"前台看板，已被其他电脑使用", @"旧笔记本，版本不同，请更新软件" ]) {
    EDControl* card = named<EDControl>(name);
    ASSERT_NE(card, nil) << name.UTF8String;
    EXPECT_FALSE(card.enabled);
    [card performClick:nil];
    [card accessibilityPerformPress];
  }
  EXPECT_TRUE(vm->calls.empty());
  EXPECT_EQ(dialog(), nil);
  click(named<EDControl>(@"连接“客厅电视”"));
  EXPECT_EQ(vm->calls, (std::vector<std::string>{"activate 2"}));
}

TEST_F(Ui, TheAddressOpensOnRequest) {
  SceneOptions scene;
  scene.noNearby = true;
  open({}, scene);
  openConnect();
  EXPECT_TRUE(shows(@"正在查找附近的屏幕…"));
  EXPECT_TRUE(all<EDField>().empty());
  press(@"找不到屏幕？");
  ASSERT_EQ(all<EDField>().size(), 1u);
  EXPECT_EQ(named<EDButton>(@"找不到屏幕？"), nil);
  EXPECT_EQ(win.window.firstResponder, all<EDField>()[0].field.currentEditor);
  escape();  // also while typing
  EXPECT_EQ(win.page, PageId::Screens);
  openConnect();
  EXPECT_TRUE(all<EDField>().empty());
  vm->connectBusy = true;  // an attempt opens it by itself
  [win modelChanged];
  EXPECT_EQ(all<EDField>().size(), 1u);
}

TEST_F(Ui, SixTypedDigitsSubmitOnce) {
  open();
  openDialog();
  type(@"a12 -345");
  EXPECT_TRUE(vm->codes.empty());
  EXPECT_FALSE(named<EDButton>(@"连接", dialog()).enabled);
  backspace();
  type(@"67");
  ASSERT_EQ(vm->codes, (std::vector<std::wstring>{L"123467"}));
  // The wrong code cleared the boxes: the next six are a new attempt, Backspace on nothing is harmless.
  backspace();
  type(@"00000");
  EXPECT_EQ(vm->codes.size(), 1u);
  type(@"1");
  ASSERT_EQ(vm->codes.size(), 2u);
  EXPECT_EQ(vm->codes[1], L"000001");

  // A view model that says nothing about the code does not get it a second time.
  vm->silentAboutCodes = true;
  type(@"2468100");
  [named<EDButton>(@"连接", dialog()) performClick:nil];
  EXPECT_EQ(vm->codes.size(), 3u);
}

TEST_F(Ui, PastedCodes) {
  open();
  openDialog();
  paste(@"123 456");
  paste(@"654321");
  type(@"99");
  paste(@"验证码：１２３４５６");  // full width, replaces what was typed
  paste(@"no digits");
  EXPECT_EQ(vm->codes, (std::vector<std::wstring>{L"123456", L"654321", L"123456"}));
}

TEST_F(Ui, TheDialogCoversTheWindowAndCloses) {
  open();
  openConnect();
  const NSPoint settings = centre(named<EDButton>(@"设置"));
  const NSPoint card = centre(named<EDControl>(@"配对“会议室投影”"));
  openDialog();
  EXPECT_EQ(named<EDButton>(@"设置"), nil);
  EXPECT_FALSE([hit(settings) isKindOfClass:NSButton.class]);
  EXPECT_TRUE([hit(card) isDescendantOf:dialog()]);
  escape();
  EXPECT_EQ(dialog(), nil);
  openDialog();
  [win.window.firstResponder tryToPerform:@selector(cancelOperation:) with:nil];  // ⌘.
  EXPECT_EQ(dialog(), nil);
  openDialog();
  click(named<EDButton>(@"返回", dialog()));
  EXPECT_EQ(dialog(), nil);
  openDialog();
  [named<EDButton>(@"返回", dialog()) accessibilityPerformPress];
  EXPECT_EQ(dialog(), nil);
  EXPECT_EQ(win.page, PageId::Connect);
  press(@"设置");  // the window is free again
  EXPECT_NE(settingsDialog(), nil);
}

// What VoiceOver can reach below an element.
void reachable(id element, std::vector<id>& out) {
  for (id child in NSAccessibilityUnignoredChildren([element accessibilityChildren] ?: @[])) {
    out.push_back(child);
    reachable(child, out);
  }
}

TEST_F(Ui, TheDialogIsModalForAccessibilityAndTab) {
  open();
  openConnect();
  const auto tree = [&] {
    layout();
    std::vector<id> found;
    for (id top in NSAccessibilityUnignoredChildren(@[ win.window.contentView ])) {
      found.push_back(top);
      reachable(top, found);
    }
    return found;
  };
  const auto labels = [&] {
    std::vector<std::string> out;
    for (id e : tree()) {
      NSString* label = [e respondsToSelector:@selector(accessibilityTitle)] ? [e accessibilityTitle] : nil;
      if (label.length) out.push_back(label.UTF8String);
    }
    return out;
  };
  const size_t before = tree().size();
  const auto behind = labels();
  ASSERT_NE(std::find(behind.begin(), behind.end(), "设置"), behind.end());

  press(@"配对“会议室投影”");
  ASSERT_NE(dialog(), nil);
  // Only the digits, 连接 and 返回 (AppKit lists a button's view and its cell).
  size_t texts = 0, buttons = 0;
  for (id e : tree()) {
    texts += [[e accessibilityRole] isEqual:NSAccessibilityStaticTextRole] ? 1 : 0;
    buttons += [[e accessibilityRole] isEqual:NSAccessibilityButtonRole] ? 1 : 0;
  }
  EXPECT_EQ(texts, 1u);
  EXPECT_EQ(buttons, 2u);
  for (const std::string& label : labels()) EXPECT_TRUE(label == "返回" || label == "连接") << label;

  // Tab and Shift-Tab, from either stop.
  NSButton* back = named<EDButton>(@"返回", dialog());
  const auto inside = [&] {
    NSResponder* first = win.window.firstResponder;
    return first == dialog() || first == back;
  };
  for (int i = 0; i < 4; ++i) {
    key(@"\t", 48);
    EXPECT_TRUE(inside()) << i;
    key(@"\x19", 48, NSEventModifierFlagShift);
    EXPECT_TRUE(inside()) << i;
  }
  ASSERT_TRUE([win.window makeFirstResponder:back]);
  key(@"\t", 48);
  EXPECT_EQ(win.window.firstResponder, dialog());

  escape();
  ASSERT_EQ(dialog(), nil);
  EXPECT_EQ(tree().size(), before);
  EXPECT_EQ(labels(), behind);
}

TEST_F(Ui, ABusyDialogTakesNoDigitsButCanBeClosed) {
  MockOptions options;
  options.dialog = L"busy";
  open(options);
  ASSERT_NE(dialog(), nil);
  ASSERT_EQ(win.window.firstResponder, dialog());
  EXPECT_FALSE(named<EDButton>(@"正在配对…", dialog()).enabled);
  backspace();
  type(@"123456");
  paste(@"123456");
  EXPECT_TRUE(vm->codes.empty());
  escape();
  EXPECT_EQ(dialog(), nil);
}

TEST_F(Ui, Address) {
  open();
  openConnect();
  [win expandAddress];
  auto fields = all<EDField>();
  ASSERT_EQ(fields.size(), 1u);
  NSTextField* field = fields[0].field;
  ASSERT_TRUE([win.window makeFirstResponder:field]);
  NSTextView* editor = static_cast<NSTextView*>(win.window.firstResponder);
  ASSERT_TRUE([editor isKindOfClass:NSTextView.class]);
  [editor insertText:@"192.168.1.20" replacementRange:editor.selectedRange];
  enter();
  EXPECT_EQ(vm->addresses, (std::vector<std::wstring>{L"192.168.1.20"}));
  press(@"连接");
  EXPECT_EQ(vm->addresses.size(), 2u);
  vm->connectBusy = true;
  [win modelChanged];
  ASSERT_TRUE([win.window makeFirstResponder:field]);
  enter();  // one attempt at a time
  EXPECT_EQ(vm->addresses.size(), 2u);
  press(@"取消");
  EXPECT_EQ(vm->calls.back(), "cancelConnect");
}

TEST_F(Ui, TheCodeDialogTakesTheKeyboardFromTheAddressField) {
  open();
  openConnect();
  [win expandAddress];
  vm->addressNeedsCode = true;
  NSTextField* field = all<EDField>()[0].field;
  ASSERT_TRUE([win.window makeFirstResponder:field]);
  type(@"10.0.0.7");
  EXPECT_EQ(std::string(field.stringValue.UTF8String), "10.0.0.7");
  enter();
  ASSERT_NE(dialog(), nil);
  type(@"246810");
  EXPECT_EQ(vm->codes, (std::vector<std::wstring>{L"246810"}));
  EXPECT_EQ(std::string(field.stringValue.UTF8String), "10.0.0.7");
  escape();
  EXPECT_EQ(dialog(), nil);
}

TEST_F(Ui, AutostartAsksTheViewModel) {
  open();
  press(@"设置");
  EDToggle* toggle = named<EDToggle>(@"开机自动启动");
  click(toggle);
  EXPECT_TRUE(toggle.on);
  click(toggle);
  EXPECT_FALSE(toggle.on);
  EXPECT_EQ(vm->calls, (std::vector<std::string>{"autostart on", "autostart off"}));
}

TEST_F(Ui, PicturesAreDrawnOnce) {
  open();
  NSString* path = [NSTemporaryDirectory() stringByAppendingPathComponent:@"ed-ui-test.png"];
  ASSERT_TRUE([win renderToPng:path width:0 height:0 scale:2]);
  NSBitmapImageRep* png = [NSBitmapImageRep imageRepWithData:[NSData dataWithContentsOfFile:path]];
  EXPECT_EQ(png.pixelsWide, 1792);
  EXPECT_EQ(png.pixelsHigh, 1120);
  const int rendered = ed::mac::sceneRenderCount();
  [win modelChanged];
  ASSERT_TRUE([win renderToPng:path width:0 height:0 scale:2]);
  EXPECT_EQ(ed::mac::sceneRenderCount(), rendered);
  [NSFileManager.defaultManager removeItemAtPath:path error:nullptr];
}

TEST_F(Ui, Closing) {
  open();
  __block int hidden = 0, closed = 0;
  win.onHidden = ^{
    ++hidden;
  };
  win.onClosed = ^{
    ++closed;
  };
  openConnect();
  win.hidesOnClose = YES;
  [[win.window standardWindowButton:NSWindowCloseButton] performClick:nil];
  EXPECT_EQ(hidden, 1);
  EXPECT_EQ(closed, 0);
  EXPECT_FALSE(vm->connectVisible);
  win.hidesOnClose = NO;
  [[win.window standardWindowButton:NSWindowCloseButton] performClick:nil];
  EXPECT_EQ(hidden, 1);
  EXPECT_EQ(closed, 1);
}

// ------------------------------------------------------------------ 设置
class AppSettings : public Ui {
 protected:
  void openWith(const wchar_t* lowLatency, bool keyboard = true) {
    MockOptions options;
    options.lowLatency = lowLatency;
    open(options);
    [win openAppSettings];
    ASSERT_NE(settingsDialog(), nil);
    setKeyboard(keyboard);
    pointerAt(NSMakePoint(-100, -100));
  }
  // Where the pointer is, in window coordinates, whatever this computer's says.
  void pointerAt(NSPoint at) {
    settingsDialog().pointerLocation = ^NSPoint {
      return at;
    };
  }
  // 系统设置「键盘导航」, whatever this computer's says.
  void setKeyboard(bool on) {
    const BOOL value = on;
    settingsDialog().keyboardNavigation = ^BOOL {
      return value;
    };
  }
  EDControl* why() {
    const auto found = ofClass(@"EDWhy");
    return found.empty() ? nil : static_cast<EDControl*>(found[0]);
  }
  NSEvent* crossing(NSEventType type, NSPoint at) {
    return [NSEvent enterExitEventWithType:type
                                  location:at
                             modifierFlags:0
                                 timestamp:0
                              windowNumber:win.window.windowNumber
                                   context:nil
                               eventNumber:0
                            trackingNumber:0
                                  userData:nullptr];
  }
  void enterWhy() {
    pointerAt(centre(why()));
    [why() mouseEntered:crossing(NSEventTypeMouseEntered, centre(why()))];
  }
  void leaveWhy() {
    pointerAt(NSZeroPoint);
    [why() mouseExited:crossing(NSEventTypeMouseExited, NSZeroPoint)];
  }
  void dwell() { [settingsDialog().tipTimer fire]; }
  bool tip() { return settingsDialog().tipShown; }
  void tab() { key(@"\t", 48); }
  void backTab() { key(@"\x19", 48, NSEventModifierFlagShift); }
  NSResponder* focus() { return win.window.firstResponder; }
  std::vector<NSResponder*> stops() {
    std::vector<NSResponder*> out{named<EDToggle>(@"开机自动启动")};
    if (why()) {
      out.push_back(why());
      out.push_back(named<EDToggle>(@"低延迟模式"));
    }
    out.push_back(named<EDControl>(@"关闭"));
    out.push_back(named<EDButton>(@"完成"));
    return out;
  }
};

TEST_F(AppSettings, TwoHeights) {
  for (const wchar_t* low : {L"", L"none"}) {
    openWith(low);
    EXPECT_TRUE(NSEqualRects(settingsDialog().panel, NSMakeRect(218, 108, 460, 344)));
    EXPECT_EQ(named<EDToggle>(@"低延迟模式"), nil);
    EXPECT_EQ(why(), nil);
    EXPECT_FALSE(shows(@"画面"));
  }
  openWith(L"off");
  EXPECT_TRUE(NSEqualRects(settingsDialog().panel, NSMakeRect(218, 68, 460, 424)));
  EXPECT_TRUE(shows(@"画面"));
  EXPECT_NE(why(), nil);
  EXPECT_FALSE(named<EDToggle>(@"低延迟模式").on);
  EXPECT_FALSE(tip());
}

TEST_F(AppSettings, TheGroupStaysAsItWasWhenOpened) {
  openWith(L"none");
  vm->offered = true;
  [win modelChanged];
  EXPECT_EQ(named<EDToggle>(@"低延迟模式"), nil);
  press(@"完成");
  [win openAppSettings];
  ASSERT_NE(named<EDToggle>(@"低延迟模式"), nil);
  vm->offered = false;
  [win modelChanged];
  EXPECT_NE(named<EDToggle>(@"低延迟模式"), nil);
  EXPECT_EQ(NSHeight(settingsDialog().panel), 424);
  press(@"关闭");
  [win openAppSettings];
  EXPECT_EQ(named<EDToggle>(@"低延迟模式"), nil);
}

TEST_F(AppSettings, TheSwitchWritesAndFollowsTheViewModel) {
  openWith(L"off");
  EDToggle* toggle = named<EDToggle>(@"低延迟模式");
  EXPECT_TRUE([toggle.accessibilityHelp isEqual:@"画面延迟更低，可能更耗电"]);
  click(toggle);
  EXPECT_TRUE(toggle.on);
  click(toggle);
  EXPECT_FALSE(toggle.on);
  EXPECT_EQ(vm->calls, (std::vector<std::string>{"low latency on", "low latency off"}));
  vm->SceneViewModel::setLowLatency(true);
  [win modelChanged];
  EXPECT_TRUE(toggle.on);
}

TEST_F(AppSettings, TheBubbleAfterThePointerStayed) {
  openWith(L"off");
  EXPECT_TRUE([why().accessibilityLabel containsString:@"专门针对 Intel 显卡"]);
  EXPECT_TRUE([why().accessibilityLabel containsString:@"用其他显卡或软件编码时不起作用。"]);
  enterWhy();
  EXPECT_FALSE(tip());
  ASSERT_NE(settingsDialog().tipTimer, nil);
  EXPECT_NEAR(settingsDialog().tipTimer.fireDate.timeIntervalSinceNow, 0.3, 0.1);
  dwell();
  EXPECT_TRUE(tip());
  leaveWhy();
  EXPECT_FALSE(tip());
  // Leaving early cancels it.
  enterWhy();
  NSTimer* pending = settingsDialog().tipTimer;
  leaveWhy();
  EXPECT_FALSE(pending.valid);
  EXPECT_FALSE(tip());
  // A click shows it at once, without taking the keyboard.
  enterWhy();
  click(why());
  EXPECT_TRUE(tip());
  EXPECT_EQ(focus(), settingsDialog());
  leaveWhy();
  EXPECT_FALSE(tip());
}

TEST_F(AppSettings, AClickUnderAPointerThatNeverEntered) {
  openWith(L"off");
  [why() performClick:nil];  // the keyboard, VoiceOver: the pointer is elsewhere
  EXPECT_FALSE(tip());
  pointerAt(centre(why()));  // opened by ⌘, under the pointer: no enter event
  click(why());
  EXPECT_TRUE(tip());
  leaveWhy();
  EXPECT_FALSE(tip());
}

TEST_F(AppSettings, OpenedUnderThePointer) {
  openWith(L"off");
  const NSPoint icon = centre(why());
  press(@"完成");
  win.pointerLocation = ^NSPoint {
    return icon;
  };
  [win openAppSettings];
  EXPECT_FALSE(tip());
  ASSERT_NE(settingsDialog().tipTimer, nil);
  dwell();
  EXPECT_TRUE(tip());
  escape();
  EXPECT_FALSE(tip());
  [why() updateTrackingAreas];
  EXPECT_EQ(settingsDialog().tipTimer, nil);
  EXPECT_FALSE(tip());
}

TEST_F(AppSettings, TheScreenShownGoingAwayClosesIt) {
  open();
  openSettings();
  [win openAppSettings];
  [win modelChanged];
  EXPECT_NE(settingsDialog(), nil);  // the page stays
  vm->SceneViewModel::remove(1);
  [win modelChanged];
  EXPECT_EQ(win.page, PageId::Screens);
  EXPECT_EQ(settingsDialog(), nil);
}

TEST_F(AppSettings, EscFromTheWindowItself) {
  openWith(L"off");
  [win showLowLatencyTip];
  [win.window makeFirstResponder:nil];
  escape();
  EXPECT_FALSE(tip());
  ASSERT_NE(settingsDialog(), nil);
  [win.window makeFirstResponder:nil];
  escape();
  EXPECT_EQ(settingsDialog(), nil);
}

TEST_F(AppSettings, EscClosesTheBubbleFirst) {
  openWith(L"off");
  enterWhy();
  dwell();
  escape();
  EXPECT_FALSE(tip());
  ASSERT_NE(settingsDialog(), nil);
  EXPECT_EQ(settingsDialog().tipTimer, nil);
  escape();
  EXPECT_EQ(settingsDialog(), nil);
}

TEST_F(AppSettings, TheBubbleEndsWithTheWindowsActivation) {
  openWith(L"off");
  enterWhy();
  NSTimer* pending = settingsDialog().tipTimer;
  [win windowDidResignKey:[NSNotification notificationWithName:NSWindowDidResignKeyNotification object:win.window]];
  EXPECT_FALSE(pending.valid);
  ASSERT_TRUE([win.window makeFirstResponder:why()]);
  EXPECT_TRUE(tip());
  [win windowDidResignKey:[NSNotification notificationWithName:NSWindowDidResignKeyNotification object:win.window]];
  EXPECT_FALSE(tip());
  [win windowDidBecomeKey:[NSNotification notificationWithName:NSWindowDidBecomeKeyNotification object:win.window]];
  EXPECT_FALSE(tip());
  // Closing the dialog cancels what is pending.
  enterWhy();
  pending = settingsDialog().tipTimer;
  press(@"完成");
  EXPECT_FALSE(pending.valid);
}

TEST_F(AppSettings, TheBubbleOfTheKeyboardFocus) {
  openWith(L"off");
  tab();
  EXPECT_FALSE(tip());
  tab();
  ASSERT_EQ(focus(), why());
  EXPECT_TRUE(tip());  // at once
  enterWhy();
  leaveWhy();
  EXPECT_TRUE(tip());
  escape();
  EXPECT_FALSE(tip());
  ASSERT_NE(settingsDialog(), nil);
  tab();
  backTab();
  EXPECT_TRUE(tip());  // focused again
  tab();
  EXPECT_FALSE(tip());
}

TEST_F(AppSettings, TheBubbleStaysInsideTheWindow) {
  openWith(L"tip");
  EXPECT_TRUE(named<EDToggle>(@"低延迟模式").on);
  [win showLowLatencyTip];
  ASSERT_TRUE(tip());
  NSView* bubble = ofClass(@"EDTip").at(0);
  // The view has room for the shadow around the bubble itself.
  const NSRect r = [bubble convertRect:NSInsetRect(bubble.bounds, 40, 40) toView:nil];
  EXPECT_EQ(NSWidth(r), 250);
  EXPECT_TRUE(NSContainsRect(NSMakeRect(0, 0, 896, 560), r));
  NSView* toggle = named<EDToggle>(@"低延迟模式");
  EXPECT_FALSE(NSIntersectsRect(r, [toggle convertRect:toggle.bounds toView:nil]));
  EXPECT_EQ([bubble hitTest:bubble.frame.origin], nil);
}

TEST_F(AppSettings, TabGoesRoundInside) {
  for (const wchar_t* low : {L"off", L"none"}) {
    openWith(low);
    EXPECT_EQ(focus(), settingsDialog());  // no ring at first
    const auto order = stops();
    for (size_t i = 0; i <= order.size(); ++i) {
      tab();
      EXPECT_EQ(focus(), order[i % order.size()]) << i;
    }
    for (size_t i = order.size(); i-- > 0;) {
      backTab();
      EXPECT_EQ(focus(), order[i]) << i;
    }
  }
}

TEST_F(AppSettings, SpaceAndReturnPress) {
  openWith(L"off");
  tab();
  key(@" ", 49);
  tab();
  tab();
  enter();
  EXPECT_EQ(vm->calls, (std::vector<std::string>{"autostart on", "low latency on"}));
  tab();
  enter();  // ✕
  EXPECT_EQ(settingsDialog(), nil);
}

TEST_F(AppSettings, WithoutKeyboardNavigationTheDialogKeepsTheFocus) {
  openWith(L"off", false);
  tab();
  EXPECT_EQ(focus(), settingsDialog());
  backTab();
  EXPECT_EQ(focus(), settingsDialog());
  EXPECT_FALSE(named<EDButton>(@"完成").acceptsFirstResponder);
  escape();
  EXPECT_EQ(settingsDialog(), nil);
}

TEST_F(AppSettings, AMousePressTakesTheFocusRingAway) {
  openWith(L"off");
  tab();
  ASSERT_EQ(focus(), named<EDToggle>(@"开机自动启动"));
  const NSRect panel = settingsDialog().panel;
  const NSPoint blank = [settingsDialog() convertPoint:NSMakePoint(NSMidX(panel) + 80, NSMinY(panel) + 24) toView:nil];
  ASSERT_TRUE([hit(blank) isDescendantOf:settingsDialog()]);
  ASSERT_FALSE([hit(blank) isKindOfClass:NSControl.class]);
  // As the window hands it on; not sendEvent:, which might bring the window up.
  [win noteEvent:mouse(NSEventTypeLeftMouseDown, blank)];
  EXPECT_EQ(focus(), settingsDialog());
}

TEST_F(AppSettings, DraggingTheDialogDoesNotMoveTheWindow) {
  openWith(L"off");
  std::vector<NSView*> views;
  collect(settingsDialog(), NSView.class, views);
  ASSERT_GT(views.size(), 10u);
  for (NSView* v : views)
    // Those of this program (not what AppKit may put inside a button). The bubble is not hit at all.
    if (([v isKindOfClass:EDView.class] || [v isKindOfClass:EDControl.class]) &&
        ![v isKindOfClass:NSClassFromString(@"EDTip")]) {
      EXPECT_FALSE(v.mouseDownCanMoveWindow) << v.description.UTF8String;
    }
}

TEST_F(AppSettings, AConnectionThatSucceededClosesItOnlyWhenThePageChanges) {
  openWith(L"off");
  [win followPage:PageId::Screens];  // already there
  EXPECT_NE(settingsDialog(), nil);
  EXPECT_EQ(focus(), settingsDialog());
  [win showPage:PageId::Connect];
  [win openAppSettings];
  [win followPage:PageId::Screens];
  EXPECT_EQ(settingsDialog(), nil);
  EXPECT_EQ(win.page, PageId::Screens);
}

TEST_F(AppSettings, NothingBehindCanBeReached) {
  open();
  const NSPoint settings = centre(named<EDButton>(@"设置"));
  const NSPoint add = centre(named<EDButton>(@"添加屏幕"));
  press(@"设置");
  EXPECT_TRUE([hit(settings) isDescendantOf:settingsDialog()]);
  EXPECT_TRUE([hit(add) isDescendantOf:settingsDialog()]);
  NSButton* close = [win.window standardWindowButton:NSWindowCloseButton];
  EXPECT_EQ(hit(centre(close)), close);
  std::vector<id> tree;
  for (id top in NSAccessibilityUnignoredChildren(@[ win.window.contentView ])) {
    tree.push_back(top);
    reachable(top, tree);
  }
  size_t done = 0;
  for (id e : tree) {
    NSString* label = [e respondsToSelector:@selector(accessibilityTitle)] ? [e accessibilityTitle] : nil;
    EXPECT_FALSE([label isEqual:@"添加屏幕"]);
    done += [label isEqual:@"完成"] ? 1 : 0;
  }
  EXPECT_GT(done, 0u);
}

TEST_F(AppSettings, TheFocusGoesBack) {
  open();
  EDButton* settings = named<EDButton>(@"设置");
  settings.focusable = ^BOOL {
    return YES;
  };
  ASSERT_TRUE([win.window makeFirstResponder:settings]);
  [settings performClick:nil];
  EXPECT_EQ(win.window.firstResponder, settingsDialog());
  escape();
  EXPECT_EQ(win.window.firstResponder, settings);
  // Not to a control that cannot be used any more.
  [win openAppSettings];
  settings.enabled = NO;
  escape();
  EXPECT_NE(win.window.firstResponder, settings);
}

TEST_F(AppSettings, TheCodeDialogClosesItAndShutsItOut) {
  openWith(L"off");
  vm->activateNearby(L"1");
  [win modelChanged];
  ASSERT_NE(dialog(), nil);
  EXPECT_EQ(settingsDialog(), nil);
  EXPECT_EQ(named<EDButton>(@"设置"), nil);
  NSMenuItem* item = [EDHostWindow appSettingsMenuItem];
  EXPECT_FALSE([win validateMenuItem:item]);
  [win showAppSettings:item];
  [win openAppSettings];
  EXPECT_EQ(settingsDialog(), nil);
  EXPECT_EQ(win.window.firstResponder, dialog());
  escape();
  EXPECT_TRUE([win validateMenuItem:item]);
}

TEST_F(AppSettings, AJumpClosesItAndShowingTheWindowDoesNot) {
  openWith(L"off");
  [win modelChanged];
  EXPECT_NE(settingsDialog(), nil);
  [win showPage:PageId::Connect];  // as the menu bar and a notification do
  EXPECT_EQ(settingsDialog(), nil);
  EXPECT_EQ(win.page, PageId::Connect);
  // 打开主界面 is -open alone, which the hidden window of a test must not call: nothing else closes it.
  [win openAppSettings];
  win.hidesOnClose = YES;
  [[win.window standardWindowButton:NSWindowCloseButton] performClick:nil];
  EXPECT_NE(settingsDialog(), nil);
}

TEST_F(AppSettings, CommandComma) {
  open();
  __block int shown = 0;
  win.bringToFront = ^{
    ++shown;
  };
  NSMenuItem* item = [EDHostWindow appSettingsMenuItem];
  EXPECT_TRUE([item.title isEqual:@"设置…"]);
  item.target = win;
  NSMenu* menu = [NSMenu new];
  [menu addItem:item];
  NSEvent* comma = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                    location:NSZeroPoint
                               modifierFlags:NSEventModifierFlagCommand
                                   timestamp:0
                                windowNumber:0
                                     context:nil
                                  characters:@","
                 charactersIgnoringModifiers:@","
                                   isARepeat:NO
                                     keyCode:43];
  EXPECT_TRUE([menu performKeyEquivalent:comma]);
  EXPECT_EQ(shown, 1);  // the window of a test is hidden
  EDAppSettingsDialog* first = settingsDialog();
  ASSERT_NE(first, nil);
  [menu performKeyEquivalent:comma];
  EXPECT_EQ(settingsDialog(), first);  // no change
  EXPECT_EQ(all<EDAppSettingsDialog>().size(), 1u);
}

// ------------------------------------------------------------------ 在线屏幕提示
using Names = std::vector<std::string>;

// The window is never shown: what the rows depend on is set here.
class Online : public Ui {
 protected:
  void openOnline(const std::wstring& state = L"online", const SceneOptions& scene = {}) {
    MockOptions options;
    options.state = state;
    open(options, scene);
    shown = true;
    animations = true;
    pointer = nil;
    Online* test = this;
    page().onScreen = ^BOOL {
      return test->shown;
    };
    page().animationsOn = ^BOOL {
      return test->animations;
    };
    page().pointer = ^NSValue* {
      return test->pointer;
    };
  }
  void TearDown() override {
    if (win) {  // no timer of one test runs into the next
      shown = false;
      [page() advance:0];
      EXPECT_FALSE(page().motionRunning);
    }
    Ui::TearDown();
  }
  // Nothing ready, in the saved order: the projector first.
  void nothingReady() {
    for (ScreenInfo& s : vm->saved()) s.ready = false;
    [win modelChanged];
    finish();
  }
  void ready(size_t index, bool on = true) {
    vm->saved()[index].ready = on;
    [win modelChanged];
  }
  void finish() { [page() advance:10]; }
  EDScreensPage* page() { return static_cast<EDScreensPage*>(ofClass(@"EDScreensPage")[0]); }
  // The rows as one sees them, top to bottom.
  std::vector<NSView*> rows() {
    auto found = ofClass(@"EDScreenRow");
    std::sort(found.begin(), found.end(),
              [](NSView* a, NSView* b) { return a.frame.origin.y < b.frame.origin.y; });
    return found;
  }
  NSString* nameOf(NSView* row) { return all<EDLabel>(row).at(0).text; }
  std::vector<std::string> names() {
    std::vector<std::string> out;
    for (NSView* r : rows()) out.push_back(nameOf(r).UTF8String);
    return out;
  }
  NSView* rowNamed(NSString* name) {
    for (NSView* r : rows())
      if ([nameOf(r) isEqual:name]) return r;
    return nil;
  }
  EDStatus* statusOf(NSView* row) { return all<EDStatus>(row).at(0); }
  EDButton* connectOf(NSView* row) {
    for (EDButton* b : all<EDButton>(row))
      if (b.title.length) return b;
    return nil;
  }
  CGFloat top(NSString* name) { return rowNamed(name).frame.origin.y; }
  NSValue* over(NSView* view) {
    return [NSValue valueWithPoint:[view convertPoint:NSMakePoint(NSMidX(view.bounds), NSMidY(view.bounds))
                                               toView:page()]];
  }
  CGFloat ringOpacity(NSView* row) {
    std::vector<NSView*> found;
    collect(row, EDPing.class, found);
    return static_cast<EDPing*>(found.at(0)).opacity;
  }

  NSString* const projector = @"客厅投影仪";
  NSString* const desktop = @"DESKTOP-T00NS16";
  BOOL shown = YES, animations = YES;
  NSValue* pointer = nil;
};

TEST_F(Online, AReadyRowSaysSoAndHasTheFilledButton) {
  openOnline();
  EXPECT_EQ(names(), (Names{desktop.UTF8String, projector.UTF8String}));
  EXPECT_TRUE([statusOf(rowNamed(desktop)).text isEqual:@"在线，可以直接连接"]);
  EXPECT_TRUE(statusOf(rowNamed(desktop)).hollow);
  EXPECT_EQ(connectOf(rowNamed(desktop)).style, EDButtonGo);
  EXPECT_FALSE(statusOf(rowNamed(projector)).hollow);
  EXPECT_EQ(connectOf(rowNamed(projector)).style, EDButtonQuiet);
  // 4 free above and below the fill; the fill reaches 14 beyond the row on both sides.
  EXPECT_EQ(NSHeight(rowNamed(desktop).frame), NSHeight(rowNamed(projector).frame) + 8);
  EXPECT_EQ(NSWidth(rowNamed(desktop).frame), 337 + 28);

  vm->saved()[1].error = L"错误";
  [win modelChanged];
  EXPECT_TRUE([statusOf(rowNamed(desktop)).text isEqual:@"在线"]);

  vm->saved()[0].needsPairing = true;
  [win modelChanged];
  EXPECT_EQ(connectOf(rowNamed(projector)).style, EDButtonGo);  // 配对 stays filled
  click(connectOf(rowNamed(desktop)));
  EXPECT_EQ(vm->calls, (std::vector<std::string>{"connect 2"}));
  EXPECT_FALSE(statusOf(rowNamed(desktop)).hollow);
}

TEST_F(Online, TheOnlyScreen) {
  SceneOptions scene;
  scene.screens = 1;
  openOnline(L"online", scene);
  EDStatus* status = all<EDStatus>().at(0);
  EXPECT_FALSE(status.hollow);
  EDButton* connect = named<EDButton>(@"连接“客厅投影仪”");
  EXPECT_EQ(connect.style, EDButtonQuiet);
  const NSRect place = connect.frame;
  ready(0);
  EXPECT_TRUE(status.hollow);
  EXPECT_TRUE([status.text isEqual:@"在线，可以直接连接"]);
  EXPECT_EQ(connect.style, EDButtonGo);
  EXPECT_TRUE(NSEqualRects(connect.frame, place))
      << NSStringFromRect(connect.frame).UTF8String << " was " << NSStringFromRect(place).UTF8String;
  EXPECT_TRUE(page().motionRunning);  // the ring
  [page() advance:0.4];
  std::vector<NSView*> rings;
  collect(page(), EDPing.class, rings);
  ASSERT_EQ(rings.size(), 1u);
  EXPECT_GT(static_cast<EDPing*>(rings[0]).scale, 1);
  EXPECT_GT(static_cast<EDPing*>(rings[0]).opacity, 0);
  finish();
  EXPECT_EQ(static_cast<EDPing*>(rings[0]).opacity, 0);
  EXPECT_FALSE(page().motionRunning);
}

TEST_F(Online, ReadyRowsGoFirstAndSlideThere) {
  openOnline();
  nothingReady();
  EXPECT_EQ(names(), (Names{projector.UTF8String, desktop.UTF8String}));
  const CGFloat from = top(desktop);
  ready(1);
  EXPECT_TRUE(page().motionRunning);
  EXPECT_NEAR(top(desktop), from, 0.5);  // still where it was
  [page() advance:0.1];
  const CGFloat between = top(desktop);
  EXPECT_LT(between, from);
  // A state that arrives meanwhile leaves the row on its way.
  [win modelChanged];
  EXPECT_NEAR(top(desktop), between, 0.5);
  // VoiceOver and Tab go in the order shown.
  NSView* canvas = rowNamed(desktop).superview;
  EXPECT_EQ(canvas.subviews.firstObject, rowNamed(desktop));
  [page() advance:0.1];
  EXPECT_EQ(names(), (Names{desktop.UTF8String, projector.UTF8String}));
  EXPECT_EQ(top(desktop), 4);
  EXPECT_TRUE(page().motionRunning);  // the ring spreads on
  EXPECT_GT(ringOpacity(rowNamed(desktop)), 0);
  [page() advance:4.8];
  EXPECT_FALSE(page().motionRunning);
  EXPECT_EQ(ringOpacity(rowNamed(desktop)), 0);
}

TEST_F(Online, TheTimerEndsByItself) {
  openOnline();
  nothingReady();
  ready(1);
  ASSERT_TRUE(page().motionRunning);
  NSDate* limit = [NSDate dateWithTimeIntervalSinceNow:20];
  while (page().motionRunning && limit.timeIntervalSinceNow > 0)
    [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
  EXPECT_FALSE(page().motionRunning);
  EXPECT_EQ(top(desktop), 4);
}

TEST_F(Online, RowsStayWhileThePointerIsOnThem) {
  openOnline();
  nothingReady();
  pointer = over(rowNamed(projector));
  ready(1);
  EXPECT_EQ(names(), (Names{projector.UTF8String, desktop.UTF8String}));
  EXPECT_TRUE(statusOf(rowNamed(desktop)).hollow);  // restyled where it is

  // A screen that comes follows the others, ready or not.
  ScreenInfo added = vm->saved()[1];
  added.id = 3;
  added.name = L"新屏幕";
  vm->saved().push_back(added);
  [win modelChanged];
  EXPECT_EQ(names(), (Names{projector.UTF8String, desktop.UTF8String, "新屏幕"}));
  [page() pointerMoved];  // still on the rows
  EXPECT_EQ(names(), (Names{projector.UTF8String, desktop.UTF8String, "新屏幕"}));

  pointer = [NSValue valueWithPoint:NSMakePoint(200, 300)];  // beside the list
  [page() pointerMoved];
  finish();
  EXPECT_EQ(names(), (Names{desktop.UTF8String, "新屏幕", projector.UTF8String}));
}

TEST_F(Online, LeavingTheWindowSortsToo) {
  openOnline();
  nothingReady();
  pointer = over(rowNamed(projector));
  ready(1);
  EXPECT_EQ(names(), (Names{projector.UTF8String, desktop.UTF8String}));
  pointer = nil;
  [page() pointerMoved];
  finish();
  EXPECT_EQ(names(), (Names{desktop.UTF8String, projector.UTF8String}));
}

TEST_F(Online, ReducedMotionJumpsWithoutATimer) {
  openOnline();
  nothingReady();
  animations = NO;
  ready(1);
  EXPECT_FALSE(page().motionRunning);
  EXPECT_EQ(top(desktop), 4);
  EXPECT_EQ(ringOpacity(rowNamed(desktop)), 0);
}

TEST_F(Online, AHiddenWindowTakesTheNewOrderAtOnce) {
  openOnline();
  nothingReady();
  pointer = over(rowNamed(projector));
  shown = NO;
  ready(1);
  EXPECT_FALSE(page().motionRunning);
  EXPECT_EQ(top(desktop), 4);
}

TEST_F(Online, HidingEndsWhatMoves) {
  openOnline();
  nothingReady();
  ready(1);
  ASSERT_TRUE(page().motionRunning);
  shown = NO;
  [page() advance:0];
  EXPECT_FALSE(page().motionRunning);
  EXPECT_EQ(top(desktop), 4);
  EXPECT_EQ(ringOpacity(rowNamed(desktop)), 0);
}

TEST_F(Online, TheCodeDialogPausesTheRows) {
  openOnline();
  nothingReady();
  ready(1);
  vm->activateNearby(L"1");  // opens the code dialog
  [win modelChanged];
  ASSERT_NE(dialog(), nil);
  EXPECT_FALSE(page().motionRunning);
  vm->closePairDialog();
  [win modelChanged];
  EXPECT_TRUE(page().motionRunning);
}

TEST_F(Online, TwoReadyRowsNeedNoScrolling) {
  openOnline();
  ready(0);
  finish();
  NSScrollView* list = static_cast<NSScrollView*>(ofClass(@"EDList")[0]);
  EXPECT_LE(NSHeight(list.documentView.frame), NSHeight(list.contentView.bounds));
  // The fills are not cut off at the sides.
  for (NSView* r : rows()) EXPECT_TRUE(NSContainsRect(r.superview.bounds, r.frame));
  expectTidy("two ready");
}

TEST_F(Online, ThreeWithTheCardStayTidy) {
  for (const bool longName : {false, true}) {
    MockOptions mock;
    mock.state = L"mixed";
    mock.driver = L"permission";
    SceneOptions scene;
    scene.longName = longName;
    open(mock, scene);
    expectTidy("mixed with the card");
    EXPECT_LE(NSMaxY([named<EDButton>(@"添加屏幕") frame]), 540);
  }
}

}  // namespace

int main(int argc, char** argv) {
  testing::InitGoogleTest(&argc, argv);
  @autoreleasepool {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    return RUN_ALL_TESTS();
  }
}
