// SPDX-License-Identifier: GPL-3.0-only
// The UI thread's task queue, timer and system notifications, for LiveHostViewModel.
#pragma once
#ifdef _WIN32
#include <windows.h>
#else
#include <memory>
#endif

#include <functional>
#include <mutex>
#include <vector>

namespace ed::host {

// Runs tasks posted from any thread on the thread that created the object (which must pump messages). On
// Windows its hidden top-level window also gets the broadcasts and a timer; on macOS the thread is the main
// thread.
class UiDispatcher {
 public:
  UiDispatcher();
  ~UiDispatcher();  // drops tasks that have not run
  UiDispatcher(const UiDispatcher&) = delete;
  UiDispatcher& operator=(const UiDispatcher&) = delete;
  void post(std::function<void()> task);
  std::function<void()> onTimer;          // every 250 ms
  std::function<void()> onDisplayChange;  // WM_DISPLAYCHANGE / the screen parameters changed
  std::function<void()> onResume;         // the computer woke up

 private:
#ifdef _WIN32
  static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
  void run();
  HWND hwnd_ = nullptr;
  std::mutex mutex_;  // guards tasks_
  std::vector<std::function<void()>> tasks_;
#else
  struct Impl;
  std::shared_ptr<Impl> impl_;  // queued blocks hold it too
#endif
};

}  // namespace ed::host
