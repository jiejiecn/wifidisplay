// SPDX-License-Identifier: GPL-3.0-only
// Stacked overlays: who gets input, what closes, when closed layers are destroyed. The window is never shown.
#include <gtest/gtest.h>

#include <windows.h>

#include "ed/ui/widgets.h"
#include "ed/ui/window.h"

namespace ed::ui {
namespace {

// A dialog-like layer over the whole window.
struct Layer : Widget {
  explicit Layer(bool* destroyed = nullptr) : destroyed(destroyed) { bounds = {0, 0, 896, 560}; }
  ~Layer() override {
    if (destroyed) *destroyed = true;
  }
  bool interactive() const override { return true; }
  void onDismissed() override { ++dismissed; }
  void onMouseUp(Point) override { ++ups; }
  bool* destroyed;
  int dismissed = 0, ups = 0;
};

struct Fixture : ::testing::Test {
  Fixture() : window(Window::Config{}) {
    EXPECT_TRUE(window.create(GetModuleHandleW(nullptr)));
    below = window.root().add<Button>(L"below");
    below->bounds = {20, 100, 100, 30};
    below->onClicked = [this] { ++belowClicks; };
  }
  LPARAM at(const Rect& r) const {
    const float s = window.dpiScale();
    return MAKELPARAM(static_cast<int>(r.cx() * s), static_cast<int>(r.cy() * s));
  }
  void move(const Rect& r) { SendMessageW(window.hwnd(), WM_MOUSEMOVE, 0, at(r)); }
  void click(const Rect& r) {
    move(r);
    SendMessageW(window.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, at(r));
    SendMessageW(window.hwnd(), WM_LBUTTONUP, 0, at(r));
  }
  void escape() { SendMessageW(window.hwnd(), WM_KEYDOWN, VK_ESCAPE, 0); }

  Layer* openDialog(bool* destroyed = nullptr) {
    auto layer = std::make_unique<Layer>(destroyed);
    Layer* raw = layer.get();
    drop = raw->add<Dropdown>();
    drop->bounds = {300, 200, 120, 28};
    drop->items = {L"a", L"b"};
    drop->onChanged = [this](int i) { chosen = i; };
    button = raw->add<Button>(L"x");
    button->bounds = {500, 100, 80, 30};
    button->onClicked = [this, raw] {
      ++buttonClicks;
      window.closeOverlay(raw);
    };
    window.setOverlay(std::move(layer));
    return raw;
  }
  // The popup is below the control: its second item.
  Rect secondItem() const { return {304, drop->bounds.bottom() + 8 + 32, 112, 32}; }

  Window window;
  Button *below = nullptr, *button = nullptr;
  Dropdown* drop = nullptr;
  int belowClicks = 0, buttonClicks = 0, chosen = -1;
};

using Overlay = Fixture;

TEST_F(Overlay, DialogChildrenGetHoverAndClicksAndNothingBelowDoes) {
  Layer* dialog = openDialog();
  click(below->bounds);
  EXPECT_EQ(belowClicks, 0);
  EXPECT_EQ(dialog->ups, 1);
  move(button->bounds);
  EXPECT_TRUE(button->hovered());
  SendMessageW(window.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, at(button->bounds));
  EXPECT_TRUE(button->pressed());
  SendMessageW(window.hwnd(), WM_LBUTTONUP, 0, at(below->bounds));  // released elsewhere: no click
  EXPECT_EQ(buttonClicks, 0);
  click(button->bounds);
  EXPECT_EQ(buttonClicks, 1);
  EXPECT_FALSE(window.hasOverlay());
  click(below->bounds);
  EXPECT_EQ(belowClicks, 1);
}

TEST_F(Overlay, PopupStacksOnTheDialogAndEscapeClosesOneLayerAtATime) {
  Layer* dialog = openDialog();
  click(drop->bounds);
  EXPECT_NE(window.topOverlay(), dialog);
  EXPECT_FALSE(window.inTopLayer(*drop));
  escape();
  EXPECT_EQ(window.topOverlay(), dialog);
  EXPECT_EQ(dialog->dismissed, 0);
  EXPECT_TRUE(window.inTopLayer(*drop));
  click(drop->bounds);
  click(secondItem());
  EXPECT_EQ(chosen, 1);
  EXPECT_EQ(window.topOverlay(), dialog);
  escape();
  EXPECT_FALSE(window.hasOverlay());
}

TEST_F(Overlay, CloseAllAndDestructionAtTheNextMessage) {
  bool destroyed = false;
  Layer* dialog = openDialog(&destroyed);
  click(drop->bounds);
  window.closeAllOverlays();
  EXPECT_FALSE(window.hasOverlay());
  EXPECT_EQ(dialog->dismissed, 1);
  EXPECT_FALSE(destroyed);
  window.closeOverlay(dialog);  // already gone: nothing
  move(below->bounds);
  EXPECT_TRUE(destroyed);
}

TEST_F(Overlay, TwoLayersClosingThemselvesAreBothKept) {
  bool first = false, second = false;
  window.setOverlay(std::make_unique<Layer>(&first));
  window.pushOverlay(std::make_unique<Layer>(&second));
  window.closeOverlay();
  window.closeOverlay();
  EXPECT_FALSE(first || second);
  move(below->bounds);
  EXPECT_TRUE(first && second);
}

TEST_F(Overlay, NativeEditOnlyInTheTopLayer) {
  auto layer = std::make_unique<Layer>();
  TextField* field = layer->add<TextField>();
  field->bounds = {300, 300, 200, 28};
  window.setOverlay(std::move(layer));
  ASSERT_NE(field->nativeHandle(), nullptr);
  const auto shown = [&] { return (GetWindowLongPtrW(field->nativeHandle(), GWL_STYLE) & WS_VISIBLE) != 0; };
  EXPECT_TRUE(shown());
  window.pushOverlay(std::make_unique<Layer>());
  EXPECT_FALSE(shown());
  window.closeOverlay();
  EXPECT_TRUE(shown());
  const HWND edit = field->nativeHandle();
  window.closeAllOverlays();
  EXPECT_EQ(GetWindowLongPtrW(edit, GWL_STYLE) & WS_VISIBLE, 0);
}

TEST_F(Overlay, ClickingAFieldPartlyScrolledOutBringsItIntoView) {
  struct Scrolled : Page {
    TextField* field = add<TextField>();
    float doLayout(const Rect& area, float scrollY) override {
      field->bounds = {area.x, area.y + 90 - scrollY, 200, 28};
      return 200;
    }
  };
  Scrolled* page = window.root().add<Scrolled>();
  page->bounds = {300, 100, 220, 100};
  page->layoutAll();
  click({300, 192, 200, 6});  // the part that shows
  EXPECT_EQ(page->scrollY(), 18.0f);
  ASSERT_NE(page->field->nativeHandle(), nullptr);
  EXPECT_NE(GetWindowLongPtrW(page->field->nativeHandle(), GWL_STYLE) & WS_VISIBLE, 0);
}

}  // namespace
}  // namespace ed::ui
