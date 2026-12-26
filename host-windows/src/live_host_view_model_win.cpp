// SPDX-License-Identifier: GPL-3.0-only
// The Windows side of LiveHostViewModel: UiDispatcher, the driver component and its installer, autostart.
#include "live_host_view_model.h"

#include <windows.h>

#include <shellapi.h>

#include <algorithm>

#include "autostart.h"
#include "ed/host/driver_status.h"
#include "ed/host/gpu.h"
#include "ed/log/log.h"
#include "live_host_platform.h"

namespace ed::host {
namespace {

constexpr UINT kRunTasks = WM_APP + 1;
constexpr const wchar_t* kDispatcherClass = L"EdHostDispatcher";
std::filesystem::path besideExe(const wchar_t* name) {
  std::wstring path(32768, L'\0');
  path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
  return std::filesystem::path(path).parent_path() / name;
}

}  // namespace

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

std::uint64_t tickMs() { return static_cast<std::uint64_t>(GetTickCount64()); }

void localTime(std::time_t time, std::tm& out) { localtime_s(&out, &time); }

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

// ------------------------------------------------------------ per platform
void LiveHostViewModel::platformOpen() {
  installer_ = std::make_shared<Installer>();
  installer_->dispatcher = &dispatcher_;
}

void LiveHostViewModel::platformClose() {
  if (installer_) {
    std::lock_guard lock(installer_->mutex);
    installer_->dispatcher = nullptr;
  }
}

void LiveHostViewModel::platformTick() {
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

void LiveHostViewModel::queryDriver() {
  const std::uint64_t now = GetTickCount64();
  if (!manager_->displaysKnown() || (driverQueriedMs_ && now - driverQueriedMs_ < 2000)) return;
  driverQueriedMs_ = now;
  const DriverStatus status = queryDriverStatus();
  driver_ = status.state;
  updateAvailable_ = status.updateAvailable;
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
    const std::filesystem::path setup = besideExe(L"wifidisplay-driver-setup.exe");
    std::error_code ec;
    if (!std::filesystem::exists(setup, ec)) {
      problem = L"找不到安装程序 wifidisplay-driver-setup.exe，请重新安装本软件";
    } else {
      const std::filesystem::path log =
          std::filesystem::temp_directory_path(ec) / (L"wifidisplay-driver-setup-" + std::to_wstring(GetCurrentProcessId()) + L".log");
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

}  // namespace ed::host
