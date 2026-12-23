// SPDX-License-Identifier: GPL-3.0-only
// Pages and shell widgets of the Host UI. To add a page: derive from HostPage, implement doLayout()/refresh(),
// add an entry to PageId + HostWindow::buildPages() and a NavItem in HostWindow's constructor.
#pragma once
#include <functional>
#include <memory>

#include "ed/ui/widgets.h"
#include "host_view_model.h"

namespace ed::host {

using ed::ui::Rect;

enum class PageId { Screens = 0, Arrange, Connect, About };

// Services pages need from the shell.
struct HostServices {
  IHostViewModel* vm = nullptr;
  std::function<void(PageId)> navigate;
  std::function<void()> openDisplaySettings;  // ms-settings:display
};

class HostPage : public ed::ui::Page {
 public:
  explicit HostPage(HostServices& s) : svc_(s) {}
  virtual void refresh() {}                 // re-read the view model
  virtual void setExpandMore(bool) {}
  virtual void setPendingMbps(float) {}     // moves the first card's slider without applying

 protected:
  HostServices& svc_;
};

// Shared page header: title + subtitle (children added by the page).
struct PageHeader {
  ed::ui::Label* title = nullptr;
  ed::ui::Label* subtitle = nullptr;
};
PageHeader addPageHeader(ed::ui::Widget& page, const wchar_t* title, const wchar_t* subtitle);
// Positions the header at the top of the content column (title and subtitle no wider than content.w).
void layoutPageHeader(const PageHeader& h, const Rect& content);
// Height of the header plus the gap below it: the first block starts this far below the column top.
inline constexpr float kHeaderStep = 40.0f + 12.0f;
inline constexpr float kPageGap = 12.0f;
inline constexpr float kPageBottom = 14.0f;
// Height of wrapped text of the given width.
float wrappedHeight(const std::wstring& text, const ed::ui::TextStyle& st, float width);

// Content column geometry shared by all pages (mockup: main padding 14 18).
struct Column {
  float x, y, w;  // y is the current cursor (scroll applied)
};
Column makeColumn(const Rect& area, float scrollY);

std::unique_ptr<HostPage> makeScreensPage(HostServices& s);
std::unique_ptr<HostPage> makeArrangePage(HostServices& s);
std::unique_ptr<HostPage> makeConnectPage(HostServices& s);
std::unique_ptr<HostPage> makeAboutPage(HostServices& s);

// Layout map widget of the 屏幕排列 page.
class LayoutMap : public ed::ui::Widget {
 public:
  struct Mon {
    std::wstring name, res;
  };
  Mon main{L"主屏幕", L"2560 × 1440"};
  Mon left, right;
  // The real arrangement; while empty the three above are drawn as in the mockup.
  std::vector<MonitorBox> boxes;
  float scale = 1.0f;  // shrunk as needed to keep the monitors inside the map
  void paintSelf(ed::ui::Canvas& c) override;

 private:
  void paintBoxes(ed::ui::Canvas& c) const;
};

// The text beside the layout map.
std::wstring arrangementText(const IHostViewModel& vm);
// Fills the map from the view model.
void setLayoutMap(LayoutMap& map, const IHostViewModel& vm);

}  // namespace ed::host
