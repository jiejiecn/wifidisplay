// SPDX-License-Identifier: GPL-3.0-only
#include "ed/ui/canvas.h"

#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ed::ui {

namespace {
D2D1_COLOR_F toD2D(Color c) { return D2D1::ColorF(c.r, c.g, c.b, c.a); }
D2D1_RECT_F toD2D(const Rect& r) { return D2D1::RectF(r.x, r.y, r.right(), r.bottom()); }
float clampRadius(const Rect& r, float rad) { return std::max(0.0f, std::min(rad, std::min(r.w, r.h) * 0.5f)); }
}  // namespace

// ---------------------------------------------------------------- Factories
Factories& Factories::get() {
  static Factories f;
  return f;
}

Factories::Factories() {
  // WIC needs COM; tolerate an already initialised apartment.
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  D2D1_FACTORY_OPTIONS opt{};
  D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), &opt,
                    reinterpret_cast<void**>(d2d_.GetAddressOf()));
  DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                      reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()));
  CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic_));
  if (d2d_) {
    D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                                  D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    d2d_->CreateStrokeStyle(sp, nullptr, 0, &roundStroke_);
  }
}

IDWriteTextFormat* Factories::format(const TextStyle& st) {
  char key[96];
  std::snprintf(key, sizeof key, "%.2f|%d|%d|%d|%d|%d|%d|%.2f", st.size, st.bold ? 1 : 0, st.semibold ? 1 : 0, st.mono ? 1 : 0,
                static_cast<int>(st.h), static_cast<int>(st.v), st.wrap ? 1 : 0, st.lineHeight);
  auto it = formats_.find(key);
  if (it != formats_.end()) return it->second.Get();
  ComPtr<IDWriteTextFormat> fmt;
  HRESULT hr = dwrite_->CreateTextFormat(st.mono ? font::mono : font::ui, nullptr,
                                         st.bold       ? DWRITE_FONT_WEIGHT_BOLD
                                         : st.semibold ? DWRITE_FONT_WEIGHT_SEMI_BOLD
                                                       : DWRITE_FONT_WEIGHT_NORMAL,
                                         DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, st.size, L"zh-CN", &fmt);
  if (FAILED(hr)) return nullptr;
  fmt->SetTextAlignment(st.h == HAlign::Left     ? DWRITE_TEXT_ALIGNMENT_LEADING
                        : st.h == HAlign::Center ? DWRITE_TEXT_ALIGNMENT_CENTER
                                                 : DWRITE_TEXT_ALIGNMENT_TRAILING);
  fmt->SetParagraphAlignment(st.v == VAlign::Top      ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR
                             : st.v == VAlign::Middle ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER
                                                      : DWRITE_PARAGRAPH_ALIGNMENT_FAR);
  fmt->SetWordWrapping(st.wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
  if (st.lineHeight > 0.0f)
    fmt->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, st.lineHeight, st.lineHeight * 0.8f);
  IDWriteTextFormat* raw = fmt.Get();
  formats_[key] = std::move(fmt);
  return raw;
}

ComPtr<IDWriteTextLayout> Factories::layout(std::wstring_view text, const TextStyle& st, float maxW, float maxH) {
  ComPtr<IDWriteTextLayout> lay;
  if (!dwrite_) return lay;
  IDWriteTextFormat* fmt = format(st);
  if (!fmt) return lay;
  dwrite_->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), fmt, std::max(maxW, 0.0f),
                            std::max(maxH, 0.0f), &lay);
  if (lay && !st.mono) {
    // Latin glyphs come from Segoe UI like the mockup's font stack; CJK stays in Microsoft YaHei UI.
    UINT32 n = static_cast<UINT32>(text.size());
    UINT32 i = 0;
    while (i < n) {
      if (text[i] < 0x80) {
        UINT32 j = i;
        while (j < n && text[j] < 0x80) ++j;
        lay->SetFontFamilyName(font::latin, DWRITE_TEXT_RANGE{i, j - i});
        i = j;
      } else {
        ++i;
      }
    }
  }
  if (lay && st.ellipsis) {
    ComPtr<IDWriteInlineObject> sign;
    dwrite_->CreateEllipsisTrimmingSign(fmt, &sign);
    DWRITE_TRIMMING t{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    lay->SetTrimming(&t, sign.Get());
  }
  return lay;
}

TextMetrics measureTextEx(std::wstring_view text, const TextStyle& st, float maxWidth) {
  TextStyle s = st;
  s.v = VAlign::Top;
  s.h = HAlign::Left;
  s.ellipsis = false;
  TextMetrics out;
  auto lay = Factories::get().layout(text, s, maxWidth, 1.0e6f);
  if (!lay) return out;
  DWRITE_TEXT_METRICS tm{};
  lay->GetMetrics(&tm);
  out.width = tm.widthIncludingTrailingWhitespace;
  out.height = tm.height;
  out.lines = static_cast<int>(tm.lineCount);
  DWRITE_LINE_METRICS lm[8]{};
  UINT32 n = 0;
  lay->GetLineMetrics(lm, 8, &n);
  out.baseline = n > 0 ? lm[0].baseline : tm.height * 0.8f;
  return out;
}

float runsWidth(const std::vector<Run>& runs) {
  float w = 0;
  for (const auto& r : runs) {
    TextStyle s = r.style;
    s.wrap = false;
    w += r.gapBefore + measureTextEx(r.text, s).width;
  }
  return w;
}

// ------------------------------------------------------------------- Canvas
Canvas::Canvas(ID2D1RenderTarget* rt, BitmapCache* bitmaps) : rt_(rt), bitmaps_(bitmaps) {
  rt_->CreateSolidColorBrush(D2D1::ColorF(0), &brush_);
}

bool Canvas::culled(const Rect& r, float spill) const {
  if (!partial_) return false;
  D2D1_MATRIX_3X2_F transform;
  rt_->GetTransform(&transform);
  if (!D2D1::Matrix3x2F::ReinterpretBaseType(&transform)->IsIdentity()) return false;
  return r.right() + spill <= dirty_.x || r.x - spill >= dirty_.right() || r.bottom() + spill <= dirty_.y ||
         r.y - spill >= dirty_.bottom();
}

void Canvas::setColor(Color c) { brush_->SetColor(toD2D(c)); }

void Canvas::clear(Color c) { rt_->Clear(toD2D(c)); }

void Canvas::fillRect(const Rect& r, Color c) {
  if (culled(r)) return;
  setColor(c);
  rt_->FillRectangle(toD2D(r), brush_.Get());
}

void Canvas::strokeRect(const Rect& r, Color c, float w) {
  if (culled(r)) return;
  setColor(c);
  rt_->DrawRectangle(toD2D(r.inset(w * 0.5f)), brush_.Get(), w);
}

void Canvas::fillRRect(const Rect& r, float radius, Color c) {
  if (culled(r)) return;
  setColor(c);
  float rad = clampRadius(r, radius);
  rt_->FillRoundedRectangle(D2D1::RoundedRect(toD2D(r), rad, rad), brush_.Get());
}

void Canvas::strokeRRect(const Rect& r, float radius, Color c, float w) {
  if (culled(r)) return;
  setColor(c);
  Rect in = r.inset(w * 0.5f);
  float rad = clampRadius(in, radius - w * 0.5f);
  rt_->DrawRoundedRectangle(D2D1::RoundedRect(toD2D(in), rad, rad), brush_.Get(), w);
}

void Canvas::fillRRectGradient(const Rect& r, float radius, Color c0, Color c1, float cssAngleDeg) {
  fillGradient(r, radius, cssAngleDeg, {{0.0f, c0}, {1.0f, c1}});
}

void Canvas::fillGradient(const Rect& r, float radius, float cssAngleDeg, const std::vector<GradStop>& stops) {
  if (culled(r)) return;
  const float pi = 3.14159265f;
  float a = cssAngleDeg * pi / 180.0f;
  float dx = std::sin(a), dy = -std::cos(a);
  float half = (std::fabs(r.w * dx) + std::fabs(r.h * dy)) * 0.5f;
  Point c{r.cx(), r.cy()};
  std::vector<D2D1_GRADIENT_STOP> gs;
  for (const auto& s : stops) gs.push_back({s.pos, toD2D(s.color)});
  ComPtr<ID2D1GradientStopCollection> coll;
  if (FAILED(rt_->CreateGradientStopCollection(gs.data(), static_cast<UINT32>(gs.size()), &coll))) return;
  ComPtr<ID2D1LinearGradientBrush> gb;
  rt_->CreateLinearGradientBrush(
      D2D1::LinearGradientBrushProperties(D2D1::Point2F(c.x - dx * half, c.y - dy * half),
                                          D2D1::Point2F(c.x + dx * half, c.y + dy * half)),
      coll.Get(), &gb);
  if (!gb) return;
  float rad = clampRadius(r, radius);
  if (rad > 0.0f)
    rt_->FillRoundedRectangle(D2D1::RoundedRect(toD2D(r), rad, rad), gb.Get());
  else
    rt_->FillRectangle(toD2D(r), gb.Get());
}

void Canvas::fillRadial(const Rect& area, Point center, float rx, float ry, Color inner, float stopFrac) {
  if (culled(area)) return;
  D2D1_GRADIENT_STOP stops[3] = {{0.0f, toD2D(inner)},
                                 {stopFrac, toD2D(inner.withAlpha(0.0f))},
                                 {1.0f, toD2D(inner.withAlpha(0.0f))}};
  ComPtr<ID2D1GradientStopCollection> coll;
  if (FAILED(rt_->CreateGradientStopCollection(stops, 3, &coll))) return;
  ComPtr<ID2D1RadialGradientBrush> gb;
  rt_->CreateRadialGradientBrush(
      D2D1::RadialGradientBrushProperties(D2D1::Point2F(center.x, center.y), D2D1::Point2F(0, 0), rx, ry), coll.Get(),
      &gb);
  if (gb) rt_->FillRectangle(toD2D(area), gb.Get());
}

void Canvas::fillEllipse(Point c, float rx, float ry, Color col) {
  if (culled({c.x - rx, c.y - ry, 2 * rx, 2 * ry})) return;
  setColor(col);
  rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(c.x, c.y), rx, ry), brush_.Get());
}

void Canvas::strokeEllipse(Point c, float rx, float ry, Color col, float w) {
  if (culled({c.x - rx, c.y - ry, 2 * rx, 2 * ry})) return;
  setColor(col);
  rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(c.x, c.y), rx, ry), brush_.Get(), w, Factories::get().roundStroke());
}

void Canvas::line(Point a, Point b, Color c, float w) {
  if (culled({std::min(a.x, b.x), std::min(a.y, b.y), std::fabs(b.x - a.x), std::fabs(b.y - a.y)})) return;
  setColor(c);
  rt_->DrawLine(D2D1::Point2F(a.x, a.y), D2D1::Point2F(b.x, b.y), brush_.Get(), w, Factories::get().roundStroke());
}

void Canvas::polyline(const std::vector<Point>& pts, Color c, float w) {
  if (pts.size() < 2) return;
  strokePath(
      [&](ID2D1GeometrySink* s) {
        s->BeginFigure(D2D1::Point2F(pts[0].x, pts[0].y), D2D1_FIGURE_BEGIN_HOLLOW);
        for (size_t i = 1; i < pts.size(); ++i) s->AddLine(D2D1::Point2F(pts[i].x, pts[i].y));
        s->EndFigure(D2D1_FIGURE_END_OPEN);
      },
      c, w);
}

void Canvas::shadow(const Rect& r, float radius, float dy, float blur, Color c) {
  const int n = 6;
  for (int k = n; k >= 1; --k) {
    float t = static_cast<float>(k) / n;
    float e = blur * 0.5f * t;
    Rect rr{r.x - e, r.y + dy - e, r.w + 2 * e, r.h + 2 * e};
    fillRRect(rr, radius + e, c.scaledAlpha(0.55f / n));
  }
}

void Canvas::pushClip(const Rect& r) {
  rt_->PushAxisAlignedClip(toD2D(r), D2D1_ANTIALIAS_MODE_ALIASED);
  clips_.push_back({false, nullptr});
}

void Canvas::pushClipRRect(const Rect& r, float radius) {
  ComPtr<ID2D1RoundedRectangleGeometry> g;
  if (culled(r)) return pushClip(r);  // nothing inside can show: no layer needed
  float rad = clampRadius(r, radius);
  Factories::get().d2d()->CreateRoundedRectangleGeometry(D2D1::RoundedRect(toD2D(r), rad, rad), &g);
  ComPtr<ID2D1Layer> layer;
  rt_->CreateLayer(&layer);
  rt_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), g.Get()), layer.Get());
  clips_.push_back({true, std::move(layer)});
}

void Canvas::popClip() {
  if (clips_.empty()) return;
  if (clips_.back().layer)
    rt_->PopLayer();
  else
    rt_->PopAxisAlignedClip();
  clips_.pop_back();
}

void Canvas::text(std::wstring_view s, const Rect& r, const TextStyle& st) {
  if (s.empty() || r.w <= 0 || r.h <= 0 || culled(r, 12)) return;  // glyphs may reach past the box
  auto lay = Factories::get().layout(s, st, r.w, r.h);
  if (!lay) return;
  setColor(st.color);
  rt_->DrawTextLayout(D2D1::Point2F(std::round(r.x), std::round(r.y)), lay.Get(), brush_.Get(),
                      D2D1_DRAW_TEXT_OPTIONS_NONE);
}

float Canvas::runs(const std::vector<Run>& rs, float x, float baselineY) {
  for (const auto& r : rs) {
    x += r.gapBefore;
    TextStyle s = r.style;
    s.wrap = false;
    s.ellipsis = false;
    s.h = HAlign::Left;
    s.v = VAlign::Top;
    TextMetrics m = measureTextEx(r.text, s);
    auto lay = Factories::get().layout(r.text, s, m.width + 2.0f, m.height + 2.0f);
    if (lay) {
      setColor(s.color);
      rt_->DrawTextLayout(D2D1::Point2F(std::round(x), std::round(baselineY - m.baseline)), lay.Get(), brush_.Get(),
                          D2D1_DRAW_TEXT_OPTIONS_NONE);
    }
    x += m.width;
  }
  return x;
}

float Canvas::runsMiddle(const std::vector<Run>& rs, float x, float centerY) {
  float asc = 0, desc = 0;
  for (const auto& r : rs) {
    TextStyle s = r.style;
    s.wrap = false;
    TextMetrics m = measureTextEx(r.text, s);
    asc = std::max(asc, m.baseline);
    desc = std::max(desc, m.height - m.baseline);
  }
  float lineH = asc + desc;
  return runs(rs, x, centerY - lineH * 0.5f + asc);
}

void Canvas::strokePath(const std::function<void(ID2D1GeometrySink*)>& build, Color c, float w) {
  ComPtr<ID2D1PathGeometry> g;
  if (FAILED(Factories::get().d2d()->CreatePathGeometry(&g))) return;
  ComPtr<ID2D1GeometrySink> sink;
  if (FAILED(g->Open(&sink))) return;
  build(sink.Get());
  sink->Close();
  setColor(c);
  rt_->DrawGeometry(g.Get(), brush_.Get(), w, Factories::get().roundStroke());
}

void Canvas::fillPath(const std::function<void(ID2D1GeometrySink*)>& build, Color c) {
  ComPtr<ID2D1PathGeometry> g;
  if (FAILED(Factories::get().d2d()->CreatePathGeometry(&g))) return;
  ComPtr<ID2D1GeometrySink> sink;
  if (FAILED(g->Open(&sink))) return;
  build(sink.Get());
  sink->Close();
  setColor(c);
  rt_->FillGeometry(g.Get(), brush_.Get());
}

}  // namespace ed::ui
