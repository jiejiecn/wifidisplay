// SPDX-License-Identifier: GPL-3.0-only
#include "live_host_view_model.h"

#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>

#include "autostart.h"
#include "ed/host/driver_status.h"
#include "ed/host/gpu.h"
#include "ed/log/log.h"
#include "ed/net/clock.h"
#include "ed/net/control_channel.h"
#include "ed/net/identity.h"

namespace ed::host {
namespace {

using nlohmann::json;

constexpr UINT kRunTasks = WM_APP + 1;
constexpr const wchar_t* kDispatcherClass = L"EdHostDispatcher";
constexpr const wchar_t* kTooMany = L"最多同时连接 2 台屏幕";

std::string utf8(const std::wstring& text) {
  const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
  return out;
}

std::wstring wide(const std::string& text) {
  const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
  return out;
}

std::string computerName() {
  wchar_t name[256];
  DWORD size = 256;
  if (!GetComputerNameExW(ComputerNamePhysicalDnsHostname, name, &size)) return "PC";
  return utf8(std::wstring(name, size));
}

std::wstring addressText(const net::Endpoint& e) {
  net::Endpoint shown = e;
  if (shown.port == net::kDefaultControlPort) shown.port = 0;
  return wide(shown.toString());
}

// An address as typed; full width colons and spaces are forgiven.
std::optional<net::Endpoint> parseAddress(const std::wstring& address) {
  std::wstring text;
  for (wchar_t ch : address) {
    if (ch == L'：') ch = L':';
    if (ch != L' ' && ch != L'\t' && ch != L'　') text.push_back(ch);
  }
  return net::Endpoint::parse(utf8(text), net::kDefaultControlPort);
}

// 上次连接 …
std::wstring whenText(std::int64_t then) {
  const std::time_t now = std::time(nullptr);
  const std::time_t t = static_cast<std::time_t>(then);
  const std::int64_t minutes = (static_cast<std::int64_t>(now) - then) / 60;
  if (minutes < 2) return L"刚刚";
  if (minutes < 60) return std::to_wstring(minutes) + L" 分钟前";
  std::tm a{}, b{}, y{};
  localtime_s(&a, &t);
  localtime_s(&b, &now);
  const std::time_t yesterday = now - 24 * 3600;
  localtime_s(&y, &yesterday);
  wchar_t clock[8];
  std::swprintf(clock, 8, L"%02d:%02d", a.tm_hour, a.tm_min);
  if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) return std::wstring(L"今天 ") + clock;
  if (a.tm_year == y.tm_year && a.tm_yday == y.tm_yday) return std::wstring(L"昨天 ") + clock;
  return std::to_wstring(a.tm_mon + 1) + L" 月 " + std::to_wstring(a.tm_mday) + L" 日";
}

// For a screen's card and the 连接 page.
std::wstring errorText(SessionError error, bool wasStreaming) {
  switch (error) {
    case SessionError::None:
    case SessionError::ManualOnly: return {};
    case SessionError::VersionMismatch: return L"两边的软件版本不一致，请更新";
    case SessionError::Busy: return L"这台屏幕正在被另一台电脑使用";
    case SessionError::Refused: return L"这台屏幕拒绝了连接";
    case SessionError::ConnectionLost:
      if (wasStreaming) return L"与这台屏幕的连接断开了，请检查网络";
      break;
    case SessionError::PeerClosed: return L"显示端结束了连接";
    case SessionError::CaptureFailed: return L"无法获取这台电脑的画面";
    case SessionError::EncoderFailed: return L"这台电脑无法处理画面，请在“更多设置”里换一个编码器";
    case SessionError::NetworkFailed: return L"网络出错，无法发送画面";
    case SessionError::NotPaired:
    case SessionError::KeyChanged: return L"需要重新配对，请点“配对”";
    case SessionError::NotOwner: return L"这台屏幕已经属于另一台电脑，请先在它上面取消配对";
    case SessionError::WrongCode: return L"配对码不对，请再试一次";
    case SessionError::Locked: return L"尝试次数太多，请 1 分钟后再试";
    case SessionError::HandshakeFailed: return L"没能安全地连上这台屏幕，请再试一次";
    case SessionError::StorageFailed: return L"无法保存配对信息，请检查磁盘空间";
    case SessionError::ConnectFailed:
    case SessionError::OtherDevice: break;
  }
  return L"连不上这台屏幕，请检查地址，并确认它已打开显示端程序";
}

// Under the six boxes of the code dialog.
std::wstring dialogError(SessionError error) {
  switch (error) {
    case SessionError::WrongCode: return L"配对码不对，请再试一次";
    case SessionError::Locked: return L"尝试次数太多，请 1 分钟后再试";
    case SessionError::ConnectFailed:
    case SessionError::ConnectionLost:
    case SessionError::OtherDevice: return L"连不上这台屏幕";
    case SessionError::NotPaired: return L"请先在这台屏幕上打开配对界面";
    case SessionError::NotOwner: return L"它已属于另一台电脑，请先在它上面取消配对";
    case SessionError::Busy: return L"这台屏幕正在被另一台电脑使用";
    case SessionError::VersionMismatch: return L"两边的软件版本不一致，请更新";
    case SessionError::StorageFailed: return L"无法保存配对信息，请检查磁盘空间";
    default: return L"配对没有成功，请再试一次";
  }
}

bool needsCode(SessionError error) { return error == SessionError::NotPaired || error == SessionError::KeyChanged; }

std::filesystem::path besideExe(const wchar_t* name) {
  std::wstring path(32768, L'\0');
  path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
  return std::filesystem::path(path).parent_path() / name;
}

}  // namespace

std::filesystem::path dataDirectory() {
  wchar_t buffer[32768];
  DWORD n = GetEnvironmentVariableW(L"ED_DATA_DIR", buffer, 32768);
  if (n > 0 && n < 32768) return std::filesystem::path(std::wstring(buffer, n));
  n = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, 32768);
  if (n > 0 && n < 32768) return std::filesystem::path(std::wstring(buffer, n)) / L"ExtendedDisplay";
  return std::filesystem::temp_directory_path() / L"ExtendedDisplay";
}

// ------------------------------------------------------------ UiDispatcher
UiDispatcher::UiDispatcher() {
  WNDCLASSW wc{};
  wc.lpfnWndProc = &UiDispatcher::proc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = kDispatcherClass;
  RegisterClassW(&wc);  // fails harmlessly when registered already
  // Top level and never shown: a message-only window would miss WM_DISPLAYCHANGE.
  hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, kDispatcherClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                          wc.hInstance, nullptr);
  if (hwnd_) {
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    SetTimer(hwnd_, 1, 250, nullptr);
  }
}

UiDispatcher::~UiDispatcher() {
  if (hwnd_) DestroyWindow(hwnd_);
}

void UiDispatcher::post(std::function<void()> task) {
  {
    std::lock_guard lock(mutex_);
    tasks_.push_back(std::move(task));
  }
  PostMessageW(hwnd_, kRunTasks, 0, 0);
}

void UiDispatcher::run() {
  std::vector<std::function<void()>> tasks;
  {
    std::lock_guard lock(mutex_);
    tasks.swap(tasks_);
  }
  for (auto& task : tasks) task();
}

LRESULT CALLBACK UiDispatcher::proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (auto* self = reinterpret_cast<UiDispatcher*>(GetWindowLongPtrW(h, GWLP_USERDATA))) {
    if (m == kRunTasks) {
      self->run();
      return 0;
    }
    if (m == WM_TIMER && self->onTimer) self->onTimer();
    if (m == WM_DISPLAYCHANGE && self->onDisplayChange) self->onDisplayChange();
    if (m == WM_POWERBROADCAST && (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND) && self->onResume)
      self->onResume();
  }
  if (m == WM_CLOSE) return 0;  // only its owner destroys it (taskkill closes every top level window)
  return DefWindowProcW(h, m, w, l);
}

// The thread that runs the driver installer may outlive the view model.
struct LiveHostViewModel::Installer {
  std::mutex mutex;
  UiDispatcher* dispatcher = nullptr;  // null once the view model is gone
};

// ------------------------------------------------------------ view model
LiveHostViewModel::LiveHostViewModel(Options options) : options_(std::move(options)) {
  if (!options_.persistent) return;
  log_ = std::make_unique<util::JsonlWriter>(options_.dataDir / L"logs", "host");
  ed::log::setSink([writer = log_.get()](ed::log::Level level, std::string_view message) {
    writer->write({{"t_us", net::nowUs()},
                   {"event", "log"},
                   {"level", ed::log::toString(level)},
                   {"message", std::string(message)}});
    std::fprintf(stderr, "[%s] %.*s\n", ed::log::toString(level), static_cast<int>(message.size()), message.data());
  });
  installer_ = std::make_shared<Installer>();
  installer_->dispatcher = &dispatcher_;

  ScreenManagerOptions o;
  o.dataDir = options_.dataDir;
  o.appVersion = utf8(appVersion());
  o.self.name = computerName();
  std::string error;
  if (auto identity = net::loadOrCreateIdentity(options_.dataDir, &error)) {
    o.self.id = identity->deviceId;
    o.self.key = identity->key;
  } else {
    ed::log::error("no identity: {}", error);
  }
  o.createSession = [](SessionOptions session) -> std::unique_ptr<ISession> {
    return std::make_unique<HostSession>(std::move(session));
  };
  o.post = [this](std::function<void()> task) { dispatcher_.post(std::move(task)); };
  o.clockMs = [] { return static_cast<std::uint64_t>(GetTickCount64()); };
  o.createBackend = [](VirtualDisplayOptions display) { return createVddBackend(std::move(display)); };
  o.setBrowsing = [this](bool on) { browser_.setActive(on); };
  o.gpuLuid = [this](const std::string& name) -> std::optional<LUID> {
    for (const Gpu& g : gpus_)
      if (utf8(g.choice.name) == name) return g.luid;
    return std::nullopt;
  };
  o.onChanged = [this] { onManagerChanged(); };
  o.onStatus = [this](int attempt, const Screen& screen, const SessionStatus& status) {
    onSessionStatus(attempt, screen, status);
  };
  o.onStats = [this](const std::string& peerId, int attempt, const SessionStats& stats) {
    logStats(peerId, attempt, stats);
  };
  browser_.start([this](const std::vector<net::DiscoveredDevice>& devices) {
    dispatcher_.post([this, devices] {
      if (manager_) manager_->devicesChanged(devices);
    });
  });
  manager_ = std::make_unique<ScreenManager>(std::move(o));

  dispatcher_.onTimer = [this] { onTimer(); };
  dispatcher_.onDisplayChange = [this] {
    if (manager_) manager_->refreshDisplays();
  };
  dispatcher_.onResume = [this] {
    ed::log::info("the computer woke up");
    if (manager_) manager_->resumed();
  };
  gpuThread_ = std::thread([this] {
    std::vector<Gpu> found;
    try {
      SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
      for (const GpuInfo& info : enumerateGpus()) {
        // A GPU without a working H.264 encoder offers no hardware choices (section 3.1).
        const auto vendor = info.h264Encoder ? info.vendor : ed::codec::GpuVendor::Other;
        found.push_back({{info.name, vendor}, info.luid});
      }
    } catch (const std::exception& e) {
      ed::log::warn("listing the GPUs failed: {}", e.what());
    }
    dispatcher_.post([this, found = std::move(found)] {
      gpus_ = found;
      // A connection made before the list was there used the automatic GPU.
      if (manager_) manager_->refreshSettings();
      changed();
    });
  });
  if (!options_.commandLine) manager_->autoConnect();
}

LiveHostViewModel::~LiveHostViewModel() {
  shutdown();
  if (installer_) {
    std::lock_guard lock(installer_->mutex);
    installer_->dispatcher = nullptr;
  }
  if (gpuThread_.joinable()) gpuThread_.join();
  if (log_) ed::log::setSink(nullptr);
}

void LiveHostViewModel::shutdown() {
  browser_.stop();
  if (manager_) manager_->shutdown();
}

void LiveHostViewModel::changed() const {
  if (onChanged) onChanged();
}

void LiveHostViewModel::onTimer() {
  if (!manager_) return;
  manager_->tick();
  const std::int64_t now = static_cast<std::int64_t>(GetTickCount64());
  // The driver's monitors may take a few seconds to appear after the installation.
  if (install_ == Install::Done && !manager_->driverAvailable() && now - lastRefresh_ >= 1000) {
    lastRefresh_ = now;
    if (++installChecks_ > 10) {
      install_ = Install::NeedsRestart;
      changed();
    } else {
      manager_->refreshDisplays();
    }
  } else if (install_ != Install::Done && now - lastRefresh_ >= 30'000) {
    lastRefresh_ = now;
    changed();  // "上次连接 N 分钟前" moves on by itself
  }
}

// ---------------------------------------------------------------- screens
std::vector<ScreenInfo> LiveHostViewModel::screens() const {
  std::vector<ScreenInfo> list;
  if (!manager_) return list;
  for (const Screen& d : manager_->screens()) {
    const bool trusted = manager_->trusted(d.peerId);
    ScreenInfo s;
    s.id = d.id;
    s.name = wide(d.name);
    s.subtitle = trusted ? L"已配对" : addressText(d.address);
    switch (d.state) {
      case LinkState::Connected:
        s.state = ScreenState::Connected;
        s.subtitle += L" · 刚刚连接";
        if (d.screenClosed)
          s.note = L"扩展屏被系统关闭了，现在显示的是主屏画面";
        else if (d.screenFailed)
          s.note = L"扩展屏没有出现，目前显示的是主屏画面";
        else if (!d.virtualScreen)
          s.note = L"目前显示的是主屏画面";
        break;
      case LinkState::Connecting: s.state = ScreenState::Connecting; break;
      case LinkState::Reconnecting:
        s.state = ScreenState::Reconnecting;
        s.note = L"连接中断了，正在重新连接…";
        break;
      case LinkState::Disconnected:
        s.state = ScreenState::Disconnected;
        s.error = errorText(d.error, d.errorWhileStreaming);
        s.needsPairing = !trusted || needsCode(d.error);
        s.removable = true;
        break;
    }
    if (d.state != LinkState::Connected && d.lastConnected > 0) s.subtitle += L" · 上次连接 " + whenText(d.lastConnected);
    if (const auto it = notices_.find(d.id); it != notices_.end()) s.error = it->second;
    s.width = d.settings.width;
    s.height = d.settings.height;
    s.fps = d.settings.fps;
    s.mbps = static_cast<float>(d.settings.kbps) / 1000.0f;
    s.advanced.encoder = d.settings.encoder;
    if (!d.settings.gpu.empty()) s.advanced.gpu = wide(d.settings.gpu);
    s.advanced.encrypt = d.settings.encrypt;
    list.push_back(std::move(s));
  }
  return list;
}

void LiveHostViewModel::updateScreen(const ScreenInfo& s) {
  if (!manager_) return;
  const auto current = manager_->screen(s.id);
  if (!current) return;
  ScreenSettings next = current->settings;
  next.width = s.width;
  next.height = s.height;
  next.fps = s.fps;
  next.kbps = static_cast<int>(s.mbps * 1000.0f + 0.5f);
  next.encoder = s.advanced.encoder;
  // A saved GPU that is not there (yet) stays unless another one was chosen.
  for (const Gpu& g : gpus_)
    if (g.choice.name == s.advanced.gpu) next.gpu = utf8(g.choice.name);
  if (!gpus_.empty() && s.advanced.gpu == L"自动选择") next.gpu.clear();
  next.encrypt = s.advanced.encrypt;
  manager_->setSettings(s.id, next);
}

std::vector<GpuChoice> LiveHostViewModel::gpuChoices() const {
  std::vector<GpuChoice> list{{L"自动选择"}};
  for (const Gpu& g : gpus_) list.push_back(g.choice);
  return list;
}

void LiveHostViewModel::connect(int screenId) {
  if (!manager_) return;
  const auto s = manager_->screen(screenId);
  if (!s) return;
  notices_.erase(screenId);
  const bool trusted = manager_->trusted(s->peerId);
  if (s->state == LinkState::Disconnected && (!trusted || needsCode(s->error))) {
    int active = 0;
    for (const Screen& other : manager_->screens()) active += other.state != LinkState::Disconnected ? 1 : 0;
    if (active >= kMaxConnections)
      notices_[screenId] = kTooMany;
    else
      openDialog({s->address, trusted ? s->peerId : std::string(), wide(s->name), 0});
  } else if (manager_->connect(screenId) == ConnectResult::LimitReached) {
    notices_[screenId] = kTooMany;
  }
  changed();
}

void LiveHostViewModel::disconnect(int screenId) {
  if (!manager_) return;
  notices_.clear();
  manager_->disconnect(screenId);
}

void LiveHostViewModel::remove(int screenId) {
  if (!manager_) return;
  notices_.erase(screenId);
  manager_->remove(screenId);
}

// ---------------------------------------------------------------- tray menu
std::vector<OnlineDisplay> LiveHostViewModel::onlineDisplays() const {
  std::vector<OnlineDisplay> list;
  if (!manager_) return list;
  for (const OnlineScreen& s : manager_->online()) {
    ScreenState state = ScreenState::Disconnected;
    if (s.state == LinkState::Connected) state = ScreenState::Connected;
    if (s.state == LinkState::Connecting) state = ScreenState::Connecting;
    if (s.state == LinkState::Reconnecting) state = ScreenState::Reconnecting;
    list.push_back({wide(s.peerId), wide(s.name), state});
  }
  return list;
}

QuickConnect LiveHostViewModel::connectOnline(const std::wstring& id) {
  if (!manager_) return QuickConnect::Quiet;
  for (const OnlineScreen& s : manager_->online()) {
    if (wide(s.peerId) != id || s.state != LinkState::Disconnected) continue;
    if (s.screenId) {
      connect(s.screenId);  // may open the code dialog or leave a notice on the card
      const auto now = manager_->screen(s.screenId);
      if (now && now->state == LinkState::Connecting) {
        quick_.push_back({s.screenId, 0, true, wide(s.name)});
        return QuickConnect::Quiet;
      }
      return QuickConnect::ShowScreens;
    }
    // Trusted but removed from the list: as the 连接 page's button.
    nearbyMessage_.clear();
    for (const NearbyDevice& d : manager_->nearby()) {
      if (d.peerId != s.peerId) continue;
      AttemptRequest request;
      request.address = d.address;
      request.peerId = d.peerId;
      request.name = d.name;
      const auto started = manager_->connectAddress(request);
      if (started.result == ConnectResult::Started) {
        quick_.push_back({0, started.attempt, false, wide(s.name)});
      } else if (started.result == ConnectResult::LimitReached) {
        nearbyMessage_ = kTooMany;
        changed();
        return QuickConnect::ShowConnect;
      }
      break;
    }
    break;
  }
  return QuickConnect::Quiet;
}

void LiveHostViewModel::setBackgroundBrowsing(bool on) {
  if (manager_) manager_->setBackgroundBrowsing(on);
}

void LiveHostViewModel::followQuick() {
  std::vector<QuickFailure> failures;
  for (auto it = quick_.begin(); it != quick_.end();) {
    if (!it->screenId) {
      const Attempt a = manager_->attempt(it->attempt);
      if (a.busy) {
        ++it;
        continue;
      }
      if (!a.succeeded) {
        if (needsCode(a.error)) {
          openDialog({a.address, {}, it->name, 0});
          failures.push_back({it->name, {}, true, false});
        } else if (a.error != SessionError::None) {  // None: the user stopped it
          nearbyMessage_ = errorText(a.error, false);
          failures.push_back({it->name, nearbyMessage_, false, false});
        }
        it = quick_.erase(it);
        continue;
      }
      it->screenId = a.screenId;  // known now; the picture may still fail to start
    }
    const auto s = manager_->screen(it->screenId);
    if (s && s->state == LinkState::Connecting) {
      ++it;
      continue;
    }
    if (s && s->state == LinkState::Disconnected && s->error != SessionError::None)
      failures.push_back({it->name, errorText(s->error, s->errorWhileStreaming), needsCode(s->error), true});
    it = quick_.erase(it);
  }
  for (const QuickFailure& f : failures)
    if (onQuickFailure) onQuickFailure(f);
}

// ---------------------------------------------------------------- 连接
std::vector<NearbyScreen> LiveHostViewModel::nearby() const {
  std::vector<NearbyScreen> list;
  if (!manager_) return list;
  for (const NearbyDevice& d : manager_->nearby()) {
    NearbyScreen n;
    n.id = wide(d.peerId);
    n.name = wide(d.name);
    switch (d.kind) {
      case NearbyKind::Pairable:
        n.status = L"可配对";
        n.action = L"配对";
        break;
      case NearbyKind::Paired: {
        n.status = L"已配对";
        const auto saved = manager_->screen(d.screenId);
        if (!saved || saved->state == LinkState::Disconnected) n.action = L"连接";
        break;
      }
      case NearbyKind::Connected: n.status = L"已连接"; break;
      case NearbyKind::Other:
        n.status = L"已被其他电脑使用";
        n.available = false;
        break;
      case NearbyKind::OtherVersion:
        n.status = L"版本不同，请更新软件";
        n.available = false;
        break;
    }
    list.push_back(std::move(n));
  }
  return list;
}

void LiveHostViewModel::activateNearby(const std::wstring& id) {
  if (!manager_) return;
  nearbyMessage_.clear();
  for (const NearbyDevice& d : manager_->nearby()) {
    if (wide(d.peerId) != id) continue;
    if (d.kind == NearbyKind::Pairable) {
      int active = 0;
      for (const Screen& s : manager_->screens()) active += s.state != LinkState::Disconnected ? 1 : 0;
      if (active >= kMaxConnections)
        nearbyMessage_ = kTooMany;
      else
        openDialog({d.address, d.peerId, wide(d.name), 0});
    } else if (d.kind == NearbyKind::Paired) {
      AttemptRequest request;
      request.address = d.address;
      request.peerId = d.peerId;
      request.name = d.name;
      const auto started = manager_->connectAddress(request);
      if (started.result == ConnectResult::LimitReached) nearbyMessage_ = kTooMany;
      nearbyAttempt_ = started.attempt;
    }
    break;
  }
  changed();
}

void LiveHostViewModel::connectAddress(const std::wstring& address) {
  if (!manager_) return;
  const auto endpoint = parseAddress(address);
  if (!endpoint) {
    connect_ = {false, true, L"地址格式不对，应该像 192.168.1.20 或 192.168.1.20:47800"};
    return changed();
  }
  AttemptRequest request;
  request.address = *endpoint;
  connect_ = {true, false, L"正在连接…"};
  const auto started = manager_->connectAddress(request);
  if (started.result == ConnectResult::LimitReached)
    connect_ = {false, true, kTooMany};
  else if (started.result != ConnectResult::Started)
    connect_ = {false, false, L"这台屏幕已经连接着了"};
  else
    typed_ = Target{*endpoint, {}, {}, started.attempt};
  changed();
}

void LiveHostViewModel::cancelConnect() {
  connect_ = {};
  if (manager_ && typed_) {
    const int attempt = typed_->attempt;
    typed_.reset();
    manager_->cancelAttempt(attempt);
  }
  changed();
}

void LiveHostViewModel::openDialog(const Target& target) {
  dialogTarget_ = target;
  dialog_.open = true;
  dialog_.name = target.name;
  dialog_.busy = false;
  dialog_.error.clear();
  ++dialog_.serial;
}

void LiveHostViewModel::submitCode(const std::wstring& code) {
  if (!manager_ || !dialogTarget_ || dialog_.busy) return;
  AttemptRequest request;
  request.address = dialogTarget_->address;
  request.peerId = dialogTarget_->peerId;
  request.name = utf8(dialogTarget_->name);
  request.code = utf8(code);
  dialog_.busy = true;
  dialog_.error.clear();
  const auto started = manager_->connectAddress(request);
  if (started.result == ConnectResult::Started) {
    dialogTarget_->attempt = started.attempt;
  } else {
    dialog_.busy = false;
    dialog_.error = started.result == ConnectResult::LimitReached ? kTooMany : L"这台屏幕已经连接着了";
    ++dialog_.serial;
  }
  changed();
}

void LiveHostViewModel::closePairDialog() {
  const int attempt = dialogTarget_ ? dialogTarget_->attempt : 0;
  dialogTarget_.reset();
  dialog_.open = dialog_.busy = false;
  if (manager_ && attempt) manager_->cancelAttempt(attempt);
  changed();
}

// What became of the connections the user is waiting for.
void LiveHostViewModel::followAttempts() {
  bool connected = false;
  if (typed_) {
    const Attempt a = manager_->attempt(typed_->attempt);
    if (!a.busy) {
      const Target target{a.address, {}, wide(a.name == a.address.toString() ? std::string() : a.name), 0};
      typed_.reset();
      connect_ = {};
      if (a.succeeded)
        connected = true;
      else if (needsCode(a.error))
        openDialog(target);
      else if (a.error != SessionError::None)
        connect_ = {false, true, errorText(a.error, false)};
    }
  }
  if (nearbyAttempt_) {
    const Attempt a = manager_->attempt(nearbyAttempt_);
    if (!a.busy) {
      nearbyAttempt_ = 0;
      if (a.succeeded)
        connected = true;
      else if (needsCode(a.error))
        openDialog({a.address, {}, wide(a.name), 0});
      else
        nearbyMessage_ = errorText(a.error, false);
    }
  }
  if (dialogTarget_ && dialogTarget_->attempt) {
    const Attempt a = manager_->attempt(dialogTarget_->attempt);
    if (!a.name.empty() && a.name != a.address.toString()) dialogTarget_->name = dialog_.name = wide(a.name);
    if (!a.busy) {
      dialogTarget_->attempt = 0;
      dialog_.busy = false;
      if (a.succeeded) {
        dialogTarget_.reset();
        dialog_.open = false;
        connected = true;
      } else {
        dialog_.error = dialogError(a.error);
        ++dialog_.serial;
      }
    }
  }
  if (connected && onConnected) onConnected();
}

void LiveHostViewModel::queryDriver() {
  const std::uint64_t now = GetTickCount64();
  if (!manager_->displaysKnown() || (driverQueriedMs_ && now - driverQueriedMs_ < 2000)) return;
  driverQueriedMs_ = now;
  const DriverStatus status = queryDriverStatus();
  driver_ = status.state;
  updateAvailable_ = status.updateAvailable;
}

void LiveHostViewModel::onManagerChanged() {
  if (!manager_) return;
  queryDriver();
  followAttempts();
  followQuick();
  changed();
}

bool LiveHostViewModel::searching() const {
  if (!manager_) return false;
  const auto list = manager_->screens();
  return std::any_of(list.begin(), list.end(), [](const Screen& s) { return s.state == LinkState::Reconnecting; });
}

void LiveHostViewModel::setConnectPageVisible(bool visible) {
  if (!visible) nearbyMessage_.clear();
  if (manager_) manager_->setPageBrowsing(visible);
}

// ---------------------------------------------------------------- virtual screens
DriverCardState LiveHostViewModel::driverCard() const {
  if (!manager_ || !manager_->displaysKnown()) return {};
  return driverCardFor({driver_, updateAvailable_, manager_->driverAvailable(), install_, updatingModes_,
                        installProblem_});
}

void LiveHostViewModel::installDriver() {
  if (install_ == Install::Running || !installer_) return;
  updatingModes_ = driverCard().screensWork;
  // The installer stops the service, which takes the screens with it: they are added again when it is done.
  if (manager_) manager_->setScreensPaused(true);
  install_ = Install::Running;
  installChecks_ = 0;
  std::thread([this, shared = installer_] {
    Install outcome = Install::Failed;
    std::wstring problem = L"安装没有成功，可以再试一次";
    std::string detail;
    const std::filesystem::path setup = besideExe(L"ed-driver-setup.exe");
    std::error_code ec;
    if (!std::filesystem::exists(setup, ec)) {
      problem = L"找不到安装程序 ed-driver-setup.exe，请重新安装本软件";
    } else {
      const std::filesystem::path log =
          std::filesystem::temp_directory_path(ec) / (L"ed-driver-setup-" + std::to_wstring(GetCurrentProcessId()) + L".log");
      std::filesystem::remove(log, ec);
      const std::wstring arguments =
          L"install --gpu \"" + preferredRenderGpu() + L"\" --log \"" + log.wstring() + L"\"";
      const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
      SHELLEXECUTEINFOW info{sizeof info};
      info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
      info.lpVerb = L"runas";
      info.lpFile = setup.c_str();
      info.lpParameters = arguments.c_str();
      info.nShow = SW_HIDE;
      if (!ShellExecuteExW(&info)) {
        const DWORD error = GetLastError();
        if (error == ERROR_CANCELLED) outcome = Install::Refused;
        detail = "the installer did not start, error " + std::to_string(error);
      } else if (info.hProcess) {
        WaitForSingleObject(info.hProcess, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(info.hProcess, &code);
        CloseHandle(info.hProcess);
        if (code == 0) outcome = Install::Done;
        if (code == 3010) outcome = Install::NeedsRestart;
        detail = "installer exit code " + std::to_string(code);
        if (const auto result = util::loadJson(log); result && result->is_object()) detail += " " + result->dump();
      }
      std::filesystem::remove(log, ec);
      if (SUCCEEDED(com)) CoUninitialize();
    }
    std::lock_guard lock(shared->mutex);
    if (!shared->dispatcher) return;
    shared->dispatcher->post([this, outcome, problem, detail] {
      ed::log::info("driver setup: {}", detail);
      install_ = outcome;
      installProblem_ = problem;
      driverQueriedMs_ = 0;
      if (manager_) {
        manager_->setScreensPaused(false);
        manager_->refreshDisplays();
        queryDriver();
      }
      changed();
    });
  }).detach();
  changed();
}

std::vector<MonitorBox> LiveHostViewModel::monitors() const {
  std::vector<MonitorBox> boxes;
  if (!manager_) return boxes;
  const auto screens = manager_->screens();
  for (const MonitorInfo& m : manager_->monitors()) {
    MonitorBox b;
    b.x = m.rect.left;
    b.y = m.rect.top;
    b.w = m.rect.right - m.rect.left;
    b.h = m.rect.bottom - m.rect.top;
    b.res = std::to_wstring(b.w) + L" × " + std::to_wstring(b.h);
    if (m.primary) {
      b.kind = MonitorBox::Kind::Primary;
      b.name = L"主屏幕";
    } else if (m.virtualSlot >= 0) {
      b.kind = m.virtualSlot == 0 ? MonitorBox::Kind::Virtual1 : MonitorBox::Kind::Virtual2;
      b.name = L"扩展屏";
    } else {
      b.name = m.name.empty() ? L"显示器" : m.name;
    }
    for (std::size_t i = 0; i < screens.size(); ++i) {
      if (m.virtualSlot < 0 || screens[i].output != m.deviceName) continue;
      b.name = wide(screens[i].name);
      b.kind = i % 2 == 0 ? MonitorBox::Kind::Virtual1 : MonitorBox::Kind::Virtual2;  // as its card
    }
    boxes.push_back(std::move(b));
  }
  return boxes;
}

bool LiveHostViewModel::autostart() const { return autostartEnabled(); }

void LiveHostViewModel::setAutostart(bool on) {
  if (!options_.persistent) return;
  if (!setAutostartEnabled(on)) ed::log::warn("the autostart entry could not be changed");
  changed();
}

LiveHostViewModel::Size LiveHostViewModel::primaryScreen() const {
  MONITORINFO mi{sizeof mi};
  if (GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi))
    return {mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top};
  return {GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
}

// ---------------------------------------------------------------- command line
void LiveHostViewModel::print(const json& line) const {
  if (!options_.commandLine) return;
  const std::string text = line.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
  std::fwrite(text.data(), 1, text.size(), stdout);
  std::fflush(stdout);
}

void LiveHostViewModel::connectCommandLine(const std::vector<CliConnection>& connections,
                                           const StreamOverrides& overrides) {
  for (std::size_t i = 0; i < connections.size(); ++i) {
    const CliConnection& c = connections[i];
    CliState state;
    state.address = utf8(c.address);
    const auto endpoint = parseAddress(c.address);
    ScreenManager::Started started{ConnectResult::Unknown, 0};
    if (manager_ && endpoint) {
      AttemptRequest request;
      request.address = *endpoint;
      if (!c.code.empty()) request.code = c.code;
      request.noVirtual = c.noVirtual;
      request.adjust = [overrides, encrypt = c.encrypt](ScreenSettings& s) {
        if (overrides.encoder) s.encoder = *overrides.encoder;
        if (overrides.width) s.width = *overrides.width;
        if (overrides.height) s.height = *overrides.height;
        if (overrides.fps) s.fps = *overrides.fps;
        if (overrides.kbps) s.kbps = *overrides.kbps;
        s.encrypt = encrypt;
      };
      started = manager_->connectAddress(request);
    }
    state.attempt = started.attempt;
    state.failed = started.result != ConnectResult::Started;
    {
      std::lock_guard lock(cliMutex_);
      cli_.push_back(state);
    }
    print({{"event", "attempt"}, {"index", i}, {"address", state.address}, {"ok", !state.failed}});
  }
}

void LiveHostViewModel::onSessionStatus(int attempt, const Screen& screen, const SessionStatus& status) {
  if (log_)
    log_->write({{"t_us", net::nowUs()},
                 {"event", "status"},
                 {"screen", screen.peerId},
                 {"state", toString(status.state)},
                 {"error", toString(status.error)},
                 {"detail", status.detail}});
  std::size_t index = 0;
  bool authenticated = false;
  {
    std::lock_guard lock(cliMutex_);
    const auto it = std::find_if(cli_.begin(), cli_.end(),
                                 [attempt](const CliState& c) { return attempt != 0 && c.attempt == attempt; });
    if (it == cli_.end()) return;
    index = static_cast<std::size_t>(it - cli_.begin());
    if (status.state == SessionState::Streaming) it->streamed = true;
    if (status.state == SessionState::Failed) it->failed = true;
    authenticated = status.authenticated;
  }
  if (status.state == SessionState::Connecting && authenticated) {
    print({{"event", "handshake"},
           {"index", index},
           {"ok", true},
           {"paired", status.newlyPaired},
           {"peer_id", status.peerId},
           {"peer_name", status.peerName}});
  } else if (status.state == SessionState::Streaming) {
    print({{"event", "streaming"},
           {"index", index},
           {"output", utf8(status.output)},
           {"virtual", screen.virtualScreen},
           {"encrypted", screen.settings.encrypt},
           {"width", screen.settings.width},
           {"height", screen.settings.height}});
  } else if (status.state == SessionState::Failed) {
    print({{"event", authenticated ? "failed" : "handshake"},
           {"index", index},
           {"ok", false},
           {"error", toString(status.error)},
           {"detail", status.detail}});
  }
}

bool LiveHostViewModel::commandLineSucceeded() {
  json list = json::array();
  bool ok = true;
  {
    std::lock_guard lock(cliMutex_);
    for (std::size_t i = 0; i < cli_.size(); ++i) {
      const CliState& c = cli_[i];
      ok = ok && c.streamed && !c.failed && c.frames > 0;
      list.push_back({{"index", i}, {"streamed", c.streamed}, {"failed", c.failed}, {"frames", c.frames}});
    }
    ok = ok && !cli_.empty();
  }
  print({{"event", "end"}, {"ok", ok}, {"connections", list}});
  return ok;
}

// Control thread.
void LiveHostViewModel::logStats(const std::string& peerId, int attempt, const SessionStats& s) {
  {
    std::lock_guard lock(cliMutex_);
    for (CliState& c : cli_)
      if (attempt != 0 && c.attempt == attempt) c.frames += s.frames;
  }
  if (!log_) return;
  json line = {{"t_us", s.timeUs},
               {"screen", peerId},
               {"state", toString(s.state)},
               {"sent_fps", s.sentFps},
               {"kbps", s.kbps},
               {"packets", s.packets},
               {"keyframes", s.keyframes},
               {"cross_adapter", s.crossAdapter}};
  if (!s.encoder.empty()) line["encoder"] = s.encoder;
  if (s.captureToSendMedianUs) line["capture_to_send_us"] = *s.captureToSendMedianUs;
  if (s.captureToSendP95Us) line["capture_to_send_p95_us"] = *s.captureToSendP95Us;
  if (s.encodeUs) line["encode_us"] = *s.encodeUs;
  if (s.keyframes) {
    line["keyframe_bytes"] = s.keyframeBytes;
    line["keyframe_send_us"] = s.keyframeSendUs;
  }
  if (s.processCpuPercent) line["process_cpu_pct"] = *s.processCpuPercent;
  if (s.report) {
    const auto& r = *s.report;
    line["display"] = {{"packets_received", r.packetsReceived}, {"frames_completed", r.framesCompleted},
                       {"frames_dropped", r.framesDropped},     {"jitter_us", r.jitterUs},
                       {"latency_us", r.latencyUs},             {"decode_us", r.decodeUs},
                       {"render_fps", r.renderFpsX100 / 100.0}, {"recv_kbps", r.recvKbps}};
  }
  log_->write(line);
}

}  // namespace ed::host
