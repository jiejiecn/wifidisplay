// SPDX-License-Identifier: GPL-3.0-only
// Keyboard focus and UI Automation: only controls that opted in, only in the top layer, and nothing left dangling.
// The window is created but never shown.
#include <gtest/gtest.h>

#include <windows.h>

#include <ole2.h>

#include <UIAutomation.h>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "accessibility.h"
#include "ed/ui/widgets.h"
#include "ed/ui/window.h"
#include "uia_client.h"

namespace ed::ui {
namespace {

using Microsoft::WRL::ComPtr;
using uitest::UiaClient;

Window::Config automated() {
  Window::Config config;
  config.uiAutomation = true;
  return config;
}

struct Layer : Widget {
  Layer() { bounds = {0, 0, 896, 560}; }
  bool interactive() const override { return true; }
  bool onKeyDown(unsigned vk) override {
    keys.push_back(vk);
    return false;
  }
  std::vector<unsigned> keys;
};

struct KeyWindow : Window {
  KeyWindow() : Window(automated()) {}
  bool onKeyDown(UINT vk) override {
    keys.push_back(vk);
    return false;
  }
  std::vector<UINT> keys;
};

struct Keyboard : ::testing::Test {
  Keyboard() { EXPECT_TRUE(window.create(GetModuleHandleW(nullptr))); }
  void key(UINT vk, LPARAM lp = 0) { SendMessageW(window.hwnd(), WM_KEYDOWN, vk, lp); }
  Layer* open(bool optIn = true) {
    auto layer = std::make_unique<Layer>();
    Layer* raw = layer.get();
    button = raw->add<Button>(L"好");
    button->bounds = {100, 100, 80, 30};
    button->onClicked = [this] { ++clicks; };
    button->tabStop = optIn;
    toggle = raw->add<Toggle>();
    toggle->bounds = {100, 150, 36, 20};
    toggle->accessibleName = L"开关";
    toggle->accessibleDescription = L"说明";
    toggle->tabStop = optIn;
    window.pushOverlay(std::move(layer));
    return raw;
  }

  KeyWindow window;
  Button* button = nullptr;
  Toggle* toggle = nullptr;
  int clicks = 0;
};

TEST_F(Keyboard, LayersThatDidNotOptInHandleKeysAsEver) {
  Layer* layer = open(false);
  key(VK_TAB);
  key(VK_SPACE);
  key(VK_RETURN);
  EXPECT_EQ(window.keyFocus(), nullptr);
  EXPECT_EQ(layer->keys, (std::vector<unsigned>{VK_TAB, VK_SPACE, VK_RETURN}));
  EXPECT_EQ(window.keys, (std::vector<UINT>{VK_TAB, VK_SPACE, VK_RETURN}));
  EXPECT_EQ(clicks, 0);
  key(VK_ESCAPE);
  EXPECT_FALSE(window.hasOverlay());
}

TEST_F(Keyboard, FocusActsInTheTopLayerOnly) {
  open();
  key(VK_TAB);
  EXPECT_EQ(window.keyFocus(), button);
  EXPECT_TRUE(button->focused());
  EXPECT_NE(SendMessageW(window.hwnd(), WM_GETOBJECT, 0, UiaRootObjectId), 0);
  Button* below = button;
  window.pushOverlay(std::make_unique<Layer>());
  EXPECT_EQ(window.keyFocus(), nullptr);
  EXPECT_FALSE(below->focused());
  key(VK_TAB);
  key(VK_SPACE);
  EXPECT_EQ(window.keyFocus(), nullptr);
  EXPECT_EQ(clicks, 0);
  window.setKeyFocus(below);  // not in the top layer
  EXPECT_EQ(window.keyFocus(), nullptr);
}

TEST_F(Keyboard, HiddenDisabledAndClosedControlsLoseTheFocus) {
  Layer* layer = open();
  key(VK_TAB);
  button->setVisible(false);
  EXPECT_EQ(window.keyFocus(), nullptr);
  key(VK_TAB);
  EXPECT_EQ(window.keyFocus(), toggle);
  layer->setVisible(false);
  EXPECT_EQ(window.keyFocus(), nullptr);
  layer->setVisible(true);
  button->setVisible(true);
  toggle->enabled = false;
  key(VK_TAB);
  key(VK_TAB);
  EXPECT_EQ(window.keyFocus(), button);  // the disabled switch is skipped
  window.closeOverlay();
  EXPECT_EQ(window.keyFocus(), nullptr);
  SendMessageW(window.hwnd(), WM_PAINT, 0, 0);  // the layer is destroyed
  key(VK_SPACE);
  EXPECT_EQ(clicks, 0);
}

// The provider of the n-th control, as UI Automation gets it.
ComPtr<IRawElementProviderSimple> child(IRawElementProviderFragmentRoot* root, int n) {
  ComPtr<IRawElementProviderFragment> at;
  ComPtr<IRawElementProviderFragment> first;
  EXPECT_EQ(root->QueryInterface(IID_PPV_ARGS(&at)), S_OK);
  EXPECT_EQ(at->Navigate(NavigateDirection_FirstChild, &first), S_OK);
  for (int i = 0; i < n && first; ++i) {
    ComPtr<IRawElementProviderFragment> next;
    EXPECT_EQ(first->Navigate(NavigateDirection_NextSibling, &next), S_OK);
    first = next;
  }
  ComPtr<IRawElementProviderSimple> out;
  if (first) {
    EXPECT_EQ(first.As(&out), S_OK);
  }
  return out;
}

std::wstring textProperty(IRawElementProviderSimple* p, PROPERTYID id) {
  VARIANT v;
  VariantInit(&v);
  EXPECT_EQ(p->GetPropertyValue(id, &v), S_OK);
  std::wstring out = v.vt == VT_BSTR ? v.bstrVal : L"";
  VariantClear(&v);
  return out;
}

TEST_F(Keyboard, ProvidersOutliveTheControlAndTheWindowHarmlessly) {
  open();
  const auto root = accessibility::rootProvider(window);
  const auto first = child(root.Get(), 0);
  const auto second = child(root.Get(), 1);
  ASSERT_TRUE(first && second);
  EXPECT_FALSE(child(root.Get(), 2));
  EXPECT_EQ(textProperty(first.Get(), UIA_NamePropertyId), L"好");
  EXPECT_EQ(textProperty(second.Get(), UIA_HelpTextPropertyId), L"说明");
  ProviderOptions options{};
  EXPECT_EQ(first->get_ProviderOptions(&options), S_OK);
  EXPECT_EQ(options, ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);

  ComPtr<IUnknown> pattern;
  EXPECT_EQ(second->GetPatternProvider(UIA_InvokePatternId, &pattern), S_OK);
  EXPECT_FALSE(pattern);
  EXPECT_EQ(second->GetPatternProvider(UIA_TogglePatternId, &pattern), S_OK);
  ComPtr<IToggleProvider> switchPattern;
  ASSERT_EQ(pattern.As(&switchPattern), S_OK);
  ToggleState state{};
  EXPECT_EQ(switchPattern->Toggle(), S_OK);
  EXPECT_EQ(switchPattern->get_ToggleState(&state), S_OK);
  EXPECT_EQ(state, ToggleState_On);
  EXPECT_TRUE(toggle->value);

  window.closeOverlay();
  SendMessageW(window.hwnd(), WM_PAINT, 0, 0);
  VARIANT v;
  EXPECT_EQ(first->GetPropertyValue(UIA_NamePropertyId, &v), static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE));
  EXPECT_EQ(switchPattern->Toggle(), static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE));
  EXPECT_EQ(switchPattern->get_ToggleState(&state), static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE));

  DestroyWindow(window.hwnd());
  MSG quit;
  PeekMessageW(&quit, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE);
  ComPtr<IRawElementProviderFragment> fragment, none;
  ASSERT_EQ(root.As(&fragment), S_OK);
  EXPECT_EQ(fragment->Navigate(NavigateDirection_FirstChild, &none), static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE));
}

TEST(Accessibility, OnlyAWindowThatAsksForItAnswersUiAutomation) {
  Window plain(Window::Config{}), opted(automated());
  ASSERT_TRUE(plain.create(GetModuleHandleW(nullptr)));
  ASSERT_TRUE(opted.create(GetModuleHandleW(nullptr)));
  Button* b = plain.root().add<Button>(L"a");
  b->tabStop = true;
  EXPECT_EQ(SendMessageW(plain.hwnd(), WM_GETOBJECT, 0, UiaRootObjectId), 0);
  // With nothing to show as well: the children come later.
  EXPECT_NE(SendMessageW(opted.hwnd(), WM_GETOBJECT, 0, UiaRootObjectId), 0);
}

// The window's own element: it takes the keyboard, and has it while none of its controls does.
TEST_F(Keyboard, TheWindowElementCanHaveTheKeyboard) {
  open();
  ComPtr<IRawElementProviderSimple> root;
  ASSERT_EQ(accessibility::rootProvider(window).As(&root), S_OK);
  const auto flag = [&](PROPERTYID id) {
    VARIANT v;
    VariantInit(&v);
    EXPECT_EQ(root->GetPropertyValue(id, &v), S_OK);
    EXPECT_EQ(v.vt, VT_BOOL);
    return v.boolVal == VARIANT_TRUE;
  };
  // Focus goes to shown windows only.
  SetWindowPos(window.hwnd(), nullptr, -20000, -20000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
  ShowWindow(window.hwnd(), SW_SHOWNOACTIVATE);
  SetFocus(nullptr);
  EXPECT_TRUE(flag(UIA_IsKeyboardFocusablePropertyId));
  EXPECT_FALSE(flag(UIA_HasKeyboardFocusPropertyId));
  SetFocus(window.hwnd());
  ASSERT_EQ(GetFocus(), window.hwnd());
  EXPECT_TRUE(flag(UIA_HasKeyboardFocusPropertyId));
  key(VK_TAB);
  EXPECT_FALSE(flag(UIA_HasKeyboardFocusPropertyId));  // the button has it
}

TEST_F(Keyboard, ClosedLayersLeaveNoStatesBehind) {
  open();
  const unsigned below = toggle->id();
  for (int i = 0; i < 3; ++i) {
    open();
    window.closeOverlay();
  }
  const auto& told = window.accessibilityLink()->told;
  ASSERT_EQ(told.size(), 1u);  // the covered layer is still there
  EXPECT_EQ(told.begin()->first, below);
  window.closeOverlay();
  EXPECT_TRUE(told.empty());
}

// Physical screen pixels, at a scale other than 100 %.
TEST_F(Keyboard, TheRectanglesAndPointsAreInScreenPixels) {
  RECT suggested;
  GetWindowRect(window.hwnd(), &suggested);
  SendMessageW(window.hwnd(), WM_DPICHANGED, MAKEWPARAM(144, 144), reinterpret_cast<LPARAM>(&suggested));
  ASSERT_EQ(window.dpiScale(), 1.5f);
  open();
  const auto root = accessibility::rootProvider(window);
  ComPtr<IRawElementProviderFragment> first;
  ASSERT_EQ(child(root.Get(), 0).As(&first), S_OK);
  POINT origin{0, 0};
  ClientToScreen(window.hwnd(), &origin);
  UiaRect r{};
  EXPECT_EQ(first->get_BoundingRectangle(&r), S_OK);
  EXPECT_EQ(r.left, origin.x + 150.0);  // the button is at 100, 100, 80 x 30 logical
  EXPECT_EQ(r.top, origin.y + 150.0);
  EXPECT_EQ(r.width, 120.0);
  EXPECT_EQ(r.height, 45.0);

  const auto nameAt = [&](double x, double y) {
    ComPtr<IRawElementProviderFragment> at;
    EXPECT_EQ(root->ElementProviderFromPoint(origin.x + x, origin.y + y, &at), S_OK);
    ComPtr<IRawElementProviderSimple> element;
    EXPECT_EQ(at.As(&element), S_OK);
    return textProperty(element.Get(), UIA_NamePropertyId);
  };
  EXPECT_EQ(nameAt(151, 151), L"好");
  EXPECT_EQ(nameAt(269, 194), L"好");
  EXPECT_EQ(nameAt(271, 151), L"");  // beside it: the window itself
  EXPECT_EQ(nameAt(160, 235), L"开关");  // 150, 225, 54 x 30
}

TEST(Accessibility, ProvidersOutliveTheWindowObject) {
  ComPtr<IRawElementProviderSimple> element;
  {
    Window window(automated());
    ASSERT_TRUE(window.create(GetModuleHandleW(nullptr)));
    Button* b = window.root().add<Button>(L"a");
    b->tabStop = true;
    element = child(accessibility::rootProvider(window).Get(), 0);
    ASSERT_TRUE(element);
  }
  VARIANT v;
  EXPECT_EQ(element->GetPropertyValue(UIA_NamePropertyId, &v), static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE));
}

// Counts what a client is told.
class Listener : public IUIAutomationFocusChangedEventHandler,
                 public IUIAutomationPropertyChangedEventHandler,
                 public IUIAutomationStructureChangedEventHandler {
 public:
  std::atomic<int> focus{0}, toggled{0}, structure{0};
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
    if (iid == __uuidof(IUnknown) || iid == __uuidof(IUIAutomationFocusChangedEventHandler))
      *out = static_cast<IUIAutomationFocusChangedEventHandler*>(this);
    else if (iid == __uuidof(IUIAutomationPropertyChangedEventHandler))
      *out = static_cast<IUIAutomationPropertyChangedEventHandler*>(this);
    else if (iid == __uuidof(IUIAutomationStructureChangedEventHandler))
      *out = static_cast<IUIAutomationStructureChangedEventHandler*>(this);
    else
      return *out = nullptr, E_NOINTERFACE;
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return 2; }  // lives on the stack, longer than the client
  ULONG STDMETHODCALLTYPE Release() override { return 1; }
  HRESULT STDMETHODCALLTYPE HandleFocusChangedEvent(IUIAutomationElement* from) override {
    BSTR name = nullptr;
    if (SUCCEEDED(from->get_CurrentName(&name)) && name && std::wstring(name) == L"好") ++focus;
    SysFreeString(name);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE HandleStructureChangedEvent(IUIAutomationElement*, StructureChangeType,
                                                        SAFEARRAY*) override {
    ++structure;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE HandlePropertyChangedEvent(IUIAutomationElement*, PROPERTYID property, VARIANT) override {
    if (property == UIA_ToggleToggleStatePropertyId) ++toggled;
    return S_OK;
  }
};

// The real thing: a client on another thread, this one answering through its message loop.
TEST_F(Keyboard, AClientSeesTheControlsAndHearsOfChanges) {
  open();
  std::vector<std::wstring> names;
  Listener listener;
  const HWND hwnd = window.hwnd();
  UiaClient::run([&](UiaClient& client) {
    IUIAutomation* automation = client.automation.Get();
    ComPtr<IUIAutomationElement> top;
    ASSERT_EQ(automation->ElementFromHandle(hwnd, &top), S_OK);
    automation->AddFocusChangedEventHandler(nullptr, &listener);
    PROPERTYID property = UIA_ToggleToggleStatePropertyId;
    automation->AddPropertyChangedEventHandlerNativeArray(top.Get(), TreeScope_Subtree, nullptr, &listener, &property,
                                                          1);
    for (const auto& e : client.children(top.Get())) {
      names.push_back(client.name(e.Get()));
      if (names.back() == L"好") e->SetFocus();
      ComPtr<IUIAutomationTogglePattern> toggling;
      if (names.back() == L"开关" &&
          SUCCEEDED(e->GetCurrentPatternAs(UIA_TogglePatternId, IID_PPV_ARGS(&toggling))) && toggling)
        toggling->Toggle();
    }
    client.waitFor([&] { return listener.focus && listener.toggled; });
    automation->RemoveAllEventHandlers();
  });
  EXPECT_NE(std::find(names.begin(), names.end(), L"好"), names.end());
  EXPECT_NE(std::find(names.begin(), names.end(), L"开关"), names.end());
  EXPECT_TRUE(toggle->value);
  EXPECT_GE(listener.focus, 1);
  EXPECT_GE(listener.toggled, 1);
}

// A client listening to structure changes must not get the closed layer destroyed under the callback that closed it.
TEST_F(Keyboard, AButtonThatClosesItsLayerOutlivesItsCallback) {
  struct Watched : Layer {
    explicit Watched(bool* gone) : gone(gone) {}
    ~Watched() override { *gone = true; }
    bool* gone;
  };
  // Shown, off the screen: only then is there a WM_PAINT that could destroy it.
  SetWindowPos(window.hwnd(), nullptr, -20000, -20000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
  ShowWindow(window.hwnd(), SW_SHOWNOACTIVATE);
  bool destroyed = false, goneInCallback = false;
  int closed = 0;
  Listener listener;
  const HWND hwnd = window.hwnd();
  UiaClient::run([&](UiaClient& client) {
    IUIAutomation* automation = client.automation.Get();
    ComPtr<IUIAutomationElement> top;
    ASSERT_EQ(automation->ElementFromHandle(hwnd, &top), S_OK);
    ASSERT_EQ(automation->AddStructureChangedEventHandler(top.Get(), TreeScope_Subtree, nullptr, &listener), S_OK);
    for (int i = 0; i < 5; ++i) {
      const int heard = listener.structure;
      client.onUi([&] {
        destroyed = false;
        auto layer = std::make_unique<Watched>(&destroyed);
        Button* ok = layer->add<Button>(L"ok");
        ok->tabStop = true;
        ok->onClicked = [&] {
          window.closeOverlay();
          goneInCallback = goneInCallback || destroyed;
          ++closed;
        };
        window.pushOverlay(std::move(layer));
      });
      client.waitFor([&] { return listener.structure > heard; });
      const int opened = listener.structure;
      client.onUi([&] {
        window.invalidate();
        window.tabStops().at(0)->onActivate();
      });
      client.waitFor([&] { return listener.structure > opened; });
    }
    automation->RemoveAllEventHandlers();
  });
  EXPECT_EQ(closed, 5);
  EXPECT_GE(listener.structure, 5);
  EXPECT_FALSE(goneInCallback);
}

}  // namespace
}  // namespace ed::ui
