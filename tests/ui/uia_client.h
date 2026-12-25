// SPDX-License-Identifier: GPL-3.0-only
// A UI Automation client for tests: it runs on a thread of its own while the test's thread, which owns the
// windows, answers through its message loop.
#pragma once
#include <gtest/gtest.h>

#include <windows.h>

#include <ole2.h>

#include <UIAutomation.h>
#include <wrl/client.h>

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace ed::ui::uitest {

class UiaClient {
 public:
  Microsoft::WRL::ComPtr<IUIAutomation> automation;

  // Returns when `body` has; the thread is joined whatever failed.
  static void run(const std::function<void(UiaClient&)>& body) {
    UiaClient client;
    std::atomic<bool> done{false};
    std::thread thread([&] {
      const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      EXPECT_EQ(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(&client.automation)),
                S_OK);
      if (client.automation) body(client);
      client.automation.Reset();
      if (SUCCEEDED(com)) CoUninitialize();
      done = true;
    });
    // No way out before the thread ends: a call of its into a window of ours waits for these messages. UI
    // Automation gives up on a call by itself, and ctest on the test.
    while (!done) {
      MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
      MSG msg;
      // Bounded: an animating window can keep the queue filled for good.
      for (int i = 0; i < 100 && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++i) DispatchMessageW(&msg);
      if (client.wanted_.load()) {
        client.action_();
        client.wanted_ = false;
      }
    }
    thread.join();
  }

  // Runs `action` on the windows' thread and waits for it.
  void onUi(std::function<void()> action) {
    action_ = std::move(action);
    wanted_ = true;
    while (wanted_) Sleep(2);
  }
  bool waitFor(const std::function<bool()>& met) {
    for (int i = 0; i < 500 && !met(); ++i) Sleep(10);
    return met();
  }

  std::vector<Microsoft::WRL::ComPtr<IUIAutomationElement>> children(IUIAutomationElement* of) {
    std::vector<Microsoft::WRL::ComPtr<IUIAutomationElement>> out;
    Microsoft::WRL::ComPtr<IUIAutomationCondition> any;
    Microsoft::WRL::ComPtr<IUIAutomationElementArray> found;
    automation->CreateTrueCondition(&any);
    of->FindAll(TreeScope_Children, any.Get(), &found);
    int n = 0;
    if (found) found->get_Length(&n);
    for (int i = 0; i < n; ++i) {
      Microsoft::WRL::ComPtr<IUIAutomationElement> e;
      if (SUCCEEDED(found->GetElement(i, &e))) out.push_back(e);
    }
    return out;
  }
  static std::wstring name(IUIAutomationElement* of) {
    BSTR s = nullptr;
    std::wstring out;
    if (SUCCEEDED(of->get_CurrentName(&s)) && s) out = s;
    SysFreeString(s);
    return out;
  }

 private:
  std::function<void()> action_;
  std::atomic<bool> wanted_{false};
};

}  // namespace ed::ui::uitest
