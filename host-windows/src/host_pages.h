// SPDX-License-Identifier: GPL-3.0-only
// The pages of the Host UI (docs/mockups/style-cosmos-v7-host.html). A page fills the window below the title bar;
// the illustration beside it is painted by the window.
#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "ed/ui/cosmos.h"
#include "host_view_model.h"

namespace ed::host {

using ed::ui::Rect;

enum class PageId { Screens = 0, Arrange, Connect };

// Services pages and dialogs need from the shell.
struct HostServices {
  IHostViewModel* vm = nullptr;
  std::function<void(PageId)> navigate;
  std::function<void()> openDisplaySettings;  // ms-settings:display
  std::function<void()> openSettings;         // the 设置 dialog
  std::function<void(int)> openScreen;        // the dialog of one screen
  std::function<void()> changed;              // re-read the view model after a call into it
  // Where the pointer is while it can rest on the page: the window in sight, no dialog over it.
  std::function<std::optional<ed::ui::Point>()> pointer;
  std::function<bool()> canAnimate;  // the main view is in sight and animations are on
};

class HostPage : public ed::ui::Page {
 public:
  explicit HostPage(HostServices& s) : svc_(s) {}
  virtual void refresh() {}  // re-read the view model

  // What moves on a page. The window runs the timer while moving() and it can be seen.
  virtual void pointerMoved() {}
  virtual bool moving() const { return false; }
  virtual void advance(double /*seconds*/) {}
  virtual void settle() {}  // everything goes where it belongs at once
  virtual std::vector<Rect> movingAreas() const { return {}; }

 protected:
  HostServices& svc_;
};

std::unique_ptr<HostPage> makeScreensPage(HostServices& s);
std::unique_ptr<HostPage> makeArrangePage(HostServices& s);
std::unique_ptr<HostPage> makeConnectPage(HostServices& s);

// Layout map widget of 调整屏幕位置.
class LayoutMap : public ed::ui::Widget {
 public:
  struct Mon {
    std::wstring name, res;
  };
  Mon main{L"主屏幕", L"2560 × 1440"};
  Mon left, right;
  // The real arrangement; while empty the three above are drawn as in the mockup.
  std::vector<MonitorBox> boxes;
  void paintSelf(ed::ui::Canvas& c) override;
};

// The text above the layout map.
std::wstring arrangementText(const IHostViewModel& vm);
// The note below it: whether the map is what Windows says.
std::wstring arrangementHint(const IHostViewModel& vm);
// Fills the map from the view model.
void setLayoutMap(LayoutMap& map, const IHostViewModel& vm);

}  // namespace ed::host
