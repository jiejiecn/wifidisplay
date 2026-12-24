// SPDX-License-Identifier: GPL-3.0-only
// Screenshot and test states the shared mock does not have: any number of screens, long names, error texts.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "mock_host_view_model.h"

namespace ed::host {

struct SceneOptions {
  int screens = -1;           // 0..4; -1 = the mock's two
  std::wstring screenCase;    // "disconnected", "online", "needs-pairing", "reconnecting", "error"
  bool longName = false;
  bool removable = false;
  bool noNearby = false;
  std::wstring digits;        // typed into the code dialog
  std::wstring dialogError;   // what the code dialog says went wrong
  std::wstring addressError;  // the result of 手动输入地址
};

class SceneViewModel : public MockHostViewModel {
 public:
  explicit SceneViewModel(const MockOptions& mock = {}, const SceneOptions& scene = {});

  std::vector<ScreenInfo> screens() const override { return list_; }
  void updateScreen(const ScreenInfo& s) override;
  void connect(int id) override;
  void disconnect(int id) override;
  void remove(int id) override;
  std::vector<NearbyScreen> nearby() const override;
  PairDialogState pairDialog() const override;
  ConnectStatus connectStatus() const override;

 protected:
  std::vector<ScreenInfo> list_;  // tests change it

 private:
  void setState(int id, ScreenState state);

  SceneOptions scene_;
};

}  // namespace ed::host
