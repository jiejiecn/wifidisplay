// SPDX-License-Identifier: GPL-3.0-only
// Partial repaints and the kept backdrop, on an offscreen target.
#include <gtest/gtest.h>

#include <windows.h>

#include <vector>

#include "ed/ui/cosmos.h"

namespace ed::ui {
namespace {

constexpr UINT kWidth = 200, kHeight = 100;

struct Offscreen : ::testing::Test {
  Offscreen() {
    Factories& f = Factories::get();
    EXPECT_TRUE(SUCCEEDED(f.wic()->CreateBitmap(kWidth, kHeight, GUID_WICPixelFormat32bppPBGRA,
                                                WICBitmapCacheOnLoad, &bitmap)));
    const auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    EXPECT_TRUE(SUCCEEDED(f.d2d()->CreateWicBitmapRenderTarget(bitmap.Get(), props, &target)));
  }
  std::vector<UINT32> pixels() {
    std::vector<UINT32> out(kWidth * kHeight);
    EXPECT_TRUE(SUCCEEDED(bitmap->CopyPixels(nullptr, kWidth * 4, kWidth * kHeight * 4,
                                             reinterpret_cast<BYTE*>(out.data()))));
    return out;
  }
  ComPtr<IWICBitmap> bitmap;
  ComPtr<ID2D1RenderTarget> target;
};

TEST_F(Offscreen, APartialRepaintSkipsNothingDrawnUnderATransform) {
  const Rect dirty{100, 0, 60, 40};  // where the transform puts what is drawn at the origin
  const auto draw = [&](bool partial) {
    target->BeginDraw();
    target->Clear(D2D1::ColorF(0));
    {
      Canvas c(target.Get());
      if (partial) c.setDirty(dirty);
      target->SetTransform(D2D1::Matrix3x2F::Scale(2, 2) * D2D1::Matrix3x2F::Translation(100, 0));
      c.fillRect(Rect{0, 0, 10, 10}, theme::white);
      c.pushClipRRect(Rect{12, 0, 10, 10}, 3);
      c.fillEllipse({17, 5}, 4, 4, theme::white);
      c.popClip();
      target->SetTransform(D2D1::Matrix3x2F::Identity());
    }
    EXPECT_TRUE(SUCCEEDED(target->EndDraw()));
    return pixels();
  };
  const auto whole = draw(false);
  EXPECT_NE(whole[10 * kWidth + 110], whole[60 * kWidth + 10]);  // it is there
  EXPECT_TRUE(draw(true) == whole);
}

TEST_F(Offscreen, APartialRepaintSkipsWhatLiesOutside) {
  target->BeginDraw();
  Canvas c(target.Get());
  c.setDirty({100, 0, 50, 50});
  EXPECT_TRUE(c.culled({0, 0, 20, 20}));
  EXPECT_FALSE(c.culled({90, 0, 20, 20}));
  EXPECT_TRUE(SUCCEEDED(target->EndDraw()));
}

TEST_F(Offscreen, TheBackdropIsKeptFromFrameToFrame) {
  for (const float dpi : {96.0f, 120.0f, 168.0f}) {
    target->SetDpi(dpi, dpi);
    const Size window{kWidth * 96.0f / dpi, kHeight * 96.0f / dpi};
    BitmapCache cache;
    ComPtr<ID2D1Bitmap> first;
    for (int frame = 0; frame < 2; ++frame) {
      target->BeginDraw();
      {
        Canvas c(target.Get(), &cache);
        cosmos::drawBackdrop(c, window);
      }
      EXPECT_TRUE(SUCCEEDED(target->EndDraw()));
      ASSERT_EQ(cache.size(), 1u);
      if (!frame) first = cache.begin()->second;
    }
    EXPECT_EQ(cache.begin()->second.Get(), first.Get()) << dpi;
    EXPECT_EQ(first->GetPixelSize().width, kWidth) << dpi;
    EXPECT_EQ(first->GetPixelSize().height, kHeight) << dpi;
  }
}

}  // namespace
}  // namespace ed::ui
