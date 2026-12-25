// SPDX-License-Identifier: GPL-3.0-only
// The real view model: ed::host::ScreenManager with real sessions, discovery, the virtual display driver, the
// GPU list of this machine and the host log (docs/02-architecture.md section 3.3).
//
// Threading: everything public and all state belong to the UI thread (the one that constructs the object).
// Other threads only post tasks to it through a hidden window; the log writer is thread safe and also written
// from the sessions' control threads.
#pragma once
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include "ed/host/driver_status.h"
#endif
#include "ed/host/platform_types.h"
#include "ed/host/screen_manager.h"
#include "ed/net/mdns.h"
#include "ed/util/json_file.h"
#include "driver_card.h"
#include "host_view_model.h"
#include "ui_dispatcher.h"

namespace ed::host {

// What the command line may change for its run; kept with the screen once it has connected.
struct StreamOverrides {
  std::optional<ed::codec::EncoderKind> encoder;
  std::optional<int> width, height, fps, kbps;
};

// One --connect of the command line.
struct CliConnection {
  std::wstring address;
  std::string code;  // --pair, empty = none
  bool encrypt = false;
  bool noVirtual = false;
};

// %LOCALAPPDATA%\ExtendedDisplay (macOS: ~/Library/Application Support/ExtendedDisplay, mode 0700), or
// ED_DATA_DIR.
std::filesystem::path dataDirectory();

class LiveHostViewModel : public IHostViewModel {
 public:
  struct Options {
    std::filesystem::path dataDir;
    // False (screenshot of the empty state): nothing is read, written, probed or searched.
    bool persistent = true;
    bool commandLine = false;  // no automatic connections, JSON lines on stdout
  };

  explicit LiveHostViewModel(Options options);
  ~LiveHostViewModel() override;  // shutdown()

  std::vector<ScreenInfo> screens() const override;
  void updateScreen(const ScreenInfo& s) override;
  void connect(int screenId) override;
  void disconnect(int screenId) override;
  void remove(int screenId) override;
  std::vector<OnlineDisplay> onlineDisplays() const override;
  QuickConnect connectOnline(const std::wstring& id) override;
  void setBackgroundBrowsing(bool on) override;
  std::vector<NearbyScreen> nearby() const override;
  std::wstring nearbyMessage() const override { return nearbyMessage_; }
  void activateNearby(const std::wstring& id) override;
  PairDialogState pairDialog() const override { return dialog_; }
  void submitCode(const std::wstring& code) override;
  void closePairDialog() override;
  DriverCardState driverCard() const override;
  void installDriver() override;
  std::vector<MonitorBox> monitors() const override;
  bool autostart() const override;
  void setAutostart(bool on) override;
  bool lowLatencyAvailable() const override { return lowLatencyAvailable_; }
  bool lowLatency() const override { return manager_ && manager_->lowLatency(); }
  void setLowLatency(bool on) override;
  void setConnectPageVisible(bool visible) override;
  std::vector<GpuChoice> gpuChoices() const override;
  std::wstring appVersion() const override { return L"" ED_VERSION; }
  std::wstring computerName() const override;

  bool live() const override { return true; }
  void connectAddress(const std::wstring& address) override;
  ConnectStatus connectStatus() const override { return connect_; }
  void cancelConnect() override;
  Size primaryScreen() const override;

  // ---- command line
  void connectCommandLine(const std::vector<CliConnection>& connections, const StreamOverrides& overrides);
  // Prints the "end" line. True when every connection streamed and none failed. Call after shutdown().
  bool commandLineSucceeded();

  // Ends every session (Bye), removes the virtual screens and writes the last log lines.
  void shutdown();

 private:
  struct Gpu {
    GpuChoice choice;
    LUID luid{};
  };
  // What the dialog pairs with, or what the typed address led to.
  struct Target {
    net::Endpoint address;
    std::string peerId;
    std::wstring name;
    int attempt = 0;
  };
  struct CliState {
    int attempt = 0;
    std::string address;
    bool failed = false, streamed = false;
    std::uint64_t frames = 0;
  };

  // A connection picked in the tray menu, until it streams or fails.
  struct Quick {
    int screenId = 0;  // 0 while only the attempt is known
    int attempt = 0;
    bool saved = true;
    std::wstring name;
  };

  // ---- per platform
  void platformOpen();   // end of the constructor's setup, persistent runs only
  void platformClose();  // destructor
  void platformTick();   // every 250 ms, after the manager's

  void onManagerChanged();
  void followQuick();
  // Why there are no virtual screens, asked anew at most every 2 s while there are none.
  void queryDriver();
  void onSessionStatus(int attempt, const Screen& screen, const SessionStatus& status);
  void followAttempts();
  void openDialog(const Target& target);
  void onTimer();
  void changed() const;
  void logStats(const std::string& peerId, int attempt, const SessionStats& stats);
  void print(const nlohmann::json& line) const;

  const Options options_;
  std::unique_ptr<util::JsonlWriter> log_;
  std::vector<Gpu> gpus_;  // without the 自动选择 entry
  std::thread gpuThread_;
  bool lowLatencyAvailable_ = false;

  net::MdnsBrowser browser_;
  std::unique_ptr<ScreenManager> manager_;
  UiDispatcher dispatcher_;  // destroyed first of the two users of the manager: its tasks are dropped

  ConnectStatus connect_;
  std::optional<Target> typed_;  // the typed address being connected to
  std::optional<Target> dialogTarget_;
  PairDialogState dialog_;
  std::wstring nearbyMessage_;
  int nearbyAttempt_ = 0;
  std::map<int, std::wstring> notices_;  // by screen id: a refusal to show in its row
  std::vector<Quick> quick_;
#ifdef _WIN32
  Install install_ = Install::Idle;
  DriverState driver_ = DriverState::NotInstalled;  // why there is no virtual screen
  bool updateAvailable_ = false;                    // the component lacks the 75 Hz modes
  bool updatingModes_ = false;                      // the installation was started for that
  std::uint64_t driverQueriedMs_ = 0;
  std::wstring installProblem_;
  int installChecks_ = 0;
  struct Installer;
  std::shared_ptr<Installer> installer_;
#else
  CaptureAccess access_ = CaptureAccess::Allowed;
  bool allowedAtStart_ = true;
  bool asked_ = false;  // 打开系统设置 was used: look for the grant
  std::int64_t checkedMs_ = 0;
  struct Probe;  // asks a new process, which sees a grant this one does not
  std::shared_ptr<Probe> probe_;
#endif
  std::mutex cliMutex_;  // guards cli_
  std::vector<CliState> cli_;
  std::int64_t lastRefresh_ = 0;
};

}  // namespace ed::host
