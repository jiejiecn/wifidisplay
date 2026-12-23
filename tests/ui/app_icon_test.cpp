// SPDX-License-Identifier: GPL-3.0-only
// The test exe has no icon resource: loading and drawing the program icon must do nothing.
#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "ed/ui/app_icon.h"
#include "ed/ui/canvas.h"

namespace ed::ui {
namespace {

TEST(AppIcon, MissingResourceLoadsNothing) {
  EXPECT_EQ(loadAppIcon(GetModuleHandleW(nullptr), 32), nullptr);
}

TEST(AppIcon, MissingResourceDrawsNothing) {
  Factories& f = Factories::get();
  ASSERT_TRUE(f.valid());
  ASSERT_NE(f.wic(), nullptr);
  ComPtr<IWICBitmap> bitmap;
  ASSERT_TRUE(SUCCEEDED(f.wic()->CreateBitmap(32, 32, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap)));
  ComPtr<ID2D1RenderTarget> target;
  ASSERT_TRUE(SUCCEEDED(f.d2d()->CreateWicBitmapRenderTarget(bitmap.Get(), D2D1::RenderTargetProperties(), &target)));
  target->BeginDraw();
  {
    Canvas c(target.Get());
    c.clear(Color::rgb(0xffffff));
    c.appIcon(Rect{4, 4, 20, 20});
  }
  ASSERT_TRUE(SUCCEEDED(target->EndDraw()));
  std::vector<std::uint32_t> pixels(32 * 32);
  ASSERT_TRUE(SUCCEEDED(bitmap->CopyPixels(nullptr, 32 * 4, 32 * 32 * 4, reinterpret_cast<BYTE*>(pixels.data()))));
  for (std::uint32_t p : pixels) ASSERT_EQ(p, 0xffffffffu);
}

}  // namespace
}  // namespace ed::ui
