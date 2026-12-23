// SPDX-License-Identifier: GPL-3.0-only
// The macOS side of LiveHostViewModel: UiDispatcher, the screen recording permission in the place of the
// driver component (docs/02-architecture.md section 3.4), autostart.
#import <AppKit/AppKit.h>
#import <ServiceManagement/ServiceManagement.h>
#import <SystemConfiguration/SystemConfiguration.h>

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>

#include "ed/host/mac_permissions.h"
#include "ed/log/log.h"
#include "live_host_platform.h"
#include "live_host_view_model.h"
#import "ui_common.h"

namespace ed::host {

std::string utf8(const std::wstring& text) { return std::string(ed::mac::ns(text).UTF8String ?: ""); }

std::wstring wide(const std::string& text) {
  NSString* s = [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
  // Text from the network that is not UTF-8 still shows something.
  if (!s) s = [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSISOLatin1StringEncoding];
  return ed::mac::ws(s);
}

std::string computerName() {
  NSString* name = CFBridgingRelease(SCDynamicStoreCopyComputerName(nullptr, nullptr));
  if (name.length) return name.UTF8String;
  char host[256] = {};
  if (gethostname(host, sizeof host - 1) != 0 || !host[0]) return "Mac";
  return host;
}

std::uint64_t tickMs() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1'000'000; }

void localTime(std::time_t time, std::tm& out) { localtime_r(&time, &out); }

std::filesystem::path dataDirectory() {
  if (const char* dir = std::getenv("ED_DATA_DIR"); dir && *dir) return dir;
  NSString* support =
      NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject;
  if (!support) return std::filesystem::temp_directory_path() / "ExtendedDisplay";
  return std::filesystem::path(support.fileSystemRepresentation) / "ExtendedDisplay";
}

// ------------------------------------------------------------ UiDispatcher
struct UiDispatcher::Impl {
  std::atomic<bool> alive{true};
  NSTimer* timer = nil;
  id screens = nil, wake = nil;
};

UiDispatcher::UiDispatcher() : impl_(std::make_shared<Impl>()) {
  // Only the main thread uses the callbacks and destroys the object.
  impl_->timer = [NSTimer timerWithTimeInterval:0.25
                                        repeats:YES
                                          block:^(NSTimer*) {
                                            if (onTimer) onTimer();
                                          }];
  // Common modes: it goes on while a menu is open.
  [NSRunLoop.mainRunLoop addTimer:impl_->timer forMode:NSRunLoopCommonModes];
  impl_->screens = [NSNotificationCenter.defaultCenter
      addObserverForName:NSApplicationDidChangeScreenParametersNotification
                  object:nil
                   queue:NSOperationQueue.mainQueue
              usingBlock:^(NSNotification*) {
                if (onDisplayChange) onDisplayChange();
              }];
  impl_->wake = [NSWorkspace.sharedWorkspace.notificationCenter addObserverForName:NSWorkspaceDidWakeNotification
                                                                           object:nil
                                                                            queue:NSOperationQueue.mainQueue
                                                                       usingBlock:^(NSNotification*) {
                                                                         if (onResume) onResume();
                                                                       }];
}

UiDispatcher::~UiDispatcher() {
  impl_->alive = false;
  [impl_->timer invalidate];
  [NSNotificationCenter.defaultCenter removeObserver:impl_->screens];
  [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:impl_->wake];
}

void UiDispatcher::post(std::function<void()> task) {
  const std::shared_ptr<Impl> impl = impl_;
  dispatch_async(dispatch_get_main_queue(), ^{
    if (impl->alive) task();
  });
}

// ------------------------------------------------------------ permission
// macOS keeps the old answer for a running program; a new process of the same program sees the grant.
struct LiveHostViewModel::Probe {
  bool running = false;
  UiDispatcher* dispatcher = nullptr;  // null once the view model is gone; main thread only
};

void LiveHostViewModel::platformOpen() {
  ::chmod(options_.dataDir.c_str(), 0700);
  allowedAtStart_ = screenCaptureAllowed();
  access_ = allowedAtStart_ ? CaptureAccess::Allowed : CaptureAccess::Needed;
  probe_ = std::make_shared<Probe>();
  probe_->dispatcher = &dispatcher_;
}

void LiveHostViewModel::platformClose() {
  if (probe_) probe_->dispatcher = nullptr;
}

void LiveHostViewModel::platformTick() {
  const auto now = static_cast<std::int64_t>(tickMs());
  queryDriver();
  if (now - lastRefresh_ >= 30'000) {
    lastRefresh_ = now;
    changed();  // "上次连接 N 分钟前" moves on by itself
  }
}

// Looks for the permission again (the name is the one of the Windows side, where the driver is asked).
void LiveHostViewModel::queryDriver() {
  if (allowedAtStart_ || access_ == CaptureAccess::Restart || !probe_ || probe_->running) return;
  const auto now = static_cast<std::int64_t>(tickMs());
  if (now - checkedMs_ < (asked_ ? 2000 : 10'000)) return;
  checkedMs_ = now;
  if (screenCaptureAllowed()) {
    access_ = CaptureAccess::Restart;
    dispatcher_.post([this] { changed(); });
    return;
  }
  NSTask* task = [NSTask new];
  task.executableURL = NSBundle.mainBundle.executableURL;
  task.arguments = @[ @"--check-screen-capture" ];
  const std::shared_ptr<Probe> probe = probe_;
  task.terminationHandler = ^(NSTask* done) {
    const bool granted = done.terminationStatus == 0;
    dispatch_async(dispatch_get_main_queue(), ^{
      probe->running = false;
      if (!probe->dispatcher || !granted) return;
      probe->dispatcher->post([this] {
        access_ = CaptureAccess::Restart;
        changed();
      });
    });
  };
  probe->running = [task launchAndReturnError:nullptr];
}

// ---------------------------------------------------------------- virtual screens
DriverCardState LiveHostViewModel::driverCard() const {
  if (!manager_) return {};
  return driverCardFor(PermissionCardInput{access_, virtualDisplaysSupported()});
}

// The card's button.
void LiveHostViewModel::installDriver() {
  if (access_ == CaptureAccess::Needed) {
    asked_ = true;
    requestScreenCapture();  // also puts this program into the list of System Settings
    [NSWorkspace.sharedWorkspace
        openURL:[NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture"]];
  } else if (access_ == CaptureAccess::Restart) {
    // A helper starts the program again once this one is gone, then this one ends the complete way.
    NSBundle* bundle = NSBundle.mainBundle;
    NSTask* task = [NSTask new];
    task.executableURL = [NSURL fileURLWithPath:@"/bin/sh"];
    const bool app = [bundle.bundlePath hasSuffix:@".app"];
    task.arguments = @[
      @"-c",
      app ? @"while /bin/kill -0 \"$1\" 2>/dev/null; do /bin/sleep 0.2; done; exec /usr/bin/open -n \"$2\""
          : @"while /bin/kill -0 \"$1\" 2>/dev/null; do /bin/sleep 0.2; done; exec \"$2\"",
      @"sh", [NSString stringWithFormat:@"%d", getpid()], app ? bundle.bundlePath : bundle.executablePath
    ];
    NSError* error = nil;
    if (![task launchAndReturnError:&error]) {
      ed::log::warn("could not start the program again: {}", error.localizedDescription.UTF8String);
      return;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
      [NSApp terminate:nil];
    });
  }
}

// ---------------------------------------------------------------- autostart
bool LiveHostViewModel::autostart() const { return SMAppService.mainAppService.status == SMAppServiceStatusEnabled; }

void LiveHostViewModel::setAutostart(bool on) {
  if (!options_.persistent) return;
  SMAppService* service = SMAppService.mainAppService;
  NSError* error = nil;
  const BOOL done = on ? [service registerAndReturnError:&error] : [service unregisterAndReturnError:&error];
  if (!done) ed::log::warn("the login item could not be changed: {}", error.localizedDescription.UTF8String);
  // The user has switched it off in System Settings before: only they can switch it on again.
  if (on && service.status == SMAppServiceStatusRequiresApproval) [SMAppService openSystemSettingsLoginItems];
  changed();
}

LiveHostViewModel::Size LiveHostViewModel::primaryScreen() const {
  const CGRect bounds = CGDisplayBounds(CGMainDisplayID());
  return {static_cast<int>(bounds.size.width), static_cast<int>(bounds.size.height)};
}

}  // namespace ed::host
