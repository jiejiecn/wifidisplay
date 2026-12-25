// SPDX-License-Identifier: GPL-3.0-only
#include "ed/ui/window.h"

#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

#include "accessibility.h"
#include "ed/ui/app_icon.h"
#include "ed/ui/cosmos.h"
#include "ed/ui/icons.h"

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

namespace ed::ui {

// ------------------------------------------------------------------ DPI utils
namespace dpi {

void enablePerMonitorAwareness() {
  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  if (!user32) return;
  using SetCtxFn = BOOL(WINAPI*)(HANDLE);
  auto setCtx = reinterpret_cast<SetCtxFn>(reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
  if (setCtx && setCtx(reinterpret_cast<HANDLE>(-4))) return;  // PER_MONITOR_AWARE_V2
  using SetAwareFn = BOOL(WINAPI*)();
  auto setAware = reinterpret_cast<SetAwareFn>(reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDPIAware")));
  if (setAware) setAware();
}

UINT forSystem() {
  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  if (user32) {
    using Fn = UINT(WINAPI*)();
    auto fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForSystem")));
    if (fn) return fn();
  }
  HDC dc = GetDC(nullptr);
  int d = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
  if (dc) ReleaseDC(nullptr, dc);
  return d > 0 ? static_cast<UINT>(d) : 96u;
}

UINT forWindow(HWND hwnd) {
  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  if (user32) {
    using Fn = UINT(WINAPI*)(HWND);
    auto fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForWindow")));
    if (fn) {
      UINT d = fn(hwnd);
      if (d) return d;
    }
  }
  return forSystem();
}

int systemMetric(int index, UINT dpi) {
  using Fn = int(WINAPI*)(int, UINT);
  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  auto fn = user32 ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(user32, "GetSystemMetricsForDpi")))
                   : nullptr;
  return fn ? fn(index, dpi) : GetSystemMetrics(index);  // before Windows 10 1607: the system DPI's sizes
}

}  // namespace dpi

// -------------------------------------------------------------------- Window
namespace {
const wchar_t* kClassName = L"EdUiWindowClass";

bool registerClass(HINSTANCE inst, WNDPROC proc) {
  static bool done = false;
  if (done) return true;
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof wc;
  wc.style = CS_DBLCLKS;
  wc.lpfnWndProc = proc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = kClassName;
  wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));  // each window then sets its own sizes (updateIcons)
  if (!RegisterClassExW(&wc)) return false;
  done = true;
  return true;
}
}  // namespace

Window::Window(Config cfg) : cfg_(std::move(cfg)) {
  root_ = std::make_unique<Widget>();
  root_->setOwner(this);
  width_ = cfg_.width;
  height_ = cfg_.height;
  Factories::get();
}

Window::~Window() {
  if (accessibility_ && hwnd_) accessibility::windowDestroyed(*this, hwnd_);
  if (accessibility_) accessibility_->window = nullptr;
  hover_ = pressed_ = focus_ = nullptr;
  while (!overlays_.empty()) overlays_.pop_back();  // top first: a popup refers to the layer below
  graveyard_.clear();
  root_.reset();
  if (hwnd_) {
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
    DestroyWindow(hwnd_);
  }
  if (editBrush_) DeleteObject(editBrush_);
  if (bigIcon_) DestroyIcon(bigIcon_);
  if (smallIcon_) DestroyIcon(smallIcon_);
}

bool Window::create(HINSTANCE inst) {
  inst_ = inst;
  if (!Factories::get().valid()) return false;
  if (!registerClass(inst, &Window::wndProcThunk)) return false;
  DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
  if (!cfg_.resizable) style &= ~static_cast<DWORD>(WS_THICKFRAME | WS_MAXIMIZEBOX);
  UINT sysDpi = dpi::forSystem();
  int w = static_cast<int>(std::lround(cfg_.width * sysDpi / 96.0f));
  int h = static_cast<int>(std::lround(cfg_.height * sysDpi / 96.0f));
  hwnd_ = CreateWindowExW(0, kClassName, cfg_.title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT, w, h, nullptr,
                          nullptr, inst, this);
  if (!hwnd_) return false;
  dpi_ = dpi::forWindow(hwnd_);
  updateIcons();

  // Fit and centre on the work area of the monitor the window opened on, at the real DPI.
  MONITORINFO mi{sizeof mi};
  GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
  const SIZE size = fixedSize();
  const int ww = size.cx, wh = size.cy;
  const int aw = mi.rcWork.right - mi.rcWork.left, ah = mi.rcWork.bottom - mi.rcWork.top;
  SetWindowPos(hwnd_, nullptr, mi.rcWork.left + (aw - ww) / 2, mi.rcWork.top + (ah - wh) / 2, ww, wh,
               SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
  MARGINS m{0, 0, 1, 0};
  DwmExtendFrameIntoClientArea(hwnd_, &m);
  updateSizeFromClient();
  relayout();
  return true;
}

SIZE Window::fixedSize() const {
  MONITORINFO mi{sizeof mi};
  GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
  const LONG w = std::lround(cfg_.width * dpi_ / 96.0f), h = std::lround(cfg_.height * dpi_ / 96.0f);
  return {std::min(w, mi.rcWork.right - mi.rcWork.left), std::min(h, mi.rcWork.bottom - mi.rcWork.top)};
}

void Window::show(int cmd) {
  if (!hwnd_) return;
  if (!cfg_.resizable && cmd == SW_SHOWMAXIMIZED) cmd = SW_SHOWNORMAL;
  ShowWindow(hwnd_, cmd);
  // The first ShowWindow of a process may follow the shortcut's "run maximized" instead of `cmd`.
  if (!cfg_.resizable && IsZoomed(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
  UpdateWindow(hwnd_);
}

int Window::runMessageLoop() {
  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  return static_cast<int>(msg.wParam);
}

void Window::setTitle(const std::wstring& t) {
  cfg_.title = t;
  if (hwnd_) SetWindowTextW(hwnd_, t.c_str());
  invalidate();
}

void Window::setTitleBarHidden(bool hidden) {
  if (titleHidden_ == hidden) return;
  titleHidden_ = hidden;
  if (hwnd_) relayout();
  invalidate();
}

void Window::invalidate() {
  if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void Window::invalidate(const Rect& area) {
  if (!hwnd_) return;
  const float s = dpiScale();
  const RECT px{static_cast<LONG>(std::floor(area.x * s)), static_cast<LONG>(std::floor(area.y * s)),
                static_cast<LONG>(std::ceil(area.right() * s)), static_cast<LONG>(std::ceil(area.bottom() * s))};
  InvalidateRect(hwnd_, &px, FALSE);
}

int Window::setTimer(UINT ms, std::function<void()> fn) {
  int id = nextTimer_++;
  timers_[id] = std::move(fn);
  if (hwnd_) SetTimer(hwnd_, static_cast<UINT_PTR>(id), ms, nullptr);
  return id;
}

void Window::killTimer(int id) {
  if (hwnd_) KillTimer(hwnd_, static_cast<UINT_PTR>(id));
  timers_.erase(id);
}

void Window::onCloseRequested() {
  if (hwnd_) DestroyWindow(hwnd_);
}

void Window::setOverlay(std::unique_ptr<Widget> w) {
  closeAllOverlays();
  pushOverlay(std::move(w));
}

void Window::pushOverlay(std::unique_ptr<Widget> w) {
  const bool had = !tabStops().empty();
  w->setOwner(this);
  setKeyFocus(nullptr);
  setHover(nullptr);
  releasePressed();
  overlays_.push_back(std::move(w));
  overlays_.back()->layoutAll();
  if (cfg_.uiAutomation) accessibility::remember(*this);
  syncNativeLayers();
  invalidate();
  notifyLayersChanged(had);
}

void Window::closeOverlay() {
  if (overlays_.empty()) return;
  Widget* top = overlays_.back().get();
  top->onDismissed();
  if (overlays_.empty() || overlays_.back().get() != top) return;  // closed meanwhile
  const bool had = !tabStops().empty();
  setKeyFocus(nullptr);
  setHover(nullptr);
  releasePressed();
  graveyard_.push_back(std::move(overlays_.back()));
  overlays_.pop_back();
  forgetToldStates();
  top->syncNative();  // no longer in the top layer: hides its native controls
  syncNativeLayers();
  invalidate();
  notifyLayersChanged(had);
}

void Window::closeOverlay(const Widget* layer) {
  const auto present = [this, layer] {
    for (const auto& o : overlays_)
      if (o.get() == layer) return true;
    return false;
  };
  while (present()) closeOverlay();
}

void Window::closeAllOverlays() {
  while (!overlays_.empty()) closeOverlay();
}

bool Window::inTopLayer(const Widget& w) const {
  const Widget* layer = &w;
  while (layer->parent()) layer = layer->parent();
  return layer == &inputLayer();
}

namespace {
void collectTabStops(Widget& w, std::vector<Widget*>& out) {
  if (!w.visible()) return;
  if (w.tabStop) out.push_back(&w);
  for (const auto& c : w.children()) collectTabStops(*c, out);
}

// A control outside the part of its page that shows is scrolled to, ring included.
void bringIntoView(const Widget& w) {
  for (Widget* p = w.parent(); p; p = p->parent())
    if (auto* page = dynamic_cast<Page*>(p)) {
      const Rect ring = w.focusRing();
      const float over = ring.bottom() - page->bounds.bottom(), under = ring.y - page->bounds.y;
      if (over > 0 || under < 0) page->scrollTo(page->scrollY() + (under < 0 ? under : over));
      return;
    }
}
}  // namespace

std::vector<Widget*> Window::tabStops() const {
  std::vector<Widget*> out;
  collectTabStops(inputLayer(), out);
  return out;
}

void Window::setKeyFocus(Widget* w) {
  if (w) {
    const auto stops = tabStops();
    if (std::find(stops.begin(), stops.end(), w) == stops.end() || !w->enabled) return;
  }
  if (w == focus_) return;
  if (Widget* old = focus_) {
    focus_ = nullptr;
    old->focused_ = false;
    old->onFocusChanged(false);
  }
  if (w) {
    // Scrolled first: what the widget shows on getting the focus is placed where it now is.
    bringIntoView(*w);
    focus_ = w;
    w->focused_ = true;
    w->onFocusChanged(true);
    if (hwnd_ && cfg_.uiAutomation) accessibility::focusChanged(*this);
  }
  invalidate();
}

void Window::forget(const Widget* w) {
  if (hover_ == w) hover_ = nullptr;
  if (pressed_ == w) pressed_ = nullptr;
  if (focus_ == w) focus_ = nullptr;
}

void Window::dropHiddenFocus() {
  if (focus_ && !focus_->visibleInTree()) setKeyFocus(nullptr);
}

const std::shared_ptr<AccessibilityLink>& Window::accessibilityLink() {
  if (!accessibility_) accessibility_ = std::make_shared<AccessibilityLink>(AccessibilityLink{this});
  return accessibility_;
}

void Window::notifyToggled(const Widget& w) {
  if (hwnd_ && cfg_.uiAutomation && w.tabStop && inTopLayer(w)) accessibility::toggled(*this, w);
}

void Window::notifyLayersChanged(bool hadControls) {
  // Layers without controls for screen readers (popups, other dialogs) stay silent.
  if (hwnd_ && cfg_.uiAutomation && (hadControls || !tabStops().empty())) accessibility::structureChanged(*this);
}

bool Window::handleFocusKey(UINT vk, bool repeat) {
  if (vk != VK_TAB && vk != VK_SPACE && vk != VK_RETURN) return false;
  if (vk != VK_TAB) {
    if (!focus_) return false;
    // A key held down does not toggle over and over.
    if (!repeat && focus_->enabled) {
      focus_->onActivate();
      invalidate();
    }
    return true;
  }
  auto stops = tabStops();
  std::erase_if(stops, [](const Widget* w) { return !w->enabled; });
  if (stops.empty()) return false;
  const auto at = std::find(stops.begin(), stops.end(), focus_);
  const size_t n = stops.size();
  const bool back = GetKeyState(VK_SHIFT) < 0;
  size_t next = back ? n - 1 : 0;
  if (at != stops.end()) next = (static_cast<size_t>(at - stops.begin()) + (back ? n - 1 : 1)) % n;
  setKeyFocus(stops[next]);
  return true;
}

void Window::forgetToldStates() {
  if (!accessibility_ || accessibility_->told.empty()) return;
  std::map<unsigned, bool> kept;
  const std::function<void(const Widget&)> keep = [&](const Widget& w) {
    const auto told = accessibility_->told.find(w.id());
    if (told != accessibility_->told.end()) kept.insert(*told);
    for (const auto& c : w.children()) keep(*c);
  };
  keep(*root_);
  for (const auto& o : overlays_) keep(*o);
  accessibility_->told.swap(kept);
}

void Window::releasePressed() {
  if (!pressed_) return;
  pressed_->pressed_ = false;
  pressed_ = nullptr;
}

void Window::syncNativeLayers() {
  root_->syncNative();
  for (auto& o : overlays_) o->syncNative();
}

Rect Window::contentArea() const {
  float b = borderWidth();
  float t = titleBarHeight();
  return {b, b + t, width_ - 2 * b, height_ - t - 2 * b};
}

void Window::relayout() {
  Rect area = contentArea();
  root_->bounds = area;
  layoutContent(area);
  root_->layoutAll();
  for (auto& o : overlays_) o->layoutAll();
  syncNativeLayers();
}

void Window::updateSizeFromClient() {
  if (!hwnd_) return;
  RECT rc;
  GetClientRect(hwnd_, &rc);
  float s = 96.0f / static_cast<float>(dpi_);
  width_ = static_cast<float>(rc.right - rc.left) * s;
  height_ = static_cast<float>(rc.bottom - rc.top) * s;
  maximized_ = IsZoomed(hwnd_) != FALSE;
}

void Window::setFullscreen(bool on) {
  if (on == fullscreen_) return;
  if (!hwnd_) {
    fullscreen_ = on;
    return;
  }
  if (on) {
    savedPlacement_.length = sizeof savedPlacement_;
    GetWindowPlacement(hwnd_, &savedPlacement_);
    savedStyle_ = GetWindowLongPtrW(hwnd_, GWL_STYLE);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
    fullscreen_ = true;
    SetWindowLongPtrW(hwnd_, GWL_STYLE, WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN);
    SetWindowPos(hwnd_, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                 mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
  } else {
    fullscreen_ = false;
    LONG_PTR style = savedStyle_;
    WINDOWPLACEMENT placement = savedPlacement_;
    if (!IsWindowVisible(hwnd_)) {  // a hidden window stays hidden
      style &= ~static_cast<LONG_PTR>(WS_VISIBLE);
      placement.showCmd = SW_HIDE;
    }
    SetWindowLongPtrW(hwnd_, GWL_STYLE, style);
    SetWindowPlacement(hwnd_, &placement);
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER);
  }
  updateSizeFromClient();
  if (rt_) {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    rt_->Resize(D2D1::SizeU(static_cast<UINT>(rc.right), static_cast<UINT>(rc.bottom)));
  }
  relayout();
  invalidate();
}

// ------------------------------------------------------------------ painting
Rect Window::titleButtonRect(int idx) const {
  float b = borderWidth();
  float bw = theme::titleButtonWidth;
  // Without a maximize button, minimize sits next to close.
  const int fromRight = cfg_.resizable ? 3 - idx : idx == 2 ? 1 : 2;
  return {width_ - b - bw * static_cast<float>(fromRight), b, bw, theme::captionButtonHeight};
}

int Window::titleButtonAt(Point p) const {
  if (fullscreen_ || titleHidden_) return -1;
  for (int i = 0; i < 3; ++i) {
    if (i == 1 && !cfg_.resizable) continue;
    if (titleButtonRect(i).contains(p)) return i;
  }
  return -1;
}

void Window::paintTitleBar(Canvas& c) {
  float b = borderWidth();
  c.appIcon(Rect{b + theme::captionIconLeft, b + theme::captionIconTop, theme::captionIconSize, theme::captionIconSize});
  TextStyle ts;
  ts.size = theme::captionTextSize;
  ts.bold = true;
  ts.color = active_ ? theme::captionText : theme::dim;
  const float buttons = (cfg_.resizable ? 3 : 2) * theme::titleButtonWidth;
  c.text(cfg_.caption.empty() ? cfg_.title : cfg_.caption,
         Rect{b + theme::captionTextLeft, b, width_ - theme::captionTextLeft - buttons - b, theme::titleBarHeight - 1}, ts);

  for (int i = 0; i < 3; ++i) {
    if (i == 1 && !cfg_.resizable) continue;
    Rect r = titleButtonRect(i);
    bool hov = titleHover_ == i, pr = titlePressed_ == i && hov;
    Color glyph = theme::captionGlyph;
    if (i == 2 && hov) {
      c.fillRect(r, pr ? theme::closePressed : theme::closeHover);
      glyph = theme::white;
    } else if (hov) {
      c.fillRect(r, pr ? theme::captionPressed : theme::captionHover);
    }
    int kind = i == 0 ? 0 : i == 1 ? (maximized_ ? 2 : 1) : 3;
    drawCaptionGlyph(c, kind, {r.cx(), r.cy()}, glyph);
  }
}

void Window::paintBackground(Canvas& c) { cosmos::drawBackdrop(c, {width_, height_}); }

void Window::paintAll(Canvas& c) {
  paintBackground(c);
  if (!fullscreen_ && !titleHidden_) paintTitleBar(c);
  root_->paint(c);
  for (auto& o : overlays_) o->paint(c);
  if (borderWidth() > 0) c.strokeRect(Rect{0, 0, width_, height_}, theme::frame);
}

void Window::ensureTarget() {
  if (rt_ || !hwnd_) return;
  RECT rc;
  GetClientRect(hwnd_, &rc);
  D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties();
  props.dpiX = static_cast<float>(dpi_);
  props.dpiY = static_cast<float>(dpi_);
  D2D1_HWND_RENDER_TARGET_PROPERTIES hp = D2D1::HwndRenderTargetProperties(
      hwnd_, D2D1::SizeU(static_cast<UINT>(std::max<LONG>(rc.right, 1)), static_cast<UINT>(std::max<LONG>(rc.bottom, 1))),
      D2D1_PRESENT_OPTIONS_RETAIN_CONTENTS);
  bitmaps_.clear();
  Factories::get().d2d()->CreateHwndRenderTarget(props, hp, &rt_);
}

void Window::paintWindow() {
  PAINTSTRUCT ps;
  BeginPaint(hwnd_, &ps);
  const bool fresh = !rt_;  // a new target has no pixels to keep
  ensureTarget();
  if (rt_) {
    rt_->BeginDraw();
    // Only what is invalid is drawn: an animation repaints a part of the window many times a second.
    const float s = 96.0f / static_cast<float>(dpi_);
    const RECT& r = ps.rcPaint;
    RECT all;
    GetClientRect(hwnd_, &all);
    const bool part = !fresh && !IsRectEmpty(&r) && !EqualRect(&r, &all);
    if (part)
      rt_->PushAxisAlignedClip(D2D1::RectF(r.left * s, r.top * s, r.right * s, r.bottom * s),
                               D2D1_ANTIALIAS_MODE_ALIASED);
    {
      Canvas c(rt_.Get(), &bitmaps_);
      if (part) c.setDirty({r.left * s, r.top * s, (r.right - r.left) * s, (r.bottom - r.top) * s});
      paintAll(c);
    }
    if (part) rt_->PopAxisAlignedClip();
    HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
      rt_.Reset();
      InvalidateRect(hwnd_, nullptr, FALSE);
    }
  }
  EndPaint(hwnd_, &ps);
}

bool Window::renderToPng(const std::wstring& path) {
  Factories& F = Factories::get();
  if (!F.valid() || !F.wic()) return false;
  const UINT W = static_cast<UINT>(std::lround(cfg_.width)), H = static_cast<UINT>(std::lround(cfg_.height));
  width_ = static_cast<float>(W);
  height_ = static_cast<float>(H);
  dpi_ = 96;
  maximized_ = false;
  fullscreen_ = false;
  titleHover_ = -1;
  relayout();

  ComPtr<IWICBitmap> bmp;
  if (FAILED(F.wic()->CreateBitmap(W, H, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp))) return false;
  D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
      D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f,
      96.0f);
  ComPtr<ID2D1RenderTarget> rt;
  if (FAILED(F.d2d()->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt))) return false;
  rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  rt->BeginDraw();
  {
    Canvas c(rt.Get());
    paintAll(c);
  }
  if (FAILED(rt->EndDraw())) return false;

  ComPtr<IWICStream> stream;
  if (FAILED(F.wic()->CreateStream(&stream))) return false;
  if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
  ComPtr<IWICBitmapEncoder> enc;
  if (FAILED(F.wic()->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc))) return false;
  if (FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
  ComPtr<IWICBitmapFrameEncode> frame;
  ComPtr<IPropertyBag2> bag;
  if (FAILED(enc->CreateNewFrame(&frame, &bag))) return false;
  if (FAILED(frame->Initialize(bag.Get()))) return false;
  frame->SetSize(W, H);
  WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
  frame->SetPixelFormat(&fmt);
  if (FAILED(frame->WriteSource(bmp.Get(), nullptr))) return false;
  if (FAILED(frame->Commit())) return false;
  return SUCCEEDED(enc->Commit());
}

// --------------------------------------------------------------------- input
Point Window::toLogical(LPARAM lp) const {
  float s = 96.0f / static_cast<float>(dpi_);
  return {static_cast<float>(GET_X_LPARAM(lp)) * s, static_cast<float>(GET_Y_LPARAM(lp)) * s};
}

void Window::setHover(Widget* w) {
  if (w == hover_) return;
  if (hover_) {
    hover_->hovered_ = false;
    hover_->onMouseLeave();
  }
  hover_ = w;
  if (hover_) {
    hover_->hovered_ = true;
    hover_->onMouseEnter();
  }
  invalidate();
}

bool Window::overlayTakes(Point p) const {
  const Widget* top = topOverlay();
  return top && !(top->titleBarUsable() && (titlePressed_ >= 0 || titleButtonAt(p) >= 0));
}

void Window::handleMouseMove(Point p) {
  if (overlayTakes(p)) {
    Widget* top = topOverlay();
    if (titleHover_ != -1) {
      titleHover_ = -1;
      invalidate();
    }
    if (pressed_) {
      pressed_->onMouseMove(p);
    }
    Widget* h = top->hitTest(p, true);
    if (!pressed_ && (!h || h == top)) top->onMouseMove(p);
    // The hit test may have changed the layers (an edit being committed).
    if (top == topOverlay()) setHover(h == top ? nullptr : h);
    return;
  }
  int tb = titleButtonAt(p);
  if (tb != titleHover_) {
    titleHover_ = tb;
    invalidate();
  }
  if (pressed_) pressed_->onMouseMove(p);
  Widget* h = (titleBarHeight() > 0 && p.y < borderWidth() + titleBarHeight()) ? nullptr : root_->hitTest(p, true);
  setHover(h);
}

void Window::handleMouseDown(Point p) {
  setKeyFocus(nullptr);  // the pointer gives no keyboard focus
  if (overlayTakes(p)) {
    Widget* top = topOverlay();
    Widget* h = top->hitTest(p, true);
    if (top != topOverlay()) return;
    if (!h || h == top) {
      top->onMouseDown(p);
    } else if (h->enabled) {
      pressed_ = h;
      h->pressed_ = true;
      h->onMouseDown(p);
      invalidate();
    }
    return;
  }
  int tb = titleButtonAt(p);
  if (tb >= 0) {
    titlePressed_ = tb;
    invalidate();
    return;
  }
  Widget* h = root_->hitTest(p, true);
  if (h && h->enabled) {
    pressed_ = h;
    h->pressed_ = true;
    h->onMouseDown(p);
    invalidate();
  }
}

void Window::handleMouseUp(Point p) {
  if (!pressed_ && overlayTakes(p)) {
    topOverlay()->onMouseUp(p);
    return;
  }
  if (titlePressed_ >= 0) {
    int idx = titlePressed_;
    titlePressed_ = -1;
    invalidate();
    if (titleButtonAt(p) == idx) {
      if (idx == 0) ShowWindow(hwnd_, SW_MINIMIZE);
      else if (idx == 1) ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
      else onUserClose();
    }
    return;
  }
  if (pressed_) {
    Widget* w = pressed_;
    pressed_ = nullptr;
    w->pressed_ = false;
    w->onMouseUp(p);
    if (inputLayer().hitTest(p, true) == w) w->onClick();
    invalidate();
  }
}

LRESULT Window::hitTestNc(LPARAM lp) {
  POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
  ScreenToClient(hwnd_, &pt);
  RECT rc;
  GetClientRect(hwnd_, &rc);
  if (fullscreen_) return HTCLIENT;
  float s = static_cast<float>(dpi_) / 96.0f;
  if (!maximized_ && cfg_.resizable) {
    int g = static_cast<int>(std::lround(6.0f * s));
    bool l = pt.x < g, r = pt.x >= rc.right - g, t = pt.y < g, b = pt.y >= rc.bottom - g;
    if (t && l) return HTTOPLEFT;
    if (t && r) return HTTOPRIGHT;
    if (b && l) return HTBOTTOMLEFT;
    if (b && r) return HTBOTTOMRIGHT;
    if (l) return HTLEFT;
    if (r) return HTRIGHT;
    if (t) return HTTOP;
    if (b) return HTBOTTOM;
  }
  Point lp2{static_cast<float>(pt.x) / s, static_cast<float>(pt.y) / s};
  if (lp2.y < borderWidth() + theme::titleBarHeight) return titleButtonAt(lp2) >= 0 ? HTCLIENT : HTCAPTION;
  return HTCLIENT;
}

void Window::updateIcons() {
  auto set = [&](WPARAM which, int metric, HICON& owned) {
    HICON icon = loadAppIcon(inst_, dpi::systemMetric(metric, dpi_));
    if (!icon) return;
    SendMessageW(hwnd_, WM_SETICON, which, reinterpret_cast<LPARAM>(icon));
    if (owned) DestroyIcon(owned);
    owned = icon;
  };
  set(ICON_BIG, SM_CXICON, bigIcon_);
  set(ICON_SMALL, SM_CXSMICON, smallIcon_);
}

void Window::applyDpi(UINT d, const RECT* suggested) {
  dpi_ = d;
  if (suggested) {
    SIZE size{suggested->right - suggested->left, suggested->bottom - suggested->top};
    if (!cfg_.resizable && !fullscreen_) size = fixedSize();  // the logical size, at the new DPI
    SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, size.cx, size.cy, SWP_NOZORDER | SWP_NOACTIVATE);
  }
  if (rt_) rt_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
  updateIcons();
  updateSizeFromClient();
  relayout();
  invalidate();
}

LRESULT CALLBACK Window::wndProcThunk(HWND h, UINT m, WPARAM w, LPARAM l) {
  Window* self = nullptr;
  if (m == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
    self = static_cast<Window*>(cs->lpCreateParams);
    SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    self->hwnd_ = h;
  } else {
    self = reinterpret_cast<Window*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  }
  if (!self) return DefWindowProcW(h, m, w, l);
  return self->wndProc(h, m, w, l);
}

LRESULT Window::wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_ERASEBKGND:
      return 1;
    case WM_CTLCOLOREDIT: {
      const auto ref = [](Color color) {
        const auto byte = [](float v) { return static_cast<BYTE>(std::lround(v * 255.0f)); };
        return RGB(byte(color.r), byte(color.g), byte(color.b));
      };
      const HDC dc = reinterpret_cast<HDC>(w);
      SetTextColor(dc, ref(theme::fieldText));
      SetBkColor(dc, ref(theme::editFill));
      if (!editBrush_) editBrush_ = CreateSolidBrush(ref(theme::editFill));
      return reinterpret_cast<LRESULT>(editBrush_);
    }
    case WM_PAINT:
      graveyard_.clear();
      paintWindow();
      return 0;
    case WM_NCCALCSIZE:
      if (w) return 0;  // client area == whole window (custom title bar)
      break;
    case WM_NCHITTEST:
      return hitTestNc(l);
    case WM_GETOBJECT:
      // Answered even with nothing to show: a client that holds the window's element from before a dialog opened
      // would not come back to ask.
      if (cfg_.uiAutomation && static_cast<long>(l) == UiaRootObjectId)
        return accessibility::returnRootProvider(*this, w, l);
      break;
    case WM_NCACTIVATE:
      active_ = w != FALSE;
      if (!active_)
        for (auto& o : overlays_) o->onWindowDeactivated();
      invalidate();
      return DefWindowProcW(h, m, w, -1);
    case WM_GETMINMAXINFO: {
      auto* mmi = reinterpret_cast<MINMAXINFO*>(l);
      if (!cfg_.resizable) {
        if (fullscreen_) break;  // the whole monitor
        const SIZE size = fixedSize();
        mmi->ptMinTrackSize = mmi->ptMaxTrackSize = mmi->ptMaxSize = {size.cx, size.cy};
        return 0;
      }
      MONITORINFO mi{sizeof mi};
      if (GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi)) {
        mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
        mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
        mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
        mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
      }
      return 0;
    }
    case WM_SIZE:
      // Another program asked for it (ShowWindow from outside): undone.
      if (w == SIZE_MAXIMIZED && !cfg_.resizable) PostMessageW(h, WM_SYSCOMMAND, SC_RESTORE, 0);
      if (w != SIZE_MINIMIZED) {
        updateSizeFromClient();
        if (rt_) rt_->Resize(D2D1::SizeU(LOWORD(l), HIWORD(l)));
        relayout();
        invalidate();
      }
      return 0;
    case WM_SETTINGCHANGE:
      invalidate();  // what a view reads while painting may have changed (animations on or off)
      break;
    case WM_DPICHANGED:
      applyDpi(HIWORD(w), reinterpret_cast<const RECT*>(l));
      return 0;
    case WM_MOUSEMOVE: {
      graveyard_.clear();
      if (!trackingLeave_) {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        trackingLeave_ = true;
      }
      handleMouseMove(toLogical(l));
      onPointer(toLogical(l));
      return 0;
    }
    case WM_MOUSELEAVE:
      trackingLeave_ = false;
      if (!pressed_) {
        setHover(nullptr);
        if (titleHover_ != -1) {
          titleHover_ = -1;
          invalidate();
        }
      }
      onPointer(std::nullopt);
      return 0;
    case WM_LBUTTONDOWN:
      graveyard_.clear();
      SetCapture(h);
      handleMouseDown(toLogical(l));
      return 0;
    case WM_LBUTTONUP:
      graveyard_.clear();
      if (GetCapture() == h) ReleaseCapture();
      handleMouseUp(toLogical(l));
      return 0;
    case WM_MOUSEWHEEL: {
      POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
      ScreenToClient(h, &pt);
      float s = 96.0f / static_cast<float>(dpi_);
      Point p{static_cast<float>(pt.x) * s, static_cast<float>(pt.y) * s};
      float notches = static_cast<float>(GET_WHEEL_DELTA_WPARAM(w)) / static_cast<float>(WHEEL_DELTA);
      for (Widget* t = inputLayer().hitTest(p, false); t; t = t->parent())
        if (t->onWheel(p, notches)) break;
      return 0;
    }
    case WM_SETCURSOR:
      if (LOWORD(l) == HTCLIENT) {
        POINT pt;
        GetCursorPos(&pt);
        ScreenToClient(h, &pt);
        float s = 96.0f / static_cast<float>(dpi_);
        Point p{static_cast<float>(pt.x) * s, static_cast<float>(pt.y) * s};
        Widget* t = overlayTakes(p) ? topOverlay()->hitTest(p, true) : root_->hitTest(p, true);
        if (!t) t = topOverlay();
        const wchar_t* cur = t ? t->cursor() : nullptr;
        SetCursor(LoadCursorW(nullptr, cur ? cur : IDC_ARROW));
        return TRUE;
      }
      break;
    case WM_KEYDOWN:
      if (hasOverlay() && topOverlay()->onKeyDown(static_cast<unsigned>(w))) return 0;
      if (handleFocusKey(static_cast<UINT>(w), (l & (1L << 30)) != 0)) return 0;
      if (w == VK_ESCAPE && hasOverlay()) {
        closeOverlay();
        return 0;
      }
      if (onKeyDown(static_cast<UINT>(w))) return 0;
      break;
    case WM_TIMER: {
      auto it = timers_.find(static_cast<int>(w));
      if (it != timers_.end()) {
        auto fn = it->second;  // copy: callback may kill the timer
        fn();
      }
      return 0;
    }
    case WM_SYSCOMMAND:
      if ((w & 0xFFF0) == SC_CLOSE) {
        onUserClose();
        return 0;
      }
      if (!cfg_.resizable && ((w & 0xFFF0) == SC_MAXIMIZE || (w & 0xFFF0) == SC_SIZE)) return 0;
      break;
    case WM_CLOSE:
      onCloseRequested();
      return 0;
    case WM_DESTROY:
      for (auto& kv : timers_) KillTimer(h, static_cast<UINT_PTR>(kv.first));
      if (accessibility_) accessibility::windowDestroyed(*this, h);
      hwnd_ = nullptr;
      PostQuitMessage(0);
      return 0;
    default:
      if (m >= 0xC000 && m == accessibility::eventMessage()) {
        if (accessibility_) accessibility::deliver(std::shared_ptr<AccessibilityLink>(accessibility_));
        return 0;
      }
      if (m >= 0xC000 && onRegisteredMessage(m)) return 0;
      break;
  }
  return DefWindowProcW(h, m, w, l);
}

}  // namespace ed::ui
