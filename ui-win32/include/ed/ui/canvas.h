// SPDX-License-Identifier: GPL-3.0-only
// Thin drawing layer over Direct2D 1.0 + DirectWrite 1.0 (Windows 7 SP1 compatible).
#pragma once
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "ed/ui/geometry.h"
#include "ed/ui/theme.h"

namespace ed::ui {

using Microsoft::WRL::ComPtr;

namespace font {
inline constexpr const wchar_t* ui = L"Microsoft YaHei UI";
inline constexpr const wchar_t* mono = L"Consolas";
inline constexpr const wchar_t* latin = L"Segoe UI";  // Latin/digits of proportional text
}  // namespace font

enum class HAlign { Left, Center, Right };
enum class VAlign { Top, Middle, Bottom };

struct TextStyle {
  float size = 13.0f;
  bool bold = false;
  bool mono = false;
  bool semibold = false;  // weight 600, unless bold
  Color color = theme::text;
  HAlign h = HAlign::Left;
  VAlign v = VAlign::Middle;
  bool wrap = false;
  float lineHeight = 0.0f;  // uniform line height in px when > 0
  bool ellipsis = false;
};

struct TextMetrics {
  float width = 0, height = 0, baseline = 0;
  int lines = 1;
};

// Process-wide device independent factories.
class Factories {
 public:
  static Factories& get();
  bool valid() const { return d2d_ && dwrite_; }
  ID2D1Factory* d2d() const { return d2d_.Get(); }
  IDWriteFactory* dwrite() const { return dwrite_.Get(); }
  IWICImagingFactory* wic() const { return wic_.Get(); }
  ID2D1StrokeStyle* roundStroke() const { return roundStroke_.Get(); }
  ComPtr<IDWriteTextLayout> layout(std::wstring_view text, const TextStyle& st, float maxW, float maxH);

 private:
  Factories();
  IDWriteTextFormat* format(const TextStyle& st);
  ComPtr<ID2D1Factory> d2d_;
  ComPtr<IDWriteFactory> dwrite_;
  ComPtr<IWICImagingFactory> wic_;
  ComPtr<ID2D1StrokeStyle> roundStroke_;
  std::unordered_map<std::string, ComPtr<IDWriteTextFormat>> formats_;
};

// Measure a single-line (or wrapped, if st.wrap and maxWidth given) string.
TextMetrics measureTextEx(std::wstring_view text, const TextStyle& st, float maxWidth = 1.0e6f);
inline Size measureText(std::wstring_view text, const TextStyle& st, float maxWidth = 1.0e6f) {
  TextMetrics m = measureTextEx(text, st, maxWidth);
  return {m.width, m.height};
}

// A piece of inline text with its own style (baseline aligned with its neighbours).
struct Run {
  std::wstring text;
  TextStyle style;
  float gapBefore = 0.0f;
};
float runsWidth(const std::vector<Run>& runs);

// Bitmaps on the device of one render target, by resource id. Whoever owns the target keeps them and empties this
// when it makes a new target.
using BitmapCache = std::map<int, ComPtr<ID2D1Bitmap>>;

class Canvas {
 public:
  explicit Canvas(ID2D1RenderTarget* rt, BitmapCache* bitmaps = nullptr);
  ID2D1RenderTarget* target() const { return rt_; }
  BitmapCache* bitmaps() const { return bitmaps_; }  // null offscreen
  // Only this part is being repainted (the caller clips to it): what lies outside is not drawn at all, so that a
  // repaint of a part costs about that part.
  void setDirty(const Rect& area) {
    dirty_ = area;
    partial_ = true;
  }
  // Whether nothing drawn within `r`, give or take `spill`, can show. Never under a transform of the target: `r` is
  // then not in the coordinates of the dirty area.
  bool culled(const Rect& r, float spill = 4.0f) const;

  void clear(Color c);
  void fillRect(const Rect& r, Color c);
  // Borders follow CSS border-box semantics: the stroke lies inside `r`.
  void strokeRect(const Rect& r, Color c, float w = 1.0f);
  void fillRRect(const Rect& r, float radius, Color c);
  void strokeRRect(const Rect& r, float radius, Color c, float w = 1.0f);
  // CSS style linear gradient (angle in degrees, 180 = top to bottom, 135 = diagonal).
  void fillRRectGradient(const Rect& r, float radius, Color c0, Color c1, float cssAngleDeg);
  struct GradStop {
    float pos;
    Color color;
  };
  void fillGradient(const Rect& r, float radius, float cssAngleDeg, const std::vector<GradStop>& stops);
  // CSS radial-gradient(rx ry at center, color, transparent stopFrac) painted into area.
  void fillRadial(const Rect& area, Point center, float rx, float ry, Color inner, float stopFrac);
  void fillEllipse(Point c, float rx, float ry, Color col);
  void strokeEllipse(Point c, float rx, float ry, Color col, float w = 1.0f);
  void line(Point a, Point b, Color c, float w = 1.0f);
  void polyline(const std::vector<Point>& pts, Color c, float w);
  // Approximated soft shadow (D2D 1.0 has no blur effect).
  void shadow(const Rect& r, float radius, float dy, float blur, Color c);

  // The program's icon in the square `r`, on whole physical pixels; nothing when the exe has no icon.
  void appIcon(const Rect& r);

  void pushClip(const Rect& r);
  void pushClipRRect(const Rect& r, float radius);
  void popClip();

  void text(std::wstring_view s, const Rect& r, const TextStyle& st);
  // Draw baseline-aligned runs starting at x; returns end x.
  float runs(const std::vector<Run>& runs, float x, float baselineY);
  // Vertically centres the tallest run line on centerY.
  float runsMiddle(const std::vector<Run>& runs, float x, float centerY);

  // Generic path stroking/filling (used by icons).
  void strokePath(const std::function<void(ID2D1GeometrySink*)>& build, Color c, float w);
  void fillPath(const std::function<void(ID2D1GeometrySink*)>& build, Color c);

 private:
  void setColor(Color c);
  ID2D1RenderTarget* rt_;
  BitmapCache* bitmaps_;
  Rect dirty_;
  bool partial_ = false;
  ComPtr<ID2D1SolidColorBrush> brush_;
  struct ClipEntry {
    bool layer;
    ComPtr<ID2D1Layer> l;
  };
  std::vector<ClipEntry> clips_;
};

}  // namespace ed::ui
