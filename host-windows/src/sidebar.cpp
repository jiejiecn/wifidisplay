// SPDX-License-Identifier: GPL-3.0-only
#include "sidebar.h"

namespace ed::host {

using namespace ed::ui;

void Sidebar::layout() {
  float y = bounds.y + 12.0f;
  for (auto& ch : children()) {
    ch->bounds = {bounds.x + 8.0f, y, kWidth - 17.0f, 34.0f};
    y += 36.0f;
  }
}

void Sidebar::paintSelf(Canvas& c) {
  c.fillRect(bounds, Color::rgb(0xffffff, 0.55f));
  c.fillRect(Rect{bounds.right() - 1.0f, bounds.y, 1.0f, bounds.h}, theme::border);

  // Footer
  Rect f{bounds.x + 8.0f, bounds.bottom() - 12.0f - 33.0f, kWidth - 17.0f, 33.0f};
  c.fillRRect(f, 8, theme::surface);
  c.strokeRRect(f, 8, theme::border);
  c.fillEllipse({f.x + 1 + 8 + 3.5f, f.cy()}, 3.5f, 3.5f, footerOn ? theme::dotGreen : Color::rgb(0x9aa2ad));
  TextStyle fs;
  fs.size = 11.5f;
  fs.color = theme::muted;
  c.text(footerText, Rect{f.x + 1 + 8 + 7 + 6, f.y, f.w - 23, f.h}, fs);
}

}  // namespace ed::host
