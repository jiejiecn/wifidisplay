// SPDX-License-Identifier: GPL-3.0-only
#include "accessibility.h"

#include <algorithm>
#include <string>
#include <vector>

#include "ed/ui/window.h"

namespace ed::ui::accessibility {

namespace {

using Microsoft::WRL::ComPtr;
using Link = std::shared_ptr<AccessibilityLink>;

constexpr auto kOptions =
    static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);

Window* windowOf(const Link& link) { return link->window && link->window->hwnd() ? link->window : nullptr; }

BSTR bstr(const std::wstring& s) { return SysAllocStringLen(s.data(), static_cast<UINT>(s.size())); }
void setText(VARIANT* v, const std::wstring& s) {
  if (s.empty()) return;
  v->vt = VT_BSTR;
  v->bstrVal = bstr(s);
}
void setBool(VARIANT* v, bool b) {
  v->vt = VT_BOOL;
  v->boolVal = b ? VARIANT_TRUE : VARIANT_FALSE;
}
void setInt(VARIANT* v, int i) {
  v->vt = VT_I4;
  v->lVal = i;
}

UiaRect screenRect(const Window& window, const Rect& r) {
  const float s = window.dpiScale();
  POINT origin{0, 0};
  ClientToScreen(window.hwnd(), &origin);
  return {origin.x + static_cast<double>(r.x * s), origin.y + static_cast<double>(r.y * s),
          static_cast<double>(r.w * s), static_cast<double>(r.h * s)};
}

bool scrolledOut(const Widget& w) {
  for (Widget* p = w.parent(); p; p = p->parent())
    if (dynamic_cast<Page*>(p)) return w.bounds.bottom() <= p->bounds.y || w.bounds.y >= p->bounds.bottom();
  return false;
}

class Root;
ComPtr<IRawElementProviderFragment> elementFor(const Link& link, unsigned id);
ComPtr<IRawElementProviderFragmentRoot> rootFor(const Link& link);

class Refs {
 protected:
  ULONG add() { return static_cast<ULONG>(InterlockedIncrement(&count_)); }
  ULONG drop() { return static_cast<ULONG>(InterlockedDecrement(&count_)); }

 private:
  LONG count_ = 1;
};

class Element final : public IRawElementProviderSimple,
                      public IRawElementProviderFragment,
                      public IInvokeProvider,
                      public IToggleProvider,
                      private Refs {
 public:
  Element(Link link, unsigned id) : link_(std::move(link)), id_(id) {}

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
    if (!out) return E_POINTER;
    // Both pattern interfaces, always (COM wants a fixed set); GetPatternProvider says which applies.
    if (iid == __uuidof(IUnknown) || iid == __uuidof(IRawElementProviderSimple))
      *out = static_cast<IRawElementProviderSimple*>(this);
    else if (iid == __uuidof(IRawElementProviderFragment))
      *out = static_cast<IRawElementProviderFragment*>(this);
    else if (iid == __uuidof(IInvokeProvider))
      *out = static_cast<IInvokeProvider*>(this);
    else if (iid == __uuidof(IToggleProvider))
      *out = static_cast<IToggleProvider*>(this);
    else
      return *out = nullptr, E_NOINTERFACE;
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return add(); }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG left = drop();
    if (!left) delete this;
    return left;
  }

  // ---- IRawElementProviderSimple
  HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* out) override {
    *out = kOptions;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID pattern, IUnknown** out) override {
    *out = nullptr;
    Widget* w = find();
    if (!w) return UIA_E_ELEMENTNOTAVAILABLE;
    if (pattern == UIA_InvokePatternId && w->role() == Role::Button)
      *out = static_cast<IInvokeProvider*>(this);
    else if (pattern == UIA_TogglePatternId && w->role() == Role::Switch)
      *out = static_cast<IToggleProvider*>(this);
    if (*out) AddRef();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID property, VARIANT* out) override {
    VariantInit(out);
    Widget* w = find();
    if (!w) return UIA_E_ELEMENTNOTAVAILABLE;
    switch (property) {
      case UIA_NamePropertyId: setText(out, w->name()); break;
      case UIA_HelpTextPropertyId: setText(out, w->accessibleDescription); break;
      case UIA_ControlTypePropertyId: setInt(out, UIA_ButtonControlTypeId); break;
      case UIA_LocalizedControlTypePropertyId:
        if (w->role() == Role::Switch) setText(out, L"开关");
        break;
      case UIA_IsKeyboardFocusablePropertyId: setBool(out, w->enabled); break;
      case UIA_HasKeyboardFocusPropertyId: setBool(out, w->focused()); break;
      case UIA_IsEnabledPropertyId: setBool(out, w->enabled); break;
      case UIA_IsOffscreenPropertyId: setBool(out, scrolledOut(*w)); break;
      case UIA_IsControlElementPropertyId:
      case UIA_IsContentElementPropertyId: setBool(out, true); break;
      default: break;
    }
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** out) override {
    *out = nullptr;
    return S_OK;
  }

  // ---- IRawElementProviderFragment
  HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment** out) override {
    *out = nullptr;
    Window* window = windowOf(link_);
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    const auto stops = window->tabStops();
    const auto at = std::find_if(stops.begin(), stops.end(), [this](const Widget* s) { return s->id() == id_; });
    if (at == stops.end()) return UIA_E_ELEMENTNOTAVAILABLE;
    if (direction == NavigateDirection_Parent) {
      ComPtr<IRawElementProviderFragmentRoot> root = rootFor(link_);
      return root->QueryInterface(__uuidof(IRawElementProviderFragment), reinterpret_cast<void**>(out));
    }
    if (direction == NavigateDirection_NextSibling && at + 1 != stops.end())
      *out = elementFor(link_, (*(at + 1))->id()).Detach();
    else if (direction == NavigateDirection_PreviousSibling && at != stops.begin())
      *out = elementFor(link_, (*(at - 1))->id()).Detach();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** out) override {
    *out = nullptr;
    if (!find()) return UIA_E_ELEMENTNOTAVAILABLE;
    SAFEARRAY* a = SafeArrayCreateVector(VT_I4, 0, 2);
    if (!a) return E_OUTOFMEMORY;
    const int parts[] = {UiaAppendRuntimeId, static_cast<int>(id_)};
    for (LONG i = 0; i < 2; ++i) SafeArrayPutElement(a, &i, const_cast<int*>(&parts[i]));
    *out = a;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* out) override {
    *out = {};
    Widget* w = find();
    if (!w) return UIA_E_ELEMENTNOTAVAILABLE;
    *out = screenRect(*link_->window, w->bounds);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** out) override {
    *out = nullptr;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetFocus() override {
    Widget* w = find();
    if (!w) return UIA_E_ELEMENTNOTAVAILABLE;
    if (!w->enabled) return UIA_E_ELEMENTNOTENABLED;
    ::SetFocus(link_->window->hwnd());
    link_->window->setKeyFocus(w);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** out) override {
    *out = nullptr;
    if (!find()) return UIA_E_ELEMENTNOTAVAILABLE;
    *out = rootFor(link_).Detach();
    return S_OK;
  }

  // ---- IInvokeProvider, IToggleProvider
  HRESULT STDMETHODCALLTYPE Invoke() override { return activate(); }
  HRESULT STDMETHODCALLTYPE Toggle() override { return activate(); }
  HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState* out) override {
    *out = ToggleState_Off;
    Widget* w = find();
    if (!w) return UIA_E_ELEMENTNOTAVAILABLE;
    if (w->toggledOn()) *out = ToggleState_On;
    return S_OK;
  }

 private:
  // The control, while it is still a tab stop of the top layer of a window that is there.
  Widget* find() const {
    if (Window* window = windowOf(link_))
      for (Widget* w : window->tabStops())
        if (w->id() == id_) return w;
    return nullptr;
  }
  HRESULT activate() {
    Widget* w = find();
    if (!w) return UIA_E_ELEMENTNOTAVAILABLE;
    if (!w->enabled) return UIA_E_ELEMENTNOTENABLED;
    w->onActivate();  // may close the layer: `w` is not touched afterwards
    if (Window* window = windowOf(link_)) window->invalidate();
    return S_OK;
  }

  Link link_;
  unsigned id_;
};

class Root final : public IRawElementProviderSimple,
                   public IRawElementProviderFragment,
                   public IRawElementProviderFragmentRoot,
                   private Refs {
 public:
  explicit Root(Link link) : link_(std::move(link)) {}

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
    if (!out) return E_POINTER;
    if (iid == __uuidof(IUnknown) || iid == __uuidof(IRawElementProviderSimple))
      *out = static_cast<IRawElementProviderSimple*>(this);
    else if (iid == __uuidof(IRawElementProviderFragment))
      *out = static_cast<IRawElementProviderFragment*>(this);
    else if (iid == __uuidof(IRawElementProviderFragmentRoot))
      *out = static_cast<IRawElementProviderFragmentRoot*>(this);
    else
      return *out = nullptr, E_NOINTERFACE;
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return add(); }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG left = drop();
    if (!left) delete this;
    return left;
  }

  HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* out) override {
    *out = kOptions;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID, IUnknown** out) override {
    *out = nullptr;
    return windowOf(link_) ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
  }
  HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID property, VARIANT* out) override {
    VariantInit(out);  // what is left empty comes from the host provider of the HWND
    Window* window = windowOf(link_);
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    // These two are not: left empty, the window would read as one that cannot have the keyboard.
    if (property == UIA_IsKeyboardFocusablePropertyId) setBool(out, true);
    if (property == UIA_HasKeyboardFocusPropertyId)
      setBool(out, !window->keyFocus() && ::GetFocus() == window->hwnd());
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** out) override {
    *out = nullptr;
    Window* window = windowOf(link_);
    return window ? UiaHostProviderFromHwnd(window->hwnd(), out) : UIA_E_ELEMENTNOTAVAILABLE;
  }

  HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment** out) override {
    *out = nullptr;
    Window* window = windowOf(link_);
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    const auto stops = window->tabStops();
    if (stops.empty()) return S_OK;
    if (direction == NavigateDirection_FirstChild) *out = elementFor(link_, stops.front()->id()).Detach();
    if (direction == NavigateDirection_LastChild) *out = elementFor(link_, stops.back()->id()).Detach();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** out) override {
    *out = nullptr;  // the HWND's
    return windowOf(link_) ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
  }
  HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* out) override {
    *out = {};
    return windowOf(link_) ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
  }
  HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** out) override {
    *out = nullptr;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetFocus() override { return windowOf(link_) ? S_OK : UIA_E_ELEMENTNOTAVAILABLE; }
  HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** out) override {
    AddRef();
    *out = this;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** out) override {
    *out = nullptr;
    Window* window = windowOf(link_);
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    POINT at{static_cast<LONG>(x), static_cast<LONG>(y)};
    ScreenToClient(window->hwnd(), &at);
    const float s = window->dpiScale();
    for (const Widget* w : window->tabStops())
      if (!scrolledOut(*w) && w->bounds.contains({at.x / s, at.y / s})) {
        *out = elementFor(link_, w->id()).Detach();
        return S_OK;
      }
    AddRef();
    *out = this;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** out) override {
    *out = nullptr;
    Window* window = windowOf(link_);
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    if (const Widget* w = window->keyFocus()) *out = elementFor(link_, w->id()).Detach();
    return S_OK;
  }

 private:
  Link link_;
};

ComPtr<IRawElementProviderFragment> elementFor(const Link& link, unsigned id) {
  ComPtr<IRawElementProviderFragment> out;
  out.Attach(new Element(link, id));
  return out;
}

ComPtr<IRawElementProviderFragmentRoot> rootFor(const Link& link) {
  ComPtr<IRawElementProviderFragmentRoot> out;
  out.Attach(new Root(link));
  return out;
}

ComPtr<IRawElementProviderSimple> simple(IUnknown* of) {
  ComPtr<IRawElementProviderSimple> out;
  if (of) of->QueryInterface(IID_PPV_ARGS(&out));
  return out;
}

}  // namespace

ComPtr<IRawElementProviderFragmentRoot> rootProvider(Window& window) { return rootFor(window.accessibilityLink()); }

LRESULT returnRootProvider(Window& window, WPARAM w, LPARAM l) {
  return UiaReturnRawElementProvider(window.hwnd(), w, l, simple(rootProvider(window).Get()).Get());
}

namespace {

void queue(Window& window, AccessibilityEvent event) {
  AccessibilityLink& link = *window.accessibilityLink();
  if (!UiaClientsAreListening()) return;
  link.pending.push_back(event);
  if (!link.posted) link.posted = PostMessageW(window.hwnd(), eventMessage(), 0, 0) != FALSE;
}

const Widget* tabStop(const Window& window, unsigned id) {
  for (const Widget* w : window.tabStops())
    if (w->id() == id) return w;
  return nullptr;
}

// The control and the window are looked up again: both may have gone since the event was queued.
void raise(const Link& link, Window& window, const AccessibilityEvent& event) {
  if (event.kind == AccessibilityEvent::Kind::Structure) {
    const auto root = rootFor(link);
    UiaRaiseStructureChangedEvent(simple(root.Get()).Get(), StructureChangeType_ChildrenInvalidated, nullptr, 0);
    return;
  }
  const Widget* control = tabStop(window, event.id);
  if (!control) return;
  if (event.kind == AccessibilityEvent::Kind::Focus) {
    if (window.keyFocus() != control) return;
    const auto element = elementFor(link, event.id);
    UiaRaiseAutomationEvent(simple(element.Get()).Get(), UIA_AutomationFocusChangedEventId);
    return;
  }
  // Only a state that differs from what clients have: a change that was taken back is none.
  const bool now = control->toggledOn();
  const auto told = link->told.find(event.id);
  if (told != link->told.end() && told->second == now) return;
  link->told[event.id] = now;
  const auto element = elementFor(link, event.id);
  VARIANT before, after;
  VariantInit(&before);
  VariantInit(&after);
  setInt(&before, now ? ToggleState_Off : ToggleState_On);
  setInt(&after, now ? ToggleState_On : ToggleState_Off);
  UiaRaiseAutomationPropertyChangedEvent(simple(element.Get()).Get(), UIA_ToggleToggleStatePropertyId, before, after);
}

}  // namespace

void remember(Window& window) {
  AccessibilityLink& link = *window.accessibilityLink();
  for (const Widget* w : window.tabStops())
    if (w->role() == Role::Switch) link.told.try_emplace(w->id(), w->toggledOn());
}

UINT eventMessage() {
  static const UINT message = RegisterWindowMessageW(L"ExtendedDisplay.Ui.Accessibility");
  return message;
}

void deliver(const Link& link) {
  link->posted = false;
  // Raising pumps messages, so this may be entered again: the outer call takes what has been added.
  if (link->delivering) return;
  link->delivering = true;
  while (!link->pending.empty()) {
    Window* window = windowOf(link);
    if (!window) {
      link->pending.clear();
      break;
    }
    const AccessibilityEvent event = link->pending.front();
    link->pending.pop_front();
    raise(link, *window, event);
  }
  link->delivering = false;
}

void focusChanged(Window& window) {
  if (const Widget* w = window.keyFocus()) queue(window, {AccessibilityEvent::Kind::Focus, w->id()});
}

void toggled(Window& window, const Widget& control) {
  // Without a listener nothing is raised, but what a later one finds is the state from now on.
  if (!UiaClientsAreListening()) {
    window.accessibilityLink()->told[control.id()] = control.toggledOn();
    return;
  }
  queue(window, {AccessibilityEvent::Kind::Toggled, control.id()});
}

void structureChanged(Window& window) { queue(window, {AccessibilityEvent::Kind::Structure, 0}); }

void windowDestroyed(Window& window, HWND hwnd) {
  const Link link = window.accessibilityLink();
  link->window = nullptr;
  link->pending.clear();
  UiaReturnRawElementProvider(hwnd, 0, 0, nullptr);  // lets UI Automation release what it holds
}

}  // namespace ed::ui::accessibility
