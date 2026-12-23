// SPDX-License-Identifier: GPL-3.0-only
// The settings of one screen (mockup v7/04): what it streams, kept only by 应用更改.
#pragma once
#include <optional>
#include <vector>

#include "host_dialog.h"
#include "host_pages.h"

namespace ed::host {

class ScreenDialog : public HostDialog {
 public:
  ScreenDialog(ed::ui::Window& window, HostServices& svc, int screenId, ed::ui::Callback dismissed);

  void refresh() override;  // closes the dialog when the screen is gone
  void setPendingMbps(float mbps);  // moves the slider without applying (screenshots)

 protected:
  float layoutBody(ed::ui::Point origin, float width) override;
  void paintBody(ed::ui::Canvas& c, ed::ui::Point origin, float width) override;
  void layoutFooter(const ed::ui::Rect& inner, float top) override;

 private:
  ScreenInfo controls() const;
  void controlsChanged();
  void syncSettings(const ScreenInfo& s);
  void showEncoders(ed::codec::EncoderKind wanted);
  ed::codec::EncoderKind selectedEncoder() const;
  void apply();

  HostServices& svc_;
  int id_;
  ed::ui::cosmos::SettingsRow *resRow_, *fpsRow_, *speedRow_, *gpuRow_, *encRow_, *encryptRow_;
  ed::ui::Dropdown *res_, *fps_, *gpu_, *enc_;
  ed::ui::Slider* slider_;
  ed::ui::Label* speed_;
  ed::ui::Toggle* encrypt_;
  ed::ui::Button *done_, *cancel_, *apply_, *remove_;
  std::vector<GpuChoice> gpus_;
  std::optional<ScreenInfo> shown_;  // stored settings last written into the controls
  ScreenInfo written_;               // what the controls said right after that
  std::vector<ed::codec::EncoderKind> encoders_;
};

}  // namespace ed::host
