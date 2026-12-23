// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "host_pages.h"

namespace ed::host {

// Left navigation column: nav items (children) and the status footer.
class Sidebar : public ed::ui::Widget {
 public:
  static constexpr float kWidth = 144.0f;
  void layout() override;
  void paintSelf(ed::ui::Canvas& c) override;
  std::wstring footerText = L"已开启，可被连接";
  bool footerOn = true;  // green dot, otherwise grey
};

class HostWindow;

}  // namespace ed::host
