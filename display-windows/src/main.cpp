// SPDX-License-Identifier: GPL-3.0-only
#include <windows.h>

#include <shellapi.h>

#include <cstdlib>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

#include "display_window.h"
#include "live_display_view_model.h"
#include "live_runtime.h"
#include "mock_display_view_model.h"

namespace {

struct Options {
  std::wstring screenshot;
  // --screenshot: pairing | paired-waiting | connected | settings (mockups v6/01~04);
  // locked | preparing | no-network | not-listening | notice (other states, several addresses) | unpair-confirm;
  // long-names (the longest names, waiting); unpaired-live and unpaired are the same as pairing;
  // runtime (mockup v6/06, mock data).
  std::wstring page = L"pairing";
  bool autostart = false;               // --autostart: started with Windows, stay minimized
  std::wstring startPage = L"config";   // interactive: config | runtime
  bool noDebug = false;
  int windowW = 0, windowH = 0;         // --screenshot: --window WxH
  std::wstring decoder;                 // --screenshot: --decoder <id>
  bool demo = false;                    // mock data instead of the real receiver
  ed::display::LiveOptions live;        // --port, --windowed, --duration <seconds>
};

Options parseArgs() {
  Options o;
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return o;
  for (int i = 1; i < argc; ++i) {
    std::wstring a = argv[i];
    if (a == L"--screenshot" && i + 1 < argc)
      o.screenshot = argv[++i];
    else if (a == L"--page" && i + 1 < argc)
      o.page = argv[++i];
    else if (a == L"--start-page" && i + 1 < argc)
      o.startPage = argv[++i];
    else if (a == L"--no-debug")
      o.noDebug = true;
    else if (a == L"--window" && i + 1 < argc) {
      if (swscanf_s(argv[++i], L"%dx%d", &o.windowW, &o.windowH) != 2) o.windowW = o.windowH = 0;
    } else if (a == L"--decoder" && i + 1 < argc)
      o.decoder = argv[++i];
    else if (a == L"--demo")
      o.demo = true;
    else if (a == L"--autostart")
      o.autostart = true;
    else if (a == L"--windowed")
      o.live.windowed = true;
    else if (a == L"--port" && i + 1 < argc) {
      const long port = std::wcstol(argv[++i], nullptr, 10);
      if (port >= 0 && port <= 65535) o.live.port = static_cast<std::uint16_t>(port);
    } else if (a == L"--duration" && i + 1 < argc) {
      const long seconds = std::wcstol(argv[++i], nullptr, 10);
      if (seconds > 0 && seconds <= 86400) o.live.durationSeconds = static_cast<int>(seconds);
    }
  }
  LocalFree(argv);
  return o;
}

int renderScreenshot(ed::display::DisplayWindow& win, const Options& opt) {
  if (opt.windowW > 0 && opt.windowH > 0)
    win.setRenderSize(static_cast<float>(opt.windowW), static_cast<float>(opt.windowH));
  return win.renderToPng(opt.screenshot) ? 0 : 1;
}

// --noDebug and --decoder of the screenshots and the demo.
void applyOptions(ed::display::IDisplayViewModel& vm, const Options& opt) {
  auto s = vm.settings();
  if (opt.noDebug) s.showDebug = false;
  if (!opt.decoder.empty()) {
    std::string id;  // ids are ASCII
    for (wchar_t ch : opt.decoder) id.push_back(ch < 128 ? static_cast<char>(ch) : '?');
    s.decoder = ed::codec::sanitizeDecoder(ed::codec::decoderKindFromId(id), vm.gpuChoices().size() > 1);
  }
  vm.setSettings(s);
}

// A state of the real Display with the data of the mockups; nothing is read from or written to disk or the registry.
int renderLiveScreenshot(const Options& opt) {
  using namespace ed::display;
  LiveDisplayViewModel vm{std::filesystem::path{}};
  auto s = vm.settings();
  const bool longNames = opt.page == L"long-names";
  s.deviceName = longNames ? std::wstring(L"二楼走廊尽头儿童游戏室里靠窗的那台大屏幕电视机") : L"客厅电视";
  vm.setSettings(s);
  applyOptions(vm, opt);
  const std::wstring& page = opt.page;
  LiveInfo info;
  info.addresses = {L"192.168.1.23"};
  bool paired = page == L"paired-waiting" || page == L"connected" || page == L"preparing" || page == L"settings" ||
                page == L"unpair-confirm" || longNames;
  if (page == L"connected" || page == L"preparing") {
    info.state = page == L"connected" ? LiveInfo::State::Connected : LiveInfo::State::Preparing;
    info.hostName = L"书房电脑";
    info.hostAddress = L"192.168.1.10";
  } else if (page == L"no-network") {
    info.state = LiveInfo::State::NoNetwork;
    info.addresses.clear();
  } else if (page == L"not-listening") {
    info.state = LiveInfo::State::NotListening;
  } else if (page == L"notice" || longNames) {
    info.addresses = {L"192.168.100.123:47800", L"172.16.200.201:47800", L"10.100.100.100:47800"};
    info.notice = L"上一次连接中断了：网络不稳定，长时间没有收到电脑发来的画面，请检查两台设备的网络后再试";
  }
  PairingInfo pairing;
  pairing.code = L"482913";
  pairing.secondsLeft = 118;
  pairing.ringFraction = 0.85f;
  if (page == L"locked") {
    pairing = {};
    pairing.lockSeconds = 47;
  }
  vm.setLive(info);
  const std::wstring computer =
      longNames ? L"三楼书房靠窗那张桌子上用来剪辑家庭录像的旧台式电脑（备用机，请不要关机）" : L"书房电脑";
  if (paired)
    vm.setPairing(true, {computer, L"1 小时 24 分前"}, {});
  else
    vm.setPairing(false, {}, pairing);
  DisplayWindow win(vm);
  if (page == L"settings")
    win.openSettings();
  else if (page == L"unpair-confirm")
    win.openUnpairConfirm();
  return renderScreenshot(win, opt);
}

// ------------------------------------------------------------------------------ single instance
// One instance per data directory: the mutex name and a window property carry a hash of it.
const wchar_t* const kInstanceProperty = L"ExtendedDisplay.Display.Instance";

ULONG_PTR directoryHash(const std::filesystem::path& directory) {
  std::error_code error;
  std::wstring text = std::filesystem::absolute(directory, error).lexically_normal().wstring();
  if (error) text = directory.wstring();
  while (text.size() > 3 && (text.back() == L'\\' || text.back() == L'/')) text.pop_back();
  CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
  std::uint64_t h = 1469598103934665603ull;  // FNV-1a
  for (const wchar_t c : text) h = (h ^ static_cast<std::uint64_t>(c)) * 1099511628211ull;
  return static_cast<ULONG_PTR>(h ? h : 1);
}

struct Search {
  ULONG_PTR hash;
  HWND found;
};

BOOL CALLBACK findInstance(HWND window, LPARAM parameter) {
  auto* search = reinterpret_cast<Search*>(parameter);
  if (reinterpret_cast<ULONG_PTR>(GetPropW(window, kInstanceProperty)) != search->hash) return TRUE;
  search->found = window;
  return FALSE;
}

// A second start asks a window hidden in the tray to show itself.
UINT showMessage() { return RegisterWindowMessageW(L"ExtendedDisplay.Display.Show"); }

// Closing hides the window; the icon opens it again or ends the program.
void setUpTray(ed::ui::TrayIcon& tray, ed::display::DisplayWindow& win) {
  tray.onOpen = [&win] { win.open(); };
  tray.onMenu = [&win] {
    return std::vector<ed::ui::MenuItem>{
        {.text = L"打开主界面", .onClick = [&win] { win.open(); }, .isDefault = true},
        {.separator = true},
        // The same way out as ever: WM_CLOSE really closes.
        {.text = L"退出", .onClick = [&win] {
           if (win.hwnd()) PostMessageW(win.hwnd(), WM_CLOSE, 0, 0);
         }}};
  };
  win.setTray(&tray);
}

void showOtherInstance(ULONG_PTR hash) {
  Search search{hash, nullptr};
  // The other one may still be starting.
  for (int i = 0; i < 30 && !search.found; ++i) {
    EnumWindows(&findInstance, reinterpret_cast<LPARAM>(&search));
    if (!search.found) Sleep(100);
  }
  if (!search.found) return;
  if (!IsWindowVisible(search.found)) {
    AllowSetForegroundWindow(ASFW_ANY);
    PostMessageW(search.found, showMessage(), 0, 0);
    return;
  }
  ShowWindowAsync(search.found, IsIconic(search.found) ? SW_RESTORE : SW_SHOW);
  SetForegroundWindow(search.found);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int showCmd) {
  using ed::display::DisplayWindow;
  Options opt = parseArgs();

  if (!opt.screenshot.empty() && opt.page != L"runtime") return renderLiveScreenshot(opt);

  if (!opt.screenshot.empty()) {
    // Offscreen rendering at 96 DPI: deterministic mockup values, no window shown, timers never started.
    ed::display::MockDisplayViewModel vm(true);
    applyOptions(vm, opt);
    DisplayWindow win(vm);
    win.setTitleBarHidden(true);  // mockup v6/06 shows the picture with just the 1 px border
    // Smaller than full screen: the windowed picture of mockup v6/06, with its hint text.
    win.runtimeView().setWindowed(opt.windowW == 0 || opt.windowW < 1100);
    win.showView(DisplayWindow::View::Runtime);
    return renderScreenshot(win, opt);
  }

  ed::ui::dpi::enablePerMonitorAwareness();
  if (!opt.demo) {
    const auto directory = ed::display::dataDirectory();
    const ULONG_PTR instance = directoryHash(directory);
    wchar_t mutexName[64];
    swprintf_s(mutexName, L"Local\\ExtendedDisplay.Display.%016llx", static_cast<unsigned long long>(instance));
    // Held until the process ends.
    const HANDLE mutex = CreateMutexW(nullptr, FALSE, mutexName);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
      if (!opt.autostart) showOtherInstance(instance);
      return opt.live.durationSeconds > 0 ? 2 : 0;
    }
    ed::display::LiveDisplayViewModel vm(directory);
    if (opt.noDebug) {
      auto s = vm.settings();
      s.showDebug = false;
      vm.setSettings(s);
    }
    DisplayWindow win(vm);
    if (!win.create(inst)) {
      MessageBoxW(nullptr, L"无法创建窗口（需要 Direct2D 支持）。", L"无线扩展屏", MB_OK | MB_ICONERROR);
      return 1;
    }
    SetPropW(win.hwnd(), kInstanceProperty, reinterpret_cast<HANDLE>(instance));
    win.setShowMessage(showMessage());
    std::unique_ptr<ed::ui::TrayIcon> tray;  // a --duration run has none
    if (opt.live.durationSeconds == 0) {
      tray = std::make_unique<ed::ui::TrayIcon>(inst, L"无线扩展屏 · 显示端");
      setUpTray(*tray, win);
    }
    ed::display::LiveRuntime runtime(win, vm, opt.live);
    win.onClosing = [&runtime, &win] {
      if (!runtime.shutdown()) return false;
      RemovePropW(win.hwnd(), kInstanceProperty);
      return true;
    };
    win.startLive();
    if (!runtime.start(inst)) return 1;
    win.show(opt.autostart                  ? SW_SHOWMINNOACTIVE
             : opt.live.durationSeconds > 0 ? SW_SHOWNOACTIVATE
                                            : showCmd);
    const int code = ed::ui::Window::runMessageLoop();
    win.setTray(nullptr);
    tray.reset();
    runtime.shutdown();
    win.onClosing = nullptr;
    if (opt.live.durationSeconds > 0) return runtime.presentedAny() ? 0 : 1;
    return code;
  }
  ed::display::MockDisplayViewModel vm(false);
  applyOptions(vm, opt);
  DisplayWindow win(vm);
  if (!win.create(inst)) {
    MessageBoxW(nullptr, L"无法创建窗口（需要 Direct2D 支持）。", L"无线扩展屏", MB_OK | MB_ICONERROR);
    return 1;
  }
  ed::ui::TrayIcon tray(inst, L"无线扩展屏 · 显示端");
  setUpTray(tray, win);
  win.startLive();
  win.show(showCmd);
  if (opt.startPage == L"runtime") win.enterRuntime();
  return ed::ui::Window::runMessageLoop();
}
