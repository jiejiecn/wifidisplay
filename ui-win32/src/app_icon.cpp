// SPDX-License-Identifier: GPL-3.0-only
#include "ed/ui/app_icon.h"

#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <map>

#include "ed/ui/canvas.h"

namespace ed::ui {

HICON loadAppIcon(HINSTANCE module, int size) {
  if (size <= 0 || !FindResourceW(module, MAKEINTRESOURCEW(1), RT_GROUP_ICON)) return nullptr;
  // Exported by name from Common Controls 6 only (both apps ask for it in their manifests).
  using Fn = HRESULT(WINAPI*)(HINSTANCE, PCWSTR, int, int, HICON*);
  static const Fn scaleDown = [] {
    HMODULE lib = LoadLibraryW(L"comctl32.dll");
    return lib ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(lib, "LoadIconWithScaleDown"))) : nullptr;
  }();
  HICON icon = nullptr;
  if (scaleDown && SUCCEEDED(scaleDown(module, MAKEINTRESOURCEW(1), size, size, &icon))) return icon;
  return static_cast<HICON>(LoadImageW(module, MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
}

namespace {

// Premultiplied BGRA pixels of the icon, decoded once per size (UI thread only). Independent of any render target.
IWICBitmap* iconBitmap(int size) {
  static std::map<int, ComPtr<IWICBitmap>> cache;
  auto [it, added] = cache.try_emplace(size);
  IWICImagingFactory* wic = Factories::get().wic();
  if (!added || !wic) return it->second.Get();
  HICON icon = loadAppIcon(GetModuleHandleW(nullptr), size);
  if (!icon) return nullptr;
  ComPtr<IWICBitmap> straight;
  ComPtr<IWICFormatConverter> convert;
  if (SUCCEEDED(wic->CreateBitmapFromHICON(icon, &straight)) && SUCCEEDED(wic->CreateFormatConverter(&convert)) &&
      SUCCEEDED(convert->Initialize(straight.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                    0.0, WICBitmapPaletteTypeCustom)))
    wic->CreateBitmapFromSource(convert.Get(), WICBitmapCacheOnLoad, &it->second);
  DestroyIcon(icon);
  return it->second.Get();
}

}  // namespace

void Canvas::appIcon(const Rect& r) {
  float dpiX = 96, dpiY = 96;
  rt_->GetDpi(&dpiX, &dpiY);
  const float s = dpiX / 96.0f;
  IWICBitmap* source = iconBitmap(static_cast<int>(std::lround(std::min(r.w, r.h) * s)));
  if (!source) return;
  ComPtr<ID2D1Bitmap> bitmap;
  if (FAILED(rt_->CreateBitmapFromWicBitmap(source, &bitmap))) return;
  // One bitmap pixel per physical pixel.
  const D2D1_SIZE_U px = bitmap->GetPixelSize();
  const float x = std::round(r.x * s) / s, y = std::round(r.y * s) / s;
  rt_->DrawBitmap(bitmap.Get(), D2D1::RectF(x, y, x + px.width / s, y + px.height / s), 1.0f,
                  D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
}

}  // namespace ed::ui
