// SPDX-License-Identifier: GPL-3.0-only
// wifidisplay-host
//   (no arguments)                     the application, with a tray icon; closing the window hides it there; a
//                                      second start shows the first one's window
//   --autostart                        the same, minimized (开机自动启动)
//   --demo                             with mock data
//   --screenshot <out.png> [--page screens|arrange|connect|settings] [--expand-more] [--gpu n] [--encoder id]
//                [--mbps n] [--window WxH] [--state reconnecting|error|two|none|online|mixed|offline] [--nearby all]
//                [--driver missing|installing|failed|restart|refused|broken|update|modes] [--dialog empty|busy|error]
//                [--low-latency off|on|tip|none]
//                                      offscreen rendering of the mock; --live-empty: of the real empty state;
//                                      --expand-more, --mbps: the first screen's dialog; --mbps moves its
//                                      slider without applying; about is the same as settings; --low-latency
//                                      (also with --demo): the switch off or on, on with its bubble, or not offered
//   --connect <ip[:port]> [--pair <code>] [--encrypt] [--no-virtual] ... --duration <s>
//                [--encoder id] [--size WxH] [--fps n] [--kbps n]
//                                      connects (--connect may be given twice; the options after it are its
//                                      own), streams for the duration, printing JSON lines, and exits; 0 only
//                                      if every connection streamed and none failed
#include <windows.h>

#include <shellapi.h>

#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "host_window.h"
#include "live_host_view_model.h"
#include "mock_host_view_model.h"
#include "tray_menu.h"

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
  bool expandMore = false;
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

Options parseArgs() {
  Options o;
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return o;
  for (int i = 1; i < argc; ++i) {
    std::wstring a = argv[i];
    const bool more = i + 1 < argc;
    if (a == L"--screenshot" && more)
      o.screenshot = argv[++i];
    else if (a == L"--page" && more)
      o.page = argv[++i];
    else if (a == L"--expand-more")
      o.expandMore = true;
    else if (a == L"--demo")
      o.demo = true;
    else if (a == L"--live-empty")
      o.liveEmpty = true;
    else if (a == L"--gpu" && more)
      o.gpu = _wtoi(argv[++i]);
    else if (a == L"--encoder" && more)
      o.encoder = argv[++i];
    else if (a == L"--mbps" && more)
      o.mbps = static_cast<float>(_wtof(argv[++i]));
    else if (a == L"--window" && more) {
      if (swscanf_s(argv[++i], L"%dx%d", &o.windowW, &o.windowH) != 2) o.windowW = o.windowH = 0;
    } else if (a == L"--connect" && more) {
      o.connections.push_back({argv[++i]});
    } else if ((a == L"--pair" || a == L"--encrypt" || a == L"--no-virtual") && o.connections.empty()) {
      o.badArguments = true;
    } else if (a == L"--pair" && more)
      o.connections.back().code = ascii(argv[++i]);
    else if (a == L"--encrypt")
      o.connections.back().encrypt = true;
    else if (a == L"--no-virtual")
      o.connections.back().noVirtual = true;
    else if (a == L"--autostart")
      o.autostart = true;
    else if (a == L"--state" && more)
      o.mock.state = argv[++i];
    else if (a == L"--driver" && more)
      o.mock.driver = argv[++i];
    else if (a == L"--dialog" && more)
      o.mock.dialog = argv[++i];
    else if (a == L"--low-latency" && more)
      o.mock.lowLatency = argv[++i];
    else if (a == L"--nearby" && more)
      o.mock.allNearby = std::wstring(argv[++i]) == L"all";
    else if (a == L"--duration" && more)
      o.duration = _wtoi(argv[++i]);
    else if (a == L"--size" && more) {
      if (swscanf_s(argv[++i], L"%dx%d", &o.width, &o.height) != 2) o.width = o.height = -1;
    } else if (a == L"--fps" && more)
      o.fps = _wtoi(argv[++i]);
    else if (a == L"--kbps" && more)
      o.kbps = _wtoi(argv[++i]);
  }
  LocalFree(argv);
  return o;
}

ed::host::PageId pageFromName(const std::wstring& n) {
  using ed::host::PageId;
  if (n == L"arrange") return PageId::Arrange;
  if (n == L"connect") return PageId::Connect;
  return PageId::Screens;
}


// Screenshot setup: writes --gpu / --encoder into the first screen through the view model.
void applyScreenOptions(ed::host::IHostViewModel& vm, const Options& o) {
  auto screens = vm.screens();
  if (screens.empty() || (o.gpu < 0 && o.encoder.empty())) return;
  auto& s = screens.front();
  const auto gpus = vm.gpuChoices();
  size_t index = 0;
  for (size_t i = 0; i < gpus.size(); ++i)
    if (gpus[i].name == s.advanced.gpu) index = i;
  if (o.gpu >= 0 && static_cast<size_t>(o.gpu) < gpus.size()) {
    index = static_cast<size_t>(o.gpu);
    s.advanced.gpu = gpus[index].name;
  }
  if (!o.encoder.empty()) s.advanced.encoder = ed::codec::encoderKindFromId(ascii(o.encoder));
  s.advanced.encoder = ed::codec::sanitizeEncoder(s.advanced.encoder, ed::host::vendorsFor(gpus, index));
  vm.updateScreen(s);
}

int renderScreenshot(ed::host::IHostViewModel& vm, const Options& opt) {
  ed::host::HostWindow win(vm);
  if (opt.windowW > 0 && opt.windowH > 0)
    win.setRenderSize(static_cast<float>(opt.windowW), static_cast<float>(opt.windowH));
  win.showPage(pageFromName(opt.page));
  if (opt.page == L"settings" || opt.page == L"about") {
    win.openSettings();
    if (opt.mock.lowLatency == L"tip") win.showLowLatencyTip();
  }
  if (opt.expandMore) win.openFirstScreen();
  if (opt.mbps > 0) win.setPendingMbps(opt.mbps);
  return win.renderToPng(opt.screenshot) ? 0 : 1;
}

// Closing hides the window; the icon's menu opens it, connects a display or ends the program.
void setUpTray(ed::ui::TrayIcon& tray, ed::host::HostWindow& win, ed::host::IHostViewModel& vm) {
  using ed::host::PageId;
  const auto show = [&win](PageId page) {
    win.closeDialogs();
    win.showPage(page);
    win.open();
  };
  tray.onOpen = [&win] { win.open(); };
  tray.onMenu = [&win, &vm, show] {
    return ed::host::hostTrayMenu(
        vm.onlineDisplays(), [&win] { win.open(); },
        [&win, &vm, show](const std::wstring& id) {
          if (!win.hwnd()) return;  // closed while the menu was open
          const auto next = vm.connectOnline(id);
          if (next == ed::host::QuickConnect::ShowScreens) show(PageId::Screens);
          if (next == ed::host::QuickConnect::ShowConnect) show(PageId::Connect);
        },
        // The same way out as ever: WM_CLOSE really closes.
        [&win] {
          if (win.hwnd()) PostMessageW(win.hwnd(), WM_CLOSE, 0, 0);
        });
  };
  vm.onQuickFailure = [&tray, show](const ed::host::QuickFailure& failure) {
    const PageId page = failure.saved ? PageId::Screens : PageId::Connect;
    if (failure.needsCode) return show(page);
    tray.balloon(L"没有连上“" + failure.name + L"”", failure.message, [show, page] { show(page); });
  };
  win.setTray(&tray);
}

// One application per data directory. The first one owns the mutex and watches the event; a second start
// signals it and ends.
class SingleInstance {
 public:
  explicit SingleInstance(const std::filesystem::path& dataDir) {
    std::error_code ec;
    std::wstring dir = std::filesystem::weakly_canonical(dataDir, ec).wstring();
    if (ec) dir = dataDir.wstring();
    std::uint64_t hash = 14695981039346656037ull;  // FNV-1a
    for (const wchar_t ch : dir) hash = (hash ^ std::towlower(ch)) * 1099511628211ull;
    const std::wstring name = L"Local\\ExtendedDisplayHost-" + std::to_wstring(hash);
    show_ = CreateEventW(nullptr, FALSE, FALSE, (name + L"-show").c_str());
    mutex_ = CreateMutexW(nullptr, FALSE, name.c_str());
    first_ = !mutex_ || GetLastError() != ERROR_ALREADY_EXISTS;
  }
  ~SingleInstance() {
    if (mutex_) CloseHandle(mutex_);
    if (show_) CloseHandle(show_);
  }
  SingleInstance(const SingleInstance&) = delete;
  SingleInstance& operator=(const SingleInstance&) = delete;

  bool first() const { return first_; }
  void showOther() const {
    AllowSetForegroundWindow(ASFW_ANY);
    if (show_) SetEvent(show_);
  }
  bool showRequested() const { return show_ && WaitForSingleObject(show_, 0) == WAIT_OBJECT_0; }

 private:
  HANDLE show_ = nullptr, mutex_ = nullptr;
  bool first_ = true;
};

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int showCmd) {
  const Options opt = parseArgs();
  const bool cli = !opt.connections.empty();
  if (opt.badArguments || (cli && (opt.duration <= 0 || opt.width < 0))) {
    std::fputs(
        "usage: wifidisplay-host --connect <ip[:port]> [--pair <code>] [--encrypt] [--no-virtual] [--connect ...] "
        "--duration <s> [--encoder id] [--size WxH] [--fps n] [--kbps n]\n",
        stderr);
    return 2;
  }

  if (!opt.screenshot.empty()) {
    // Offscreen rendering at 96 DPI, no window shown.
    if (opt.liveEmpty) {
      ed::ui::dpi::enablePerMonitorAwareness();  // for the real size of the primary screen
      ed::host::LiveHostViewModel vm({ed::host::dataDirectory(), false});
      return renderScreenshot(vm, opt);
    }
    ed::host::MockHostViewModel vm(opt.mock);
    applyScreenOptions(vm, opt);
    return renderScreenshot(vm, opt);
  }

  ed::ui::dpi::enablePerMonitorAwareness();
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

  int result = 0;
  {
    ed::host::HostWindow win(*vm);
    if (!win.create(inst)) {
      if (!cli) MessageBoxW(nullptr, L"无法创建窗口（需要 Direct2D 支持）。", L"无线扩展屏", MB_OK | MB_ICONERROR);
      return 1;
    }
    std::unique_ptr<ed::ui::TrayIcon> tray;  // a command line run has none
    if (!cli) {
      tray = std::make_unique<ed::ui::TrayIcon>(inst, L"无线扩展屏 · 电脑端");
      setUpTray(*tray, win, *vm);
      vm->setBackgroundBrowsing(true);
    }
    vm->onChanged = [&win] { win.onModelChanged(); };
    vm->onConnected = [&win] { win.showPage(ed::host::PageId::Screens); };
    win.onModelChanged();  // what happened before the window was there
    if (instance) {
      win.setTimer(250, [&win, one = instance.get()] {
        if (one->showRequested()) win.open();
      });
    }
    // A test run does not take the focus; an automatic start stays in the task bar.
    win.show(cli ? SW_SHOWNOACTIVATE : opt.autostart ? SW_SHOWMINNOACTIVE : showCmd);
    if (cli) {
      ed::host::StreamOverrides overrides;
      if (!opt.encoder.empty()) overrides.encoder = ed::codec::encoderKindFromId(ascii(opt.encoder));
      if (opt.width > 0 && opt.height > 0) {
        overrides.width = opt.width;
        overrides.height = opt.height;
      }
      if (opt.fps > 0) overrides.fps = opt.fps;
      if (opt.kbps > 0) overrides.kbps = opt.kbps;
      win.showPage(ed::host::PageId::Screens);
      live->connectCommandLine(opt.connections, overrides);
      win.setTimer(static_cast<UINT>(opt.duration) * 1000, [&win] { DestroyWindow(win.hwnd()); });
    }
    ed::ui::Window::runMessageLoop();
    vm->onChanged = nullptr;
    vm->onConnected = nullptr;
    vm->onQuickFailure = nullptr;
    win.setTray(nullptr);
  }
  if (live) {
    live->shutdown();  // says Bye, removes the virtual screens
    if (cli) result = live->commandLineSucceeded() ? 0 : 1;
  }
  return result;
}
