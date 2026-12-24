// SPDX-License-Identifier: GPL-3.0-only
#include "ed/ui/cosmos.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <map>

namespace ed::ui::cosmos {

namespace {

constexpr float kWindowWidth = 896.0f, kWindowHeight = 560.0f;
constexpr float kColumnLeft = 494.0f, kColumnRight = 45.0f;  // inside the window border
constexpr float kColumnX = 495.0f, kColumnRoom = 401.0f;     // in the window: where it starts, what it needs
constexpr float kViewWidth = 894.0f, kViewHeight = 502.0f;   // the view in the 896x560 window
constexpr float kIndent = 36.0f;                             // text beside the icon of the head

// Where the column is in a window of `width` logical px.
float columnX(float width) {
  return width >= kWindowWidth - kRounding ? kColumnX : std::min(kColumnX, width - kColumnRoom);
}

// The picture at width x height physical pixels, premultiplied. Kept until the size changes (UI thread only);
// it belongs to no render target.
IWICBitmap* scaledArt(int resource, UINT width, UINT height) {
  struct Cached {
    UINT width = 0, height = 0;
    ComPtr<IWICBitmap> bitmap;
  };
  static std::map<int, Cached> cache;
  Cached& cached = cache[resource];
  if (width == cached.width && height == cached.height) return cached.bitmap.Get();
  cached = {width, height, nullptr};
  if (!width || !height) return nullptr;

  IWICImagingFactory* wic = Factories::get().wic();
  const HMODULE module = GetModuleHandleW(nullptr);
  const HRSRC found = FindResourceW(module, MAKEINTRESOURCEW(resource), RT_RCDATA);
  if (!wic || !found) return nullptr;
  const HGLOBAL loaded = LoadResource(module, found);
  auto* bytes = loaded ? static_cast<BYTE*>(LockResource(loaded)) : nullptr;
  if (!bytes) return nullptr;

  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICFormatConverter> convert;
  ComPtr<IWICBitmapScaler> scaler;
  if (FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(bytes, SizeofResource(module, found))) ||
      FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
      FAILED(decoder->GetFrame(0, &frame)) || FAILED(wic->CreateFormatConverter(&convert)) ||
      FAILED(convert->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                 WICBitmapPaletteTypeCustom)) ||
      FAILED(wic->CreateBitmapScaler(&scaler)) ||
      FAILED(scaler->Initialize(convert.Get(), width, height, WICBitmapInterpolationModeFant)))
    return nullptr;
  wic->CreateBitmapFromSource(scaler.Get(), WICBitmapCacheOnLoad, &cached.bitmap);
  return cached.bitmap.Get();
}

}  // namespace

// ------------------------------------------------------------------------------ text
TextStyle ts(float size, Color color, bool bold, bool mono) {
  TextStyle s;
  s.size = size;
  s.color = color;
  s.bold = bold;
  s.mono = mono;
  return s;
}

TextStyle cut(TextStyle s) {
  s.ellipsis = true;
  return s;
}

TextStyle wrapped(float size, Color color, float lineHeight, bool bold) {
  TextStyle s = ts(size, color, bold);
  s.wrap = true;
  s.lineHeight = lineHeight;
  s.v = VAlign::Top;
  return s;
}

float textWidth(const std::wstring& text, const TextStyle& st) { return std::ceil(measureText(text, st).w); }

float textHeight(const std::wstring& text, const TextStyle& st, float width) {
  return std::ceil(measureTextEx(text, st, width).height);
}

std::wstring fitName(const std::wstring& prefix, std::wstring name, const std::wstring& suffix, const TextStyle& st,
                     float width) {
  std::wstring out = prefix + name + suffix;
  while (!name.empty() && textWidth(out, st) > width) {
    name.pop_back();
    if (!name.empty() && IS_HIGH_SURROGATE(name.back())) name.pop_back();
    out = prefix + name + L"…" + suffix;
  }
  return out;
}

// ------------------------------------------------------------------------------ the window
namespace {
void paintBackdrop(Canvas& c, Size window) {
  const Rect all{0, 0, window.w, window.h};
  c.fillGradient(all, 0, 126,
                 {{0.0f, Color::rgb(0x080f1e)}, {0.66f, Color::rgb(0x0c1121)}, {1.0f, Color::rgb(0x0d1322)}});
  c.fillRadial(all, {window.w * 0.24f, window.h * 0.47f}, window.w * 0.47f, window.h * 0.74f, Color::rgb(0x142a48),
               1.0f);
}
}  // namespace

void drawBackdrop(Canvas& c, Size window) {
  // The window keeps the gradients as a bitmap: making them is most of the cost of a frame of an animation.
  if (BitmapCache* cache = c.bitmaps()) {
    ID2D1RenderTarget* target = c.target();
    ComPtr<ID2D1Bitmap>& bitmap = (*cache)[0];  // resource ids start at 1
    // By pixels: another DPI can leave the logical size as it was.
    const D2D1_SIZE_U pixels = target->GetPixelSize();
    if (!bitmap || bitmap->GetPixelSize().width != pixels.width || bitmap->GetPixelSize().height != pixels.height) {
      bitmap.Reset();
      ComPtr<ID2D1BitmapRenderTarget> own;
      if (SUCCEEDED(target->CreateCompatibleRenderTarget(D2D1::SizeF(window.w, window.h), pixels, &own))) {
        own->BeginDraw();
        {
          Canvas painter(own.Get());
          paintBackdrop(painter, window);
        }
        if (SUCCEEDED(own->EndDraw())) own->GetBitmap(&bitmap);
      }
    }
    if (bitmap) return target->DrawBitmap(bitmap.Get(), D2D1::RectF(0, 0, window.w, window.h));
  }
  paintBackdrop(c, window);
}

ArtPlace artPlace(Size window, float x, float y) {
  const float column = columnX(window.w);
  const float height = window.h >= kWindowHeight - kRounding ? kWindowHeight : window.h;
  return {x * column / kColumnX, y * height / kWindowHeight,
          std::max(0.0f, std::min(column / kColumnX, height / kWindowHeight))};
}

void drawArt(Canvas& c, Size window, const Art& art, float degrees) {
  ID2D1RenderTarget* target = c.target();
  float dpiX = 96, dpiY = 96;
  target->GetDpi(&dpiX, &dpiY);
  const float scale = dpiX / 96.0f;
  const ArtPlace at = artPlace(window, art.centreX, art.centreY);
  const UINT width = static_cast<UINT>(std::lround(art.width * at.scale * scale));
  const UINT height = static_cast<UINT>(std::lround(art.height * at.scale * scale));
  // The window keeps the upload for its target (an animation draws every frame); offscreen it is made each time.
  ComPtr<ID2D1Bitmap> once;
  ComPtr<ID2D1Bitmap>& bitmap = c.bitmaps() ? (*c.bitmaps())[art.resource] : once;
  if (!bitmap || bitmap->GetPixelSize().width != width || bitmap->GetPixelSize().height != height) {
    bitmap.Reset();
    IWICBitmap* source = scaledArt(art.resource, width, height);
    if (!source || FAILED(target->CreateBitmapFromWicBitmap(source, &bitmap))) return;
  }
  const float left = at.x - art.width * at.scale * 0.5f;
  const float top = at.y - art.height * at.scale * 0.5f;
  const float x = std::round(left * scale) / scale, y = std::round(top * scale) / scale;
  const D2D1_RECT_F to = D2D1::RectF(x, y, x + width / scale, y + height / scale);
  D2D1_MATRIX_3X2_F before;
  target->GetTransform(&before);
  if (degrees != 0)
    target->SetTransform(
        D2D1::Matrix3x2F::Rotation(degrees, D2D1::Point2F((to.left + to.right) * 0.5f, (to.top + to.bottom) * 0.5f)) *
        before);
  target->DrawBitmap(bitmap.Get(), to);
  target->SetTransform(before);
}

Rect column(const Rect& view) {
  const float right = view.right() - kColumnRight;
  const bool wide = view.w >= kViewWidth - kRounding;
  const float x =
      wide ? view.x + kColumnLeft : std::max(view.x + 15, std::min(view.x + kColumnLeft, right - kColumnWidth));
  return {x, view.y, wide ? kColumnWidth : std::min(kColumnWidth, right - x), view.h};
}

bool lowView(const Rect& view) { return view.h < kViewHeight - kRounding; }

// ------------------------------------------------------------------------------ dialogs
void drawShade(Canvas& c, const Rect& window) { c.fillRect(window, Color::rgb(0x051022, 0.6f)); }

void drawDialog(Canvas& c, const Rect& card) {
  c.shadow(card, 22, 20, 60, Color::rgb(0x020719, 0.5f));
  c.fillRRect(card, 22, theme::surface);
  c.strokeRRect(card, 22, Color::rgb(0xffffff, 0.21f));
}

void drawDialogFooter(Canvas& c, const Rect& inner, float top) {
  c.pushClipRRect(inner, 21);
  c.fillRect(Rect{inner.x, top, inner.w, inner.bottom() - top}, Color::rgb(0xffffff, 0.031f));
  c.fillRect(Rect{inner.x, top, inner.w, 1}, theme::border);
  c.popClip();
}

// ------------------------------------------------------------------------------ widgets
void SettingsRow::paintSelf(Canvas& c) {
  if (topBorder) c.fillRect(Rect{bounds.x, bounds.y, bounds.w, 1}, theme::border);
  drawIcon(c, icon, {bounds.x, bounds.cy() - 8.0f}, 16.0f, hint);
  const float tx = bounds.x + 26;
  const float tw = bounds.w - 26 - 160;
  const TextStyle name = cut(ts(12.5f, theme::text));
  if (sub.empty()) {
    c.text(title, Rect{tx, bounds.y, tw, bounds.h}, name);
  } else {
    const float top = std::round(bounds.cy() - 15.0f);
    c.text(title, Rect{tx, top, tw, 16}, name);
    c.text(sub, Rect{tx, top + 16, bounds.w - 26 - Toggle::kWidth - 10, 14}, cut(ts(11, note)));
  }
}

void placeDropdown(Dropdown& d, const Rect& row, float maxWidth) {
  const auto i = static_cast<size_t>(d.selected);
  const std::wstring text = i < d.items.size() ? d.items[i] : L"";
  const float wanted = std::ceil(measureText(text, ts(12, theme::text)).w) + 39.0f;
  const float w = std::clamp(wanted, 84.0f, maxWidth);
  d.ellipsis = wanted > maxWidth;  // trim only when the cap is reached
  d.bounds = {row.right() - w, std::round(row.cy() - 14), w, 28};
}

void CloseButton::paintSelf(Canvas& c) {
  if (hovered()) c.fillRRect(bounds, 8, pressed() ? theme::captionPressed : theme::captionHover);
  drawIcon(c, Icon::Close, {bounds.cx() - 9.0f, bounds.cy() - 9.0f}, 18.0f, glyph, 1.6f);
}

const wchar_t* CloseButton::cursor() const { return IDC_HAND; }

void StatusLine::paintSelf(Canvas& c) {
  const Point dot{bounds.x + 3.5f, bounds.cy() + 0.5f};
  if (hollow) {
    c.strokeEllipse(dot, 3.6f, 3.6f, lit, 1.8f);  // 9 across with the line
    if (ringOpacity > 0.0f) {
      const float r = 4.0f * ringScale;
      c.strokeEllipse(dot, r, r, lit.withAlpha(ringOpacity), ringScale);
    }
  } else {
    if (on) c.fillRadial(bounds.inset(-8), dot, 10, 10, lit.withAlpha(0.45f), 1.0f);
    c.fillEllipse(dot, 3.5f, 3.5f, on ? lit : busy ? theme::warn : theme::dim);
  }
  c.text(text, bounds.inset(14, 0, 0, 0), cut(ts(12, on || hollow ? lit : hint)));
}

HeadBar::HeadBar(Icon deviceIcon, Callback openSettings) : icon(deviceIcon) {
  name = add<Label>(L"", cut(ts(16, theme::text, true)));
  status = add<StatusLine>();
  settings = add<Button>(L"设置");
  settings->icon = Icon::Sliders;
  settings->fontSize = 13;
  settings->height = 34;
  settings->paddingX = 16;
  settings->onClicked = std::move(openSettings);
}

void HeadBar::paintSelf(Canvas& c) { drawIcon(c, icon, {bounds.x, bounds.y + 8}, 24, lit, 1.8f); }

void HeadBar::layout() {
  const float bw = settings->preferredWidth();
  settings->bounds = {bounds.right() - bw, bounds.y + 3, bw, settings->preferredHeight()};
  const float x = bounds.x + kIndent, w = settings->bounds.x - 10 - x;
  name->bounds = {x, bounds.y, w, 22};
  status->bounds = {x, bounds.y + 23, w, 16};
}

}  // namespace ed::ui::cosmos
