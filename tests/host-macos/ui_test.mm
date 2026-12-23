// SPDX-License-Identifier: GPL-3.0-only
// The Host window with a recording mock view model, driven by synthetic events and accessibility actions.
// The window is never ordered front, nothing is read from or written to the user's clipboard or login items.
#import <AppKit/AppKit.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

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
  bool connectBusy = false;
  bool connectVisible = false;
  bool addressNeedsCode = false;
  bool silentAboutCodes = false;  // the dialog stays as it is after a code
  bool closeOnCode = false;       // the dialog is closed from inside submitCode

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
  // Nothing of the page lies on something else or outside the window.
  void expectTidy(const char* what) {
    std::vector<NSView*> found;
    for (NSString* name in @[ @"EDLabel", @"EDStatus", @"EDControl" ])
      collect(win.window.contentView, NSClassFromString(name), found);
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
      @[ @"EDScreensPage", @"EDArrangePage", @"EDConnectPage", @"EDAboutPage", @"EDSettingsPage" ];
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
  press(@"关于");
  expectPage(PageId::About);
  escape();
  expectPage(PageId::Screens);
  press(@"“书房平板”的画面设置");
  expectPage(PageId::Settings);
  EXPECT_TRUE(shows(@"书房平板"));
  escape();
  expectPage(PageId::Screens);
  escape();  // nowhere further back
  expectPage(PageId::Screens);
  [named<EDButton>(@"关于") accessibilityPerformPress];  // returns NO for a button that did act
  expectPage(PageId::About);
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
  [win showPage:PageId::About];
  expectTidy("about");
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
  EDButton* about = named<EDButton>(@"关于");
  EXPECT_EQ(hit(centre(about)), about);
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
  const NSPoint about = centre(named<EDButton>(@"关于"));
  const NSPoint card = centre(named<EDControl>(@"配对“会议室投影”"));
  openDialog();
  EXPECT_EQ(named<EDButton>(@"关于"), nil);
  EXPECT_FALSE([hit(about) isKindOfClass:NSButton.class]);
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
  press(@"关于");  // the window is free again
  EXPECT_EQ(win.page, PageId::About);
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
  ASSERT_NE(std::find(behind.begin(), behind.end(), "关于"), behind.end());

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
  press(@"关于");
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

}  // namespace

int main(int argc, char** argv) {
  testing::InitGoogleTest(&argc, argv);
  @autoreleasepool {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    return RUN_ALL_TESTS();
  }
}
