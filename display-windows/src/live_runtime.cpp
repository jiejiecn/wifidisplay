// SPDX-License-Identifier: GPL-3.0-only
#include "live_runtime.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <ctime>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "ed/display/session.h"
#include "ed/log/log.h"
#include "ed/net/clock.h"
#include "ed/net/local_addresses.h"
#include "ed/util/json_file.h"

namespace ed::display {
namespace {

constexpr UINT kSessionMessage = WM_APP + 1;
constexpr UINT_PTR kCursorTimer = 1;
constexpr ULONGLONG kCursorHideMs = 3000;
constexpr std::uint16_t kDefaultPort = 47800;
// A computer that reconnects has this long to start the new picture before the view is left.
constexpr ULONGLONG kReplaceGraceMs = 5000;
const wchar_t* kVideoClass = L"EdDisplayVideoWindow";

std::wstring endedText(EndReason reason) {
  switch (reason) {
    case EndReason::HostLeft:
      return L"电脑已结束连接";
    case EndReason::ConnectionLost:
      return L"网络连接中断了";
    case EndReason::Timeout:
      return L"很久没有收到电脑的消息，连接已断开";
    case EndReason::VersionMismatch:
      return L"两边软件版本不一致，请更新后再连接";
    case EndReason::ProtocolError:
      return L"连接出错，已断开";
    case EndReason::DecoderFailed:
      return L"这台设备无法解码画面";
    case EndReason::MediaFailed:
      return L"无法接收画面数据";
    case EndReason::StartTimeout:
      return L"电脑一直没有开始传送画面，连接已断开";
    case EndReason::Stopped:
    case EndReason::Replaced:
    case EndReason::Unpaired:
      break;
  }
  return {};
}

// For the event lines of a --duration run.
const char* reasonId(EndReason reason) {
  switch (reason) {
    case EndReason::HostLeft:
      return "host_left";
    case EndReason::ConnectionLost:
      return "connection_lost";
    case EndReason::Timeout:
      return "timeout";
    case EndReason::VersionMismatch:
      return "version_mismatch";
    case EndReason::ProtocolError:
      return "protocol_error";
    case EndReason::DecoderFailed:
      return "decoder_failed";
    case EndReason::MediaFailed:
      return "media_failed";
    case EndReason::StartTimeout:
      return "start_timeout";
    case EndReason::Stopped:
      return "stopped";
    case EndReason::Replaced:
      return "replaced";
    case EndReason::Unpaired:
      return "unpaired";
  }
  return "unknown";
}

struct SessionEvent {
  enum class Type { Paired, Started, Ended } type = Type::Ended;
  EndReason reason = EndReason::Stopped;
  std::string host;
};

std::wstring lastSeenText(std::int64_t seen) {
  if (seen <= 0) return {};
  const std::int64_t age = std::max<std::int64_t>(static_cast<std::int64_t>(std::time(nullptr)) - seen, 0);
  if (age < 60) return L"刚刚";
  if (age < 3600) return std::to_wstring(age / 60) + L" 分钟前";
  if (age < 86400) return std::to_wstring(age / 3600) + L" 小时 " + std::to_wstring(age % 3600 / 60) + L" 分前";
  return std::to_wstring(age / 86400) + L" 天前";
}

std::uint64_t processCpuUs() {
  FILETIME created, exited, kernel, user;
  if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0;
  const auto us = [](const FILETIME& t) {
    return ((static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime) / 10;
  };
  return us(kernel) + us(user);
}

}  // namespace

struct LiveRuntime::Impl {
  Impl(DisplayWindow& w, LiveDisplayViewModel& v, LiveOptions o) : window(w), vm(v), options(o) {}

  DisplayWindow& window;
  LiveDisplayViewModel& vm;
  const LiveOptions options;

  HWND video = nullptr;
  std::unique_ptr<IPresenter> presenter;
  std::unique_ptr<DisplaySession> session;
  std::shared_ptr<util::JsonlWriter> log;

  std::mutex eventMutex;
  std::vector<SessionEvent> events;  // written by session callbacks

  std::vector<std::string> addresses;
  std::wstring notice;
  std::vector<float> history;
  std::wstring deviceName;
  DecodeConfig decode;
  int tickCount = 0;
  bool awake = false;
  bool shuttingDown = false;
  std::uint64_t presentedTotal = 0;
  std::uint64_t cpuAt = 0, cpuUs = 0;
  ULONGLONG replaceDeadline = 0;  // a replaced connection's view is kept until then
  std::string shownCode;          // the last code printed by a --duration run
  bool autoConnect = true;
  bool vsync = true;
  POINT lastMouse{-1, -1};
  ULONGLONG mouseMovedAt = 0;
  bool cursorHidden = false;

  // ------------------------------------------------------------------ video window
  static LRESULT CALLBACK videoProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE)
      SetWindowLongPtrW(h, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    return self ? self->videoMessage(h, m, w, l) : DefWindowProcW(h, m, w, l);
  }

  LRESULT videoMessage(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        FillRect(dc, &ps.rcPaint, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        EndPaint(h, &ps);
        if (presenter && !shuttingDown) presenter->invalidate();
        return 0;
      }
      case WM_SIZE:
        renderOverlay();
        return 0;
      case WM_MOUSEMOVE: {
        POINT p;
        GetCursorPos(&p);
        if (p.x != lastMouse.x || p.y != lastMouse.y) {
          lastMouse = p;
          mouseMovedAt = GetTickCount64();
          if (cursorHidden) {
            cursorHidden = false;
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
          }
        }
        return 0;
      }
      case WM_SETCURSOR:
        SetCursor(cursorHidden ? nullptr : LoadCursorW(nullptr, IDC_ARROW));
        return TRUE;
      case WM_TIMER:
        if (w == kCursorTimer && !cursorHidden && GetTickCount64() - mouseMovedAt >= kCursorHideMs) {
          cursorHidden = true;
          POINT p;
          if (GetCursorPos(&p) && WindowFromPoint(p) == h) SetCursor(nullptr);
        }
        return 0;
      case kSessionMessage:
        handleEvents();
        return 0;
      default:
        return DefWindowProcW(h, m, w, l);
    }
  }

  bool createVideo(HINSTANCE instance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = &Impl::videoProc;
    wc.hInstance = instance;
    wc.lpszClassName = kVideoClass;
    RegisterClassExW(&wc);
    video = CreateWindowExW(0, kVideoClass, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 16, 16, window.hwnd(), nullptr,
                            instance, this);
    if (!video) return false;
    SetTimer(video, kCursorTimer, 500, nullptr);
    return true;
  }

  void placeVideo() {
    if (!video || shuttingDown) return;
    const bool show = window.view() == DisplayWindow::View::Runtime;
    if (show) {
      const ed::ui::Rect& a = window.videoArea();
      const float s = window.dpiScale();
      const int x = static_cast<int>(std::lround(a.x * s)), y = static_cast<int>(std::lround(a.y * s));
      const int w = static_cast<int>(std::lround(a.right() * s)) - x, h = static_cast<int>(std::lround(a.bottom() * s)) - y;
      RECT now{};
      GetWindowRect(video, &now);
      MapWindowPoints(nullptr, window.hwnd(), reinterpret_cast<POINT*>(&now), 2);
      if (now.left != x || now.top != y || now.right != x + w || now.bottom != y + h)
        SetWindowPos(video, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (show != ((GetWindowLongPtrW(video, GWL_STYLE) & WS_VISIBLE) != 0)) {
      ShowWindow(video, show ? SW_SHOWNA : SW_HIDE);
      if (show) {
        mouseMovedAt = GetTickCount64();
        cursorHidden = false;
        renderOverlay();
      }
    }
  }

  // ------------------------------------------------------------------ overlay
  void renderOverlay() {
    if (!presenter || !video || shuttingDown) return;
    RECT rc{};
    if (window.view() != DisplayWindow::View::Runtime || !GetClientRect(video, &rc) || rc.right <= 0 || rc.bottom <= 0)
      return;
    const float s = window.dpiScale();
    const auto images = window.runtimeView().renderOverlays(
        {static_cast<float>(rc.right) / s, static_cast<float>(rc.bottom) / s}, s);
    std::vector<OverlayBitmap> bitmaps;
    for (const OverlayImage& i : images) bitmaps.push_back({i.x, i.y, i.width, i.height, 0, i.pixels.data()});
    presenter->setOverlays(bitmaps.data(), bitmaps.size());
  }

  // ------------------------------------------------------------------ state
  LiveInfo liveInfo(const LinkStats& s) {
    LiveInfo info;
    const std::uint16_t port = session->port();
    for (const std::string& a : addresses)
      info.addresses.push_back(widen(port == kDefaultPort ? a : a + ":" + std::to_string(port)));
    info.notice = notice;
    if (s.state == SessionState::Connected) {
      info.state = s.streaming ? LiveInfo::State::Connected : LiveInfo::State::Preparing;
      info.hostName = widen(s.hostName.empty() ? s.hostAddress : s.hostName);
      info.hostAddress = widen(s.hostAddress);
    } else if (!port) {
      info.state = LiveInfo::State::NotListening;
    } else if (addresses.empty()) {
      info.state = LiveInfo::State::NoNetwork;
    } else {
      info.state = LiveInfo::State::Waiting;
    }
    return info;
  }

  RuntimeStats runtimeStats(const LinkStats& s) {
    RuntimeStats r;
    r.hostName = widen(s.hostName.empty() ? s.hostAddress : s.hostName);
    r.width = s.width;
    r.height = s.height;
    r.fps = s.fpsConfigured;
    r.configuredMbps = static_cast<float>(s.kbpsConfigured) / 1000.0f;
    const auto set = [](const std::optional<double>& from, float& value, bool& known, double scale = 1.0) {
      known = from.has_value();
      value = from ? static_cast<float>(*from * scale) : 0.0f;
    };
    set(s.pcMs, r.pcMs, r.pcKnown);
    set(s.netMs, r.netMs, r.netKnown);
    set(s.displayMs, r.displayMs, r.displayKnown);
    set(s.jitterMs, r.jitterMs, r.jitterKnown);
    set(s.kbps, r.mbps, r.mbpsKnown, 0.001);
    set(s.fps, r.actualFps, r.fpsKnown);
    set(s.lossPct, r.lossPct, r.lossKnown);
    // The sum of the three segments that are drawn.
    r.latencyKnown = r.pcKnown && r.netKnown && r.displayKnown;
    r.latencyMs = r.latencyKnown ? r.pcMs + r.netMs + r.displayMs : 0.0f;
    r.healthText = !r.latencyKnown ? L""
                   : (r.latencyMs > 80.0f || (r.lossKnown && r.lossPct > 1.0f)) ? L"连接一般"
                                                                                : L"连接良好";
    r.latencyHistory = history;
    r.historyCenter = 0;
    for (const float v : history) r.historyCenter += v / static_cast<float>(history.size());
    return r;
  }

  void update(bool sample) {
    const LinkStats s = session->stats();
    presentedTotal = session->framesPresentedTotal();
    RuntimeStats r = runtimeStats(s);
    if (sample && s.streaming && r.latencyKnown) {
      history.push_back(r.latencyMs);
      if (history.size() > 21) history.erase(history.begin());
      r = runtimeStats(s);
    }
    vm.setRuntime(std::move(r));
    LiveInfo info = liveInfo(s);
    bool changed = !(info == *vm.live());
    vm.setLive(std::move(info));
    changed = updatePairing() || changed;
    if (changed) window.refresh();
  }

  // True when the pairing part of the screen changed.
  bool updatePairing() {
    const PairingStatus p = session->pairing();
    PairedHostInfo host;
    PairingInfo pairing;
    if (p.paired) {
      host = {widen(p.ownerName), lastSeenText(p.lastSeen)};
    } else {
      pairing.code = widen(p.code);
      pairing.secondsLeft = p.secondsLeft;
      pairing.attempts = p.attempts;
      pairing.lockSeconds = p.lockSeconds;
      pairing.ringFraction = static_cast<float>(p.secondsLeft) / PairingInfo::kLifetimeSeconds;
      // Only to stdout, for automated tests: the code never reaches a log file.
      if (!p.code.empty() && p.code != shownCode) {
        shownCode = p.code;
        print({{"event", "code"}, {"code", p.code}});
      }
    }
    const bool changed =
        p.paired != vm.hasPairedHost() || !(host == vm.pairedHost()) || !(pairing == vm.pairing());
    vm.setPairing(p.paired, std::move(host), std::move(pairing));
    return changed;
  }

  // One JSON line on stdout in a --duration run.
  void print(const nlohmann::json& line) const {
    if (options.durationSeconds <= 0) return;
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) return;
    const std::string text = line.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
    DWORD written = 0;
    WriteFile(out, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
  }

  void event(const nlohmann::json& line) {
    print(line);
    if (log) log->write(line);
  }

  void tick() {
    if (shuttingDown) return;
    if (tickCount % 4 == 0 && vm.reloadAutoStart()) window.refresh();
    if (tickCount++ % 4 == 0) addresses = net::localIpv4Addresses();
    if (replaceDeadline && GetTickCount64() >= replaceDeadline && !session->stats().streaming) leavePicture();
    update(true);
    renderOverlay();
    writeLine();
  }

  void writeLine() {
    const LinkStats s = session->stats();
    const std::uint64_t now = net::nowUs(), cpu = processCpuUs();
    nlohmann::json line;
    line["t_us"] = now;
    line["state"] = s.state == SessionState::Connected ? "connected"
                    : s.state == SessionState::Waiting  ? "waiting"
                                                        : "not_listening";
    if (s.decoder != codec::DecoderKind::Auto) line["decoder"] = std::string(codec::toId(s.decoder));
    const auto put = [&line](const char* key, const std::optional<double>& v) {
      if (v) line[key] = std::round(*v * 100.0) / 100.0;
    };
    if (s.latencyMs && s.latencyP95Ms)
      line["latency_ms"] = {{"median", std::round(*s.latencyMs * 100.0) / 100.0},
                            {"p95", std::round(*s.latencyP95Ms * 100.0) / 100.0}};
    put("pc_ms", s.pcMs);
    put("net_ms", s.netMs);
    put("display_ms", s.displayMs);
    put("jitter_ms", s.jitterMs);
    put("kbps", s.kbps);
    put("fps", s.fps);
    put("loss_pct", s.lossPct);
    if (s.streaming) {
      line["frames_dropped"] = s.framesDropped;
      line["keyframe_requests"] = s.keyframeRequests;
    }
    if (cpuAt && now > cpuAt) {
      SYSTEM_INFO system{};
      GetSystemInfo(&system);
      const double share = 100.0 * static_cast<double>(cpu - cpuUs) /
                           (static_cast<double>(now - cpuAt) * std::max<DWORD>(system.dwNumberOfProcessors, 1));
      line["process_cpu_pct"] = std::round(share * 100.0) / 100.0;
    }
    cpuAt = now;
    cpuUs = cpu;
    if (log) log->write(line);
    print(line);
  }

  void keepAwake(bool on) {
    if (on == awake) return;
    awake = on;
    SetThreadExecutionState(on ? (ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED) : ES_CONTINUOUS);
  }

  void post(SessionEvent e) {  // any thread
    {
      std::lock_guard lock(eventMutex);
      events.push_back(std::move(e));
    }
    PostMessageW(video, kSessionMessage, 0, 0);
  }

  void handleEvents() {
    std::vector<SessionEvent> batch;
    {
      std::lock_guard lock(eventMutex);
      batch.swap(events);
    }
    if (shuttingDown) return;
    for (const SessionEvent& e : batch) {
      switch (e.type) {
        case SessionEvent::Type::Paired:
          event({{"event", "paired"}, {"host", e.host}});
          update(false);
          break;
        case SessionEvent::Type::Started:
          event({{"event", "started"}, {"host", e.host}});
          started();
          break;
        case SessionEvent::Type::Ended:
          event({{"event", "ended"}, {"reason", reasonId(e.reason)}});
          notice = endedText(e.reason);
          // The event may be old news when the next session has already begun.
          if (session->stats().streaming) break;
          if (e.reason == EndReason::Replaced && window.view() == DisplayWindow::View::Runtime) {
            replaceDeadline = GetTickCount64() + kReplaceGraceMs;
            update(false);
          } else {
            leavePicture();
          }
          break;
      }
    }
  }

  void started() {
    notice.clear();
    history.clear();
    replaceDeadline = 0;
    keepAwake(true);
    presenter->setOverlays(nullptr, 0);
    update(false);
    const HWND top = window.hwnd();
    // Minimized, or hidden in the tray: shown before going full screen.
    if (IsIconic(top))
      ShowWindow(top, SW_RESTORE);
    else if (!IsWindowVisible(top))
      ShowWindow(top, SW_SHOW);
    if (!options.windowed && options.durationSeconds == 0) {
      SetForegroundWindow(top);
      // A program started with Windows may not take the foreground: at least come to the front.
      SetWindowPos(top, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
      SetWindowPos(top, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    window.enterRuntime();
    renderOverlay();
  }

  void leavePicture() {
    replaceDeadline = 0;
    keepAwake(false);
    presenter->setOverlays(nullptr, 0);
    update(false);
    if (window.view() == DisplayWindow::View::Runtime) window.leaveRuntime();
    window.refresh();
  }

  void unpair() {
    if (!session->unpair()) notice = L"无法取消配对：配对记录写不进去";
    update(false);
    window.refresh();
  }

  void settingsChanged() {
    if (shuttingDown || !session) return;
    const DisplaySettings s = vm.settings();
    if (s.autoConnect != autoConnect) {
      autoConnect = s.autoConnect;
      session->setAutoConnect(autoConnect);
    }
    if (s.vsync != vsync) {
      vsync = s.vsync;
      presenter->setVsync(vsync);
    }
    if (s.deviceName != deviceName) {
      deviceName = s.deviceName;
      session->setDeviceName(narrow(deviceName));
    }
    const DecodeConfig next = vm.decodeConfig();
    const auto gpuId = [](const DecodeConfig& c) {
      return c.gpu ? (static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.gpu->HighPart)) << 32) | c.gpu->LowPart
                   : ~0ull;
    };
    if (next.decoder != decode.decoder || gpuId(next) != gpuId(decode)) {
      decode = next;
      session->setDecodeConfig(decode);
    }
    renderOverlay();
  }

  bool start(HINSTANCE instance) {
    if (!createVideo(instance)) return false;
    log = std::make_shared<util::JsonlWriter>(dataDirectory() / L"logs", "display");
    log::setSink([writer = log](log::Level level, std::string_view message) {
      writer->write({{"t_us", net::nowUs()}, {"level", log::toString(level)}, {"event", std::string(message)}});
    });
    presenter = createPresenter();
    presenter->attach(video);
    presenter->setVsync(vsync = vm.settings().vsync);

    SessionConfig config;
    config.port = options.port;
    config.dataDir = dataDirectory();
    config.autoConnect = autoConnect = vm.settings().autoConnect;
    deviceName = vm.settings().deviceName;
    config.deviceName = narrow(deviceName);
    config.appVersion = ED_VERSION;
    config.decode = decode = vm.decodeConfig();
    SessionCallbacks callbacks;
    callbacks.onPaired = [this](const std::string& name) { post({SessionEvent::Type::Paired, {}, name}); };
    callbacks.onStarted = [this](const std::string& name) { post({SessionEvent::Type::Started, {}, name}); };
    callbacks.onEnded = [this](EndReason reason, const std::string&) {
      post({SessionEvent::Type::Ended, reason, {}});
    };
    session = std::make_unique<DisplaySession>(*presenter, config, callbacks);
    session->start();

    window.setWindowed(options.windowed || options.durationSeconds > 0);
    window.onLayout = [this] { placeVideo(); };
    vm.onSettingsChanged = [this] { settingsChanged(); };
    vm.onUnpair = [this] { unpair(); };
    vm.onNewCode = [this] {
      session->newCode();
      update(false);
      window.refresh();
    };
    tick();
    window.refresh();
    window.setTimer(500, [this] { tick(); });
    if (options.durationSeconds > 0)
      window.setTimer(static_cast<UINT>(options.durationSeconds) * 1000, [this] {
        if (shutdown() && window.hwnd()) DestroyWindow(window.hwnd());
      });
    return true;
  }

  bool shutdown() {
    if (shuttingDown) return !session && !presenter;
    shuttingDown = true;
    window.onLayout = nullptr;
    vm.onSettingsChanged = nullptr;
    vm.onUnpair = nullptr;
    vm.onNewCode = nullptr;
    keepAwake(false);
    // The presenter may need this thread to pump messages while it finishes: stop on another one.
    std::thread worker([this] {
      try {
        if (session) {
          session->stop();
          presentedTotal = session->framesPresentedTotal();
        }
        session.reset();
        presenter.reset();
      } catch (...) {
        log::error("display: shutdown failed");
      }
    });
    const HANDLE handle = worker.native_handle();
    bool quit = false;
    int quitCode = 0;
    while (MsgWaitForMultipleObjects(1, &handle, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1) {
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
          quit = true;
          quitCode = static_cast<int>(msg.wParam);
          continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
    }
    worker.join();
    if (quit) PostQuitMessage(quitCode);
    log::setSink(nullptr);
    return true;
  }
};

LiveRuntime::LiveRuntime(DisplayWindow& window, LiveDisplayViewModel& vm, LiveOptions options)
    : impl_(std::make_unique<Impl>(window, vm, options)) {}

LiveRuntime::~LiveRuntime() { impl_->shutdown(); }

bool LiveRuntime::start(HINSTANCE instance) { return impl_->start(instance); }

bool LiveRuntime::shutdown() { return impl_->shutdown(); }

bool LiveRuntime::presentedAny() const { return impl_->presentedTotal > 0; }

}  // namespace ed::display
