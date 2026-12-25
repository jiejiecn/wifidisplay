// SPDX-License-Identifier: GPL-3.0-only
// Top-level window with custom drawn title bar, Direct2D rendering, DPI handling and offscreen PNG rendering.
#pragma once
#include <windows.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ed/ui/widget.h"

namespace ed::ui {

struct AccessibilityLink;

class Window {
 public:
  struct Config {
    std::wstring title = L"Window";
    float width = 896, height = 560;  // logical px (96 DPI), including the 1 px border
    bool resizable = true;  // false: the size above is the only one, and there is no maximizing
    std::wstring caption;   // drawn in the title bar instead of the title, when not empty
    // Tells UI Automation about the tab stops of the top layer. Off: the window is left to Windows.
    bool uiAutomation = false;
  };

  explicit Window(Config cfg);
  virtual ~Window();
  Window(const Window&) = delete;
  Window& operator=(const Window&) = delete;

  // Create the native window (interactive mode). Without it the window can still render offscreen.
  bool create(HINSTANCE inst);
  void show(int cmdShow = SW_SHOW);
  HWND hwnd() const { return hwnd_; }
  static int runMessageLoop();

  // Size used by renderToPng() instead of the configured one (--window).
  void setRenderSize(float width, float height) {
    cfg_.width = width;
    cfg_.height = height;
  }
  // Offscreen render at 96 DPI of the full window (title bar + border) into a PNG file.
  bool renderToPng(const std::wstring& path);

  Widget& root() { return *root_; }
  const Config& config() const { return cfg_; }
  float dpiScale() const { return static_cast<float>(dpi_) / 96.0f; }
  Size logicalSize() const { return {width_, height_}; }
  bool maximized() const { return maximized_; }
  bool fullscreen() const { return fullscreen_; }
  void setFullscreen(bool on);
  void setTitle(const std::wstring& t);
  // Hide the custom title bar (keeps the 1 px border). Used for the chrome-less runtime screenshot.
  void setTitleBarHidden(bool hidden);
  bool titleBarHidden() const { return titleHidden_; }

  void invalidate();
  // Repaints that part (logical px) only: the rest of the window keeps its pixels.
  void invalidate(const Rect& area);
  void relayout();
  int setTimer(UINT ms, std::function<void()> fn);
  void killTimer(int id);

  // Modal layers above the content (dialogs, dropdown popups). Only the top one receives input; closed ones are
  // destroyed at the next message, so a layer may close itself from its own callback.
  void setOverlay(std::unique_ptr<Widget> w);   // replaces every layer
  void pushOverlay(std::unique_ptr<Widget> w);  // on top of the others
  void closeOverlay();                          // the top one
  void closeOverlay(const Widget* layer);       // that one and those above it; nothing when it is gone
  void closeAllOverlays();
  bool hasOverlay() const { return !overlays_.empty(); }
  Widget* topOverlay() const { return overlays_.empty() ? nullptr : overlays_.back().get(); }
  // True when `w` belongs to the layer that receives input (the content when there is no overlay).
  bool inTopLayer(const Widget& w) const;

  // The controls of the top layer that take the keyboard, in Tab order (that of the tree).
  std::vector<Widget*> tabStops() const;
  Widget* keyFocus() const { return focus_; }
  // Null clears it. A widget that is not among tabStops(), or is disabled, is refused.
  void setKeyFocus(Widget* w);
  // A switch among the tab stops changed: told to screen readers.
  void notifyToggled(const Widget& w);
  // What the UI Automation providers know this window by.
  const std::shared_ptr<AccessibilityLink>& accessibilityLink();

 protected:
  // Position root children inside `area` (logical px, below the title bar, inside the border).
  virtual void layoutContent(const Rect& area) { (void)area; }
  // Behind everything, the title bar included: the whole window, by default the backdrop of cosmos.h.
  virtual void paintBackground(Canvas& c);
  // WM_CLOSE (taskkill, scripts): the window really closes; default destroys it.
  virtual void onCloseRequested();
  // The user's close (title bar button, Alt+F4, the task bar's menu). A window with a tray icon hides instead.
  virtual void onUserClose() { onCloseRequested(); }
  // A registered window message (RegisterWindowMessage); return true when handled.
  virtual bool onRegisteredMessage(UINT message) {
    (void)message;
    return false;
  }
  // The pointer moved within the window (logical px), or left it.
  virtual void onPointer(std::optional<Point> at) { (void)at; }
  // Key press (virtual key code); return true when handled. Escape closes popups before this is called.
  virtual bool onKeyDown(UINT vk) {
    (void)vk;
    return false;
  }
  float titleBarHeight() const { return (fullscreen_ || titleHidden_) ? 0.0f : theme::titleBarHeight; }
  float borderWidth() const { return (maximized_ || fullscreen_) ? 0.0f : 1.0f; }

 private:
  static LRESULT CALLBACK wndProcThunk(HWND, UINT, WPARAM, LPARAM);
  LRESULT wndProc(HWND, UINT, WPARAM, LPARAM);

  void paintAll(Canvas& c);
  void paintTitleBar(Canvas& c);
  void paintWindow();
  void ensureTarget();
  void updateSizeFromClient();
  Rect contentArea() const;
  Rect titleButtonRect(int idx) const;  // 0 min, 1 max (only when resizable), 2 close
  SIZE fixedSize() const;               // physical px of a window that is not resizable
  int titleButtonAt(Point p) const;     // -1 none
  Point toLogical(LPARAM lp) const;
  void handleMouseMove(Point p);
  void handleMouseDown(Point p);
  void handleMouseUp(Point p);
  void setHover(Widget* w);
  void releasePressed();
  void syncNativeLayers();
  Widget& inputLayer() const { return overlays_.empty() ? *root_ : *overlays_.back(); }
  friend class Widget;
  void forget(const Widget* w);  // it is being destroyed
  void dropHiddenFocus();
  bool handleFocusKey(UINT vk, bool repeat);
  void notifyLayersChanged(bool hadControls);
  void forgetToldStates();  // of controls in no layer any more
  // The top overlay takes the mouse at `p`; false when the title bar buttons stay usable there.
  bool overlayTakes(Point p) const;
  void applyDpi(UINT dpi, const RECT* suggested);
  void updateIcons();  // title bar, taskbar and Alt+Tab icons at the sizes of the current DPI
  LRESULT hitTestNc(LPARAM lp);

  Config cfg_;
  HWND hwnd_ = nullptr;
  HINSTANCE inst_ = nullptr;
  HICON bigIcon_ = nullptr, smallIcon_ = nullptr;
  HBRUSH editBrush_ = nullptr;  // behind native EDITs
  UINT dpi_ = 96;
  float width_ = 0, height_ = 0;
  bool titleHidden_ = false;
  bool maximized_ = false, fullscreen_ = false, active_ = true, trackingLeave_ = false;
  WINDOWPLACEMENT savedPlacement_{};
  LONG_PTR savedStyle_ = 0;

  std::unique_ptr<Widget> root_;
  std::vector<std::unique_ptr<Widget>> overlays_;  // bottom first
  std::vector<std::unique_ptr<Widget>> graveyard_;
  Widget* hover_ = nullptr;
  Widget* pressed_ = nullptr;
  Widget* focus_ = nullptr;
  std::shared_ptr<AccessibilityLink> accessibility_;  // made with the first layer or UI Automation request
  int titleHover_ = -1, titlePressed_ = -1;

  ComPtr<ID2D1HwndRenderTarget> rt_;
  BitmapCache bitmaps_;  // of rt_
  std::map<int, std::function<void()>> timers_;
  int nextTimer_ = 1;
};

// Per-monitor DPI helpers (loaded dynamically; fall back gracefully on Windows 7).
namespace dpi {
void enablePerMonitorAwareness();  // call at startup (manifest also declares PMv2)
UINT forWindow(HWND hwnd);
UINT forSystem();
int systemMetric(int index, UINT dpi);  // GetSystemMetrics at that DPI, where Windows can
}  // namespace dpi

}  // namespace ed::ui
