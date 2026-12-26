// SPDX-License-Identifier: GPL-3.0-only
// wifidisplay-host (macOS), the switches of host-windows/src/main.cpp:
//   (no arguments)                     the application, with a menu bar icon; closing the window hides it; a
//                                      second start shows the first one's window
//   --autostart                        the same, minimized (开机自动启动)
//   --demo                             with mock data
//   --screenshot <out.png> [--page screens|arrange|connect|about|settings] [--expand-more] [--scale 2]
//                [--low-latency off|on|tip|none]
//                [--gpu n] [--encoder id] [--mbps n] [--window WxH] [--state reconnecting|two|online|mixed|offline]
//                [--screens 0..4] [--case disconnected|online|needs-pairing|reconnecting|error] [--long-name]
//                [--removable] [--nearby all|none] [--address] [--address-error <text>]
//                [--driver permission|reopen|unsupported] [--dialog empty|busy|error] [--digits <typed>]
//                [--dialog-error <text>]
//                                      offscreen rendering of the mock; --live-empty: of the real empty state;
//                                      --page about: the 设置 dialog, on the first page; --expand-more: --page
//                                      settings (画面设置 of a screen); --mbps: move its slider without
//                                      applying; --address: 找不到屏幕？ is open;
//                                      --low-latency: 低延迟模式 of the mock (none, the default: not offered; tip:
//                                      on, with the bubble);
//                                      --driver: the card in the place of the Windows driver card
//   --connect <ip[:port]> [--pair <code>] [--encrypt] [--no-virtual] ... --duration <s>
//                [--encoder id] [--size WxH] [--fps n] [--kbps n]
//                                      connects (--connect may be given twice; the options after it are its
//                                      own), streams for the duration, printing JSON lines, and exits; 0 only
//                                      if every connection streamed and none failed
#import <AppKit/AppKit.h>

#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "ed/host/mac_permissions.h"
#include "ed/host/virtual_display.h"
#import "host_window.h"
#import "status_item.h"
#include "live_host_view_model.h"
#include "mock_scene.h"

using ed::mac::PageId;
using ed::mac::ns;
using ed::mac::ws;

namespace {

struct Options {
  std::wstring screenshot;
  std::wstring page = L"screens";
  std::vector<ed::host::CliConnection> connections;
  ed::host::MockOptions mock;
  bool autostart = false;
  bool badArguments = false;
  bool demo = false;
  bool liveEmpty = false;
  bool address = false;
  ed::host::SceneOptions scene;
  int scale = 1;
  int gpu = -1;          // --gpu <index>: 使用显卡 of the first screen
  std::wstring encoder;  // --encoder <id>
  int duration = 0;
  float mbps = 0;                // --mbps: unapplied slider value of the first screen
  int windowW = 0, windowH = 0;  // --window: screenshot size
  int width = 0, height = 0, fps = 0, kbps = 0;
};

std::string ascii(const std::wstring& text) {  // ids are ASCII
  std::string out;
  for (wchar_t ch : text) out.push_back(ch < 128 ? static_cast<char>(ch) : '?');
  return out;
}

Options parseArgs(int argc, const char* argv[]) {
  Options o;
  std::vector<std::wstring> args;
  for (int i = 1; i < argc; ++i) args.push_back(ws([NSString stringWithUTF8String:argv[i]] ?: @""));
  const auto number = [](const std::wstring& s) { return static_cast<int>(std::wcstol(s.c_str(), nullptr, 10)); };
  for (size_t i = 0; i < args.size(); ++i) {
    const std::wstring& a = args[i];
    const bool more = i + 1 < args.size();
    if (a == L"--screenshot" && more)
      o.screenshot = args[++i];
    else if (a == L"--page" && more)
      o.page = args[++i];
    else if (a == L"--expand-more")
      o.page = L"settings";
    else if (a == L"--scale" && more)
      o.scale = std::max(1, std::min(4, number(args[++i])));
    else if (a == L"--screens" && more)
      o.scene.screens = number(args[++i]);
    else if (a == L"--case" && more)
      o.scene.screenCase = args[++i];
    else if (a == L"--long-name")
      o.scene.longName = true;
    else if (a == L"--removable")
      o.scene.removable = true;
    else if (a == L"--digits" && more)
      o.scene.digits = args[++i];
    else if (a == L"--dialog-error" && more)
      o.scene.dialogError = args[++i];
    else if (a == L"--address")
      o.address = true;
    else if (a == L"--address-error" && more)
      o.scene.addressError = args[++i];
    else if (a == L"--demo")
      o.demo = true;
    else if (a == L"--live-empty")
      o.liveEmpty = true;
    else if (a == L"--gpu" && more)
      o.gpu = number(args[++i]);
    else if (a == L"--encoder" && more)
      o.encoder = args[++i];
    else if (a == L"--mbps" && more)
      o.mbps = std::wcstof(args[++i].c_str(), nullptr);
    else if (a == L"--window" && more) {
      if (std::swscanf(args[++i].c_str(), L"%dx%d", &o.windowW, &o.windowH) != 2) o.windowW = o.windowH = 0;
    } else if (a == L"--connect" && more) {
      o.connections.emplace_back().address = args[++i];
    } else if ((a == L"--pair" || a == L"--encrypt" || a == L"--no-virtual") && o.connections.empty()) {
      o.badArguments = true;
    } else if (a == L"--pair" && more)
      o.connections.back().code = ascii(args[++i]);
    else if (a == L"--encrypt")
      o.connections.back().encrypt = true;
    else if (a == L"--no-virtual")
      o.connections.back().noVirtual = true;
    else if (a == L"--autostart")
      o.autostart = true;
    else if (a == L"--low-latency" && more)
      o.mock.lowLatency = args[++i];
    else if (a == L"--state" && more)
      o.mock.state = args[++i];
    else if (a == L"--driver" && more)
      o.mock.driver = args[++i];
    else if (a == L"--dialog" && more)
      o.mock.dialog = args[++i];
    else if (a == L"--nearby" && more) {
      const std::wstring& kind = args[++i];
      o.mock.allNearby = kind == L"all";
      o.scene.noNearby = kind == L"none";
    }
    else if (a == L"--duration" && more)
      o.duration = number(args[++i]);
    else if (a == L"--size" && more) {
      if (std::swscanf(args[++i].c_str(), L"%dx%d", &o.width, &o.height) != 2) o.width = o.height = -1;
    } else if (a == L"--fps" && more)
      o.fps = number(args[++i]);
    else if (a == L"--kbps" && more)
      o.kbps = number(args[++i]);
  }
  return o;
}

PageId pageFromName(const std::wstring& n) {
  if (n == L"arrange") return PageId::Arrange;
  if (n == L"connect") return PageId::Connect;
  if (n == L"settings") return PageId::Settings;
  return PageId::Screens;
}

// Screenshot setup: writes --gpu / --encoder into the first screen through the view model.
void applyScreenOptions(ed::host::IHostViewModel& vm, const Options& o) {
  auto screens = vm.screens();
  if (screens.empty() || (o.gpu < 0 && o.encoder.empty())) return;
  auto& s = screens.front();
  const auto gpus = vm.gpuChoices();
  if (o.gpu >= 0 && static_cast<size_t>(o.gpu) < gpus.size()) s.advanced.gpu = gpus[static_cast<size_t>(o.gpu)].name;
  if (!o.encoder.empty()) s.advanced.encoder = ed::codec::encoderKindFromId(ascii(o.encoder));
  vm.updateScreen(s);
}

int renderScreenshot(ed::host::IHostViewModel& vm, const Options& opt) {
  EDHostWindow* win = [[EDHostWindow alloc] initWithViewModel:&vm];
  [win showPage:pageFromName(opt.page)];
  if (opt.address) [win expandAddress];
  if (opt.mbps > 0) [win setPendingMbps:opt.mbps];
  if (opt.page == L"about") [win openAppSettings];  // on the first page
  if (opt.mock.lowLatency == L"tip") [win showLowLatencyTip];
  return [win renderToPng:ns(opt.screenshot) width:opt.windowW height:opt.windowH scale:opt.scale] ? 0 : 1;
}

// One application per data directory. The first one holds the lock and listens; a second start posts a
// notification to it and ends.
class SingleInstance {
 public:
  explicit SingleInstance(const std::filesystem::path& dataDir) {
    std::error_code ec;
    std::filesystem::create_directories(dataDir, ec);
    std::filesystem::path dir = std::filesystem::weakly_canonical(dataDir, ec);
    if (ec) dir = dataDir;
    name_ = [NSString stringWithFormat:@"org.extendeddisplay.host.show:%s", dir.c_str()];
    // Not inherited: the program that 重新打开 starts must find the lock free.
    fd_ = ::open((dir / "host.lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    first_ = fd_ < 0 || ::flock(fd_, LOCK_EX | LOCK_NB) == 0;
  }
  ~SingleInstance() {
    if (observer_) [NSDistributedNotificationCenter.defaultCenter removeObserver:observer_];
    if (fd_ >= 0) ::close(fd_);
  }
  SingleInstance(const SingleInstance&) = delete;
  SingleInstance& operator=(const SingleInstance&) = delete;

  bool first() const { return first_; }
  void showOther() const {
    [NSDistributedNotificationCenter.defaultCenter postNotificationName:name_
                                                                 object:nil
                                                               userInfo:nil
                                                     deliverImmediately:YES];
  }
  void listen(void (^show)(void)) {
    observer_ = [NSDistributedNotificationCenter.defaultCenter addObserverForName:name_
                                                                           object:nil
                                                                            queue:NSOperationQueue.mainQueue
                                                                       usingBlock:^(NSNotification*) {
                                                                         show();
                                                                       }];
  }

 private:
  NSString* name_;
  id observer_ = nil;
  int fd_ = -1;
  bool first_ = true;
};

NSMenu* mainMenu() {
  NSMenu* bar = [NSMenu new];
  const auto submenu = [bar](NSString* title) {
    NSMenuItem* holder = [bar addItemWithTitle:title action:nil keyEquivalent:@""];
    NSMenu* menu = [[NSMenu alloc] initWithTitle:title];
    holder.submenu = menu;
    return menu;
  };
  NSMenu* app = submenu(@"无线扩展屏");
  [app addItem:[EDHostWindow appSettingsMenuItem]];
  [app addItem:NSMenuItem.separatorItem];
  [app addItemWithTitle:@"隐藏无线扩展屏" action:@selector(hide:) keyEquivalent:@"h"];
  [app addItemWithTitle:@"隐藏其他" action:@selector(hideOtherApplications:) keyEquivalent:@"h"]
      .keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagOption;
  [app addItemWithTitle:@"全部显示" action:@selector(unhideAllApplications:) keyEquivalent:@""];
  [app addItem:NSMenuItem.separatorItem];
  [app addItemWithTitle:@"退出无线扩展屏" action:@selector(terminate:) keyEquivalent:@"q"];
  NSMenu* edit = submenu(@"编辑");
  [edit addItemWithTitle:@"撤销" action:NSSelectorFromString(@"undo:") keyEquivalent:@"z"];
  [edit addItemWithTitle:@"重做" action:NSSelectorFromString(@"redo:") keyEquivalent:@"Z"];
  [edit addItem:NSMenuItem.separatorItem];
  [edit addItemWithTitle:@"剪切" action:@selector(cut:) keyEquivalent:@"x"];
  [edit addItemWithTitle:@"拷贝" action:@selector(copy:) keyEquivalent:@"c"];
  [edit addItemWithTitle:@"粘贴" action:@selector(paste:) keyEquivalent:@"v"];
  [edit addItemWithTitle:@"全选" action:@selector(selectAll:) keyEquivalent:@"a"];
  NSMenu* window = submenu(@"窗口");
  [window addItemWithTitle:@"最小化" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
  [window addItemWithTitle:@"关闭窗口" action:@selector(performClose:) keyEquivalent:@"w"];
  NSApp.windowsMenu = window;
  return bar;
}

// Ends [NSApp run] so that main() goes on; used by command line runs, which report an exit code.
void stopRunLoop() {
  [NSApp stop:nil];
  [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                      location:NSZeroPoint
                                 modifierFlags:0
                                     timestamp:0
                                  windowNumber:0
                                       context:nil
                                       subtype:0
                                         data1:0
                                         data2:0]
           atStart:YES];
}

}  // namespace

@interface EDAppDelegate : NSObject <NSApplicationDelegate, NSMenuItemValidation>
- (instancetype)initWithOptions:(const Options&)options
                             vm:(ed::host::IHostViewModel*)vm
                           live:(ed::host::LiveHostViewModel*)live
                       instance:(SingleInstance*)instance;
- (void)detach;
@end

@implementation EDAppDelegate {
  const Options* _options;
  ed::host::IHostViewModel* _vm;
  ed::host::LiveHostViewModel* _live;
  SingleInstance* _instance;
  EDHostWindow* _win;
  EDStatusItem* _status;  // a command line run has none
  bool _told;             // the first hiding has been explained
  bool _ending;           // terminate: is at work
}

- (instancetype)initWithOptions:(const Options&)options
                             vm:(ed::host::IHostViewModel*)vm
                           live:(ed::host::LiveHostViewModel*)live
                       instance:(SingleInstance*)instance {
  if (!(self = [super init])) return nil;
  _options = &options;
  _vm = vm;
  _live = live;
  _instance = instance;
  return self;
}

- (void)show:(PageId)page {
  [_win showPage:page];
  [_win open];
}

// ⌘, while the window is hidden and so not in the responder chain.
- (void)showAppSettings:(id)sender {
  [_win showAppSettings:sender];
}

- (BOOL)validateMenuItem:(NSMenuItem*)item {
  return !_win || [_win validateMenuItem:item];
}

- (void)setUpStatusItem {
  __weak EDAppDelegate* weak = self;
  ed::host::IHostViewModel* vm = _vm;
  _status = [[EDStatusItem alloc]
      initWithDisplays:[vm] { return vm->onlineDisplays(); }
                  open:[weak] {
                    if (EDAppDelegate* me = weak) [me->_win open];
                  }
               connect:[weak, vm](const std::wstring& id) {
                 const auto next = vm->connectOnline(id);
                 if (next == ed::host::QuickConnect::ShowScreens) [weak show:PageId::Screens];
                 if (next == ed::host::QuickConnect::ShowConnect) [weak show:PageId::Connect];
               }];
  vm->onQuickFailure = [weak](const ed::host::QuickFailure& failure) {
    EDAppDelegate* me = weak;
    if (!me) return;
    const PageId page = failure.saved ? PageId::Screens : PageId::Connect;
    if (failure.needsCode) return [me show:page];
    const auto show = [weak, page] { [weak show:page]; };
    [me->_status notify:[NSString stringWithFormat:@"没有连上“%@”", ns(failure.name)]
                   text:ns(failure.message)
                  click:show
                refused:show];
  };
  _win.hidesOnClose = YES;
  _win.onHidden = ^{
    [weak explainHiding];
  };
}

- (void)explainHiding {
  if (_told) return;
  _told = true;
  __weak EDAppDelegate* weak = self;
  [_status notify:@"无线扩展屏还在运行"
             text:@"窗口已关闭，程序仍在菜单栏中。点菜单栏图标可以重新打开，要退出请选“退出”"
            click:[weak] {
              if (EDAppDelegate* me = weak) [me->_win open];
            }
          refused:nullptr];
}

- (void)applicationDidFinishLaunching:(NSNotification*)note {
  const bool cli = !_options->connections.empty();
  _win = [[EDHostWindow alloc] initWithViewModel:_vm];
  __weak EDAppDelegate* weak = self;
  if (!cli) {
    [self setUpStatusItem];
    _vm->setBackgroundBrowsing(true);
  } else {
    _win.onClosed = ^{
      stopRunLoop();
    };
  }
  EDHostWindow* win = _win;
  _vm->onChanged = [win] { [win modelChanged]; };
  _vm->onConnected = [win] { [win followPage:PageId::Screens]; };
  [_win modelChanged];  // what happened before the window was there
  if (_instance)
    _instance->listen(^{
      if (EDAppDelegate* me = weak) [me->_win open];
    });

  // Started by 开机自动启动 (a login item gets no arguments) or with --autostart.
  NSAppleEventDescriptor* launch = NSAppleEventManager.sharedAppleEventManager.currentAppleEvent;
  const bool atLogin =
      launch.eventID == kAEOpenApplication &&
      [launch paramDescriptorForKeyword:keyAEPropData].enumCodeValue == keyAELaunchedAsLogInItem;
  if (cli) {
    [_win.window orderFront:nil];  // a test run does not take the focus
    [self connectCommandLine];
  } else if (_options->autostart || atLogin) {
    [_win.window orderFront:nil];
    [_win.window miniaturize:nil];
  } else {
    [_win open];
  }
}

- (void)connectCommandLine {
  const Options& opt = *_options;
  ed::host::StreamOverrides overrides;
  if (!opt.encoder.empty()) overrides.encoder = ed::codec::encoderKindFromId(ascii(opt.encoder));
  if (opt.width > 0 && opt.height > 0) {
    overrides.width = opt.width;
    overrides.height = opt.height;
  }
  if (opt.fps > 0) overrides.fps = opt.fps;
  if (opt.kbps > 0) overrides.kbps = opt.kbps;
  [_win showPage:PageId::Screens];
  _live->connectCommandLine(opt.connections, overrides);
  [NSTimer scheduledTimerWithTimeInterval:opt.duration
                                  repeats:NO
                                    block:^(NSTimer*) {
                                      stopRunLoop();
                                    }];
}

// Dock icon, or opening the running app again.
- (BOOL)applicationShouldHandleReopen:(NSApplication*)app hasVisibleWindows:(BOOL)visible {
  [_win open];
  return NO;
}

// ⌘Q, 退出, a signal and logging out all pass here.
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)app {
  if (!_options->connections.empty()) {
    stopRunLoop();
    return NSTerminateCancel;
  }
  // The process ends inside terminate:, so the complete shutdown happens here: Bye, virtual screens removed.
  if (_ending) return NSTerminateCancel;  // a second signal while the run loop runs below
  _ending = true;
  [self detach];
  ed::host::endVirtualDisplayWaits();
  if (_live) _live->shutdown();
  return NSTerminateNow;
}

- (void)detach {
  _vm->onChanged = nullptr;
  _vm->onConnected = nullptr;
  _vm->onQuickFailure = nullptr;
  [_status remove];
}
@end

int main(int argc, const char* argv[]) {
  // Keys, the trust store and the logs: files 0600, directories 0700 (section 3.4).
  umask(077);
  @autoreleasepool {
    // The program asks itself in a new process whether screen recording has been allowed meanwhile.
    if (argc == 2 && std::string_view(argv[1]) == "--check-screen-capture")
      return ed::host::screenCaptureAllowed() ? 0 : 1;
    const Options opt = parseArgs(argc, argv);
    const bool cli = !opt.connections.empty();
    if (opt.badArguments || (cli && (opt.duration <= 0 || opt.width < 0))) {
      std::fputs(
          "usage: wifidisplay-host --connect <ip[:port]> [--pair <code>] [--encrypt] [--no-virtual] [--connect ...] "
          "--duration <s> [--encoder id] [--size WxH] [--fps n] [--kbps n]\n",
          stderr);
      return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    [NSApplication sharedApplication];

    if (!opt.screenshot.empty()) {
      // Offscreen rendering, no window shown and no Dock icon.
      [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
      if (opt.liveEmpty) {
        ed::host::LiveHostViewModel vm({ed::host::dataDirectory(), false});
        return renderScreenshot(vm, opt);
      }
      ed::host::SceneViewModel vm(opt.mock, opt.scene);
      applyScreenOptions(vm, opt);
      return renderScreenshot(vm, opt);
    }

    const bool demo = opt.demo && !cli;
    std::unique_ptr<SingleInstance> instance;
    if (!demo) {
      instance = std::make_unique<SingleInstance>(ed::host::dataDirectory());
      if (!instance->first()) {
        if (cli)
          std::fputs("wifidisplay-host is already running with this data directory\n", stderr);
        else
          instance->showOther();
        return cli ? 1 : 0;
      }
    }
    std::unique_ptr<ed::host::IHostViewModel> vm;
    ed::host::LiveHostViewModel* live = nullptr;
    if (demo) {
      vm = std::make_unique<ed::host::MockHostViewModel>(opt.mock);
    } else {
      auto model = std::make_unique<ed::host::LiveHostViewModel>(
          ed::host::LiveHostViewModel::Options{ed::host::dataDirectory(), true, cli});
      live = model.get();
      vm = std::move(model);
    }

    [NSApp setActivationPolicy:cli ? NSApplicationActivationPolicyAccessory : NSApplicationActivationPolicyRegular];
    NSApp.mainMenu = mainMenu();
    EDAppDelegate* delegate = [[EDAppDelegate alloc] initWithOptions:opt
                                                                  vm:vm.get()
                                                                live:live
                                                            instance:instance.get()];
    NSApp.delegate = delegate;

    // SIGTERM and SIGINT take the same way out as 退出.
    NSMutableArray* sources = [NSMutableArray new];
    for (const int number : {SIGTERM, SIGINT}) {
      signal(number, SIG_IGN);
      dispatch_source_t source =
          dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, static_cast<uintptr_t>(number), 0,
                                 dispatch_get_main_queue());
      dispatch_source_set_event_handler(source, ^{
        [NSApp terminate:nil];
      });
      dispatch_resume(source);
      [sources addObject:source];
    }

    [NSApp run];

    // Only command line runs get here: terminate: ends the process itself.
    [delegate detach];
    int result = 0;
    if (live) {
      ed::host::endVirtualDisplayWaits();
      live->shutdown();  // says Bye, removes the virtual screens
      if (cli) result = live->commandLineSucceeded() ? 0 : 1;
    }
    return result;
  }
}
