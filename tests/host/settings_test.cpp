// SPDX-License-Identifier: GPL-3.0-only
// The comparison behind the 应用更改 button of a screen's dialog.
#include <gtest/gtest.h>

#include <windows.h>

#include "autostart.h"
#include "driver_card.h"
#include "host_view_model.h"

namespace {

using ed::host::ScreenInfo;
using ed::host::settingsDiffer;

TEST(SettingsDiffer, EqualAfterPuttingTheOriginalValueBack) {
  const ScreenInfo stored;
  ScreenInfo controls = stored;
  EXPECT_FALSE(settingsDiffer(stored, controls));
  controls.mbps = 12.0f;
  EXPECT_TRUE(settingsDiffer(stored, controls));
  controls.mbps = stored.mbps;
  EXPECT_FALSE(settingsDiffer(stored, controls));
}

TEST(SettingsDiffer, EverySettingOfTheDialogCounts) {
  const ScreenInfo stored;
  const auto changed = [&stored](auto&& change) {
    ScreenInfo controls = stored;
    change(controls);
    return settingsDiffer(stored, controls);
  };
  EXPECT_TRUE(changed([](ScreenInfo& s) { s.width = 1280; }));
  EXPECT_TRUE(changed([](ScreenInfo& s) { s.height = 720; }));
  EXPECT_TRUE(changed([](ScreenInfo& s) { s.fps = 75; }));
  EXPECT_TRUE(changed([](ScreenInfo& s) { s.advanced.gpu = L"GPU"; }));
  EXPECT_TRUE(changed([](ScreenInfo& s) { s.advanced.encoder = ed::codec::EncoderKind::Software; }));
  EXPECT_TRUE(changed([](ScreenInfo& s) { s.advanced.encrypt = true; }));
}

TEST(SettingsDiffer, StatusTextsDoNotCount) {
  const ScreenInfo stored;
  ScreenInfo other = stored;
  other.subtitle = L"上次连接 刚刚";
  other.error = L"网络出错";
  other.state = ed::host::ScreenState::Connected;
  EXPECT_FALSE(settingsDiffer(stored, other));
}

TEST(WithSettings, TakesOnlyTheSettingsOfTheChoice) {
  ScreenInfo current;
  current.name = L"客厅电视";
  current.subtitle = L"刚刚连接";
  current.state = ed::host::ScreenState::Connected;
  ScreenInfo chosen;  // made while the screen was still disconnected
  chosen.width = 1280;
  chosen.height = 720;
  chosen.fps = 60;
  chosen.mbps = 12.0f;
  chosen.advanced.encrypt = true;

  const ScreenInfo applied = ed::host::withSettings(current, chosen);

  EXPECT_FALSE(settingsDiffer(applied, chosen));
  EXPECT_EQ(applied.name, current.name);
  EXPECT_EQ(applied.subtitle, current.subtitle);
  EXPECT_EQ(applied.state, current.state);
}

TEST(DriverCard, OnlyTheModesMissingDoesNotClaimThePrimaryScreen) {
  using namespace ed::host;
  DriverCardInput in{DriverState::Installed, true, true};
  const auto claimsPrimary = [](const DriverCardState& c) { return c.text.find(L"主屏") != std::wstring::npos; };

  DriverCardState card = driverCardFor(in);
  EXPECT_TRUE(card.visible && card.screensWork);
  EXPECT_EQ(card.title, L"扩展屏组件需要更新");
  EXPECT_EQ(card.text, L"更新后可以使用 75 帧/秒；现在最高 60 帧/秒");
  EXPECT_EQ(card.button, L"更新");

  in.updatingModes = true;
  for (const Install install : {Install::Running, Install::Refused, Install::Failed, Install::Done}) {
    in.install = install;
    in.problem = L"安装没有成功，可以再试一次";
    EXPECT_FALSE(claimsPrimary(driverCardFor(in))) << static_cast<int>(install);
  }
  // While the installer runs the component looks broken and the screens are gone for a moment.
  in = {DriverState::Broken, false, false, Install::Running, true};
  card = driverCardFor(in);
  EXPECT_TRUE(card.busy && card.screensWork);
  EXPECT_FALSE(claimsPrimary(card));
  // A failed update that left it broken says so.
  in = {DriverState::Broken, false, false, Install::Failed, true, L"安装没有成功，可以再试一次"};
  EXPECT_FALSE(driverCardFor(in).screensWork);
  // Done: the card is gone.
  in = {DriverState::Installed, false, true, Install::Done, true};
  EXPECT_FALSE(driverCardFor(in).visible);
}

TEST(DriverCard, TheOtherStatesAreAsBefore) {
  using namespace ed::host;
  EXPECT_FALSE(driverCardFor({DriverState::Installed, false, true}).visible);
  const DriverCardState missing = driverCardFor({});
  EXPECT_EQ(missing.button, L"安装");
  EXPECT_FALSE(missing.screensWork);
  EXPECT_NE(missing.text.find(L"主屏"), std::wstring::npos);
  EXPECT_EQ(driverCardFor({DriverState::Broken}).button, L"修复");
  EXPECT_EQ(driverCardFor({DriverState::UpdateNeeded}).button, L"更新");
}

}  // namespace

// 开机自动启动, against a key of its own: the Run key is not touched.
TEST(Autostart, WritesAndRemovesTheQuotedCommand) {
  constexpr const wchar_t* kKey = L"Software\\ExtendedDisplayTest\\Run";
  EXPECT_FALSE(ed::host::autostartEnabled(kKey));
  ASSERT_TRUE(ed::host::setAutostartEnabled(true, kKey));
  EXPECT_TRUE(ed::host::autostartEnabled(kKey));
  wchar_t value[33000];
  DWORD size = sizeof value;
  ASSERT_EQ(RegGetValueW(HKEY_CURRENT_USER, kKey, ed::host::kRunValue, RRF_RT_REG_SZ, nullptr, value, &size),
            ERROR_SUCCESS);
  const std::wstring command = value;
  EXPECT_EQ(command.front(), L'"');
  EXPECT_NE(command.find(L".exe\" --autostart"), std::wstring::npos);
  EXPECT_TRUE(ed::host::setAutostartEnabled(false, kKey));
  EXPECT_TRUE(ed::host::setAutostartEnabled(false, kKey));  // already off
  EXPECT_FALSE(ed::host::autostartEnabled(kKey));
  RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\ExtendedDisplayTest");
}
