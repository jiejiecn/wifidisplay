// SPDX-License-Identifier: GPL-3.0-only
// The code dialog's keyboard handling, on a window that is never created.
#include <gtest/gtest.h>

#include <windows.h>

#include <vector>

#include "mock_host_view_model.h"
#include "pair_dialog.h"

namespace {

class Recording : public ed::host::MockHostViewModel {
 public:
  Recording() : MockHostViewModel({.dialog = L"empty"}) {}
  void submitCode(const std::wstring& code) override {
    codes.push_back(code);
    MockHostViewModel::submitCode(code);  // answers "wrong code", which clears the boxes
  }
  std::vector<std::wstring> codes;
};

TEST(PairDialog, SubmitsAtSixDigitsWithBackspaceAndEscape) {
  ed::ui::Window window({});
  Recording vm;
  ed::host::PairDialog dialog(window, vm);
  for (const unsigned key : {'1', '2', '9'}) EXPECT_TRUE(dialog.onKeyDown(key));
  dialog.onKeyDown(VK_BACK);
  for (const unsigned key : {'3', '4', 'A', '5'}) dialog.onKeyDown(key);
  EXPECT_TRUE(vm.codes.empty());
  dialog.onKeyDown(VK_NUMPAD6);
  ASSERT_EQ(vm.codes.size(), 1u);
  EXPECT_EQ(vm.codes[0], L"123456");
  // After the error the next six start from nothing.
  for (int i = 0; i < 6; ++i) dialog.onKeyDown('7');
  ASSERT_EQ(vm.codes.size(), 2u);
  EXPECT_EQ(vm.codes[1], L"777777");
  dialog.onKeyDown(VK_ESCAPE);
  EXPECT_FALSE(vm.pairDialog().open);
}

}  // namespace
