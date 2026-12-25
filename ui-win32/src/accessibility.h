// SPDX-License-Identifier: GPL-3.0-only
// UI Automation for the controls that take the keyboard (Widget::tabStop). Only what Windows 7 has is used.
// Providers run on the window's (STA) thread and name their control by id, so that one kept by a screen reader
// after the control or the window is gone answers UIA_E_ELEMENTNOTAVAILABLE.
#pragma once
#include <windows.h>

#include <ole2.h>

#include <UIAutomation.h>
#include <wrl/client.h>

#include <deque>
#include <map>
#include <memory>

namespace ed::ui {

class Widget;
class Window;

struct AccessibilityEvent {
  enum class Kind { Focus, Toggled, Structure };
  Kind kind;
  unsigned id;  // of the control; 0 for Structure
};

// Shared by a window and its providers.
struct AccessibilityLink {
  Window* window = nullptr;  // null once the window is destroyed
  // Events wait here for the message loop: raising one dispatches window messages, which would destroy a closed
  // layer while its own callback is still running.
  std::deque<AccessibilityEvent> pending;
  bool posted = false, delivering = false;
  std::map<unsigned, bool> told;  // the state of each switch as clients last had it
};

namespace accessibility {

// The provider of the window: its children are the tab stops of the top layer.
Microsoft::WRL::ComPtr<IRawElementProviderFragmentRoot> rootProvider(Window& window);
LRESULT returnRootProvider(Window& window, WPARAM w, LPARAM l);

// Notes how the switches of the top layer stand, before anything changes them.
void remember(Window& window);

// Events; they cost nothing while no client listens. Queued, then raised by deliver() when the posted message
// eventMessage() arrives.
UINT eventMessage();
void deliver(const std::shared_ptr<AccessibilityLink>& link);
void focusChanged(Window& window);
void toggled(Window& window, const Widget& control);
void structureChanged(Window& window);
void windowDestroyed(Window& window, HWND hwnd);

}  // namespace accessibility
}  // namespace ed::ui
