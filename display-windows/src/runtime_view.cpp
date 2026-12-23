// SPDX-License-Identifier: GPL-3.0-only
// Runtime view (mockup 04): frame + overlays drawn locally by the display (R11, never part of the encoded frame).
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "display_views.h"
#include "demo_frame_renderer.h"
#include "ed/ui/icons.h"

namespace ed::display {

using namespace ed::ui;

namespace {

TextStyle ts(float size, Color color, bool bold = false, bool mono = false) {
  TextStyle s;
  s.size = size;
  s.color = color;
  s.bold = bold;
  s.mono = mono;
  return s;
}

std::wstring fmt1(float v) {
  wchar_t b[32];
  std::swprintf(b, 32, L"%.1f", static_cast<double>(v));
  return b;
}

// Floating overlay surface: translucent white with accent border (CSS: backdrop-filter blur is not available).
void overlaySurface(Canvas& c, const Rect& r, float radius, float alphaFill, float shadowDy, float shadowBlur,
                    float shadowAlpha) {
  softShadow(c, r, radius, shadowDy, shadowBlur, Color::rgb(0x1f324a, shadowAlpha));
  c.fillRRect(r, radius, Color::rgb(0xffffff, alphaFill));
  c.strokeRRect(r, radius, theme::accent.withAlpha(0.18f));
}

// ---- elements: where they go in the video area and how they look

// A video area narrower than this (a window) gets the compact elements of mockup v3, otherwise those of v2.
constexpr float kCompactBelow = 1100.0f;

struct Metrics {
  bool compact;
  float margin;    // to the edges of the area
  float pillText, pillPad, pillH;
  float hintText, hintPad, hintH;
};

Metrics metrics(const Rect& area) {
  if (area.w < kCompactBelow) return {true, 12, 11.5f, 11, 26, 11.0f, 10, 26};
  return {false, 16, 12.0f, 13, 30, 11.5f, 12, 30};
}

std::wstring leftPillText(const RuntimeStats& st) { return st.hostName + L" · 已连接"; }

std::wstring rightPillText(const RuntimeStats& st) {
  std::wstring t;
  const auto add = [&t](const std::wstring& part) { t += (t.empty() ? L"" : L" · ") + part; };
  if (st.width > 0 && st.height > 0) add(std::to_wstring(st.width) + L"×" + std::to_wstring(st.height));
  if (st.fps > 0) add(std::to_wstring(st.fps) + L" 帧/秒");
  if (st.configuredMbps > 0) add(fmt1(st.configuredMbps) + L" Mbps");
  return t;
}

Rect leftPillRect(const Rect& area, const RuntimeStats& st) {
  const Metrics m = metrics(area);
  float tw = std::ceil(measureText(leftPillText(st), ts(m.pillText, Color::rgb(0x1b2733))).w);
  return {area.x + m.margin, area.y + m.margin, m.pillPad + 7 + 8 + tw + m.pillPad + 2, m.pillH};
}

Rect rightPillRect(const Rect& area, const RuntimeStats& st) {
  const Metrics m = metrics(area);
  float tw = std::ceil(measureText(rightPillText(st), ts(m.pillText, Color::rgb(0x1d4f7c))).w);
  const float w = tw + 2 * m.pillPad + 2;
  return {area.right() - m.margin - w, area.y + m.margin, w, m.pillH};
}

// Top left, in place of the left pill.
Rect panelRect(const Rect& area) {
  const Metrics m = metrics(area);
  const float w = m.compact ? 316.0f : 392.0f, h = m.compact ? 152.0f : 222.0f;
  return {area.x + m.margin, area.y + m.margin, w, h};
}

// Bottom right.
Rect hintRect(const Rect& area, const std::wstring& text) {
  const Metrics m = metrics(area);
  float tw = std::ceil(measureText(text, ts(m.hintText, Color::rgb(0x3a4654))).w);
  float w = tw + 2 * m.hintPad + 2;
  return {area.right() - m.margin - w, area.bottom() - m.margin - m.hintH, w, m.hintH};
}

// top-left: dot + "<电脑> · 已连接"
void drawLeftPill(Canvas& c, const Rect& area, const Rect& r, const RuntimeStats& st) {
  const Metrics m = metrics(area);
  TextStyle s = ts(m.pillText, Color::rgb(0x1b2733));
  overlaySurface(c, r, r.h * 0.5f - 1, 0.90f, 4, 14, 0.10f);
  c.fillEllipse({r.x + 1 + m.pillPad + 3.5f, r.cy()}, 3.5f, 3.5f, theme::dotGreen);
  c.text(leftPillText(st), Rect{r.x + 1 + m.pillPad + 7 + 8, r.y, r.w - (2 * m.pillPad + 7 + 8 + 2) + 4, r.h}, s);
}

// top-right: resolution · fps · bitrate
void drawRightPill(Canvas& c, const Rect& area, const Rect& r, const RuntimeStats& st) {
  const Metrics m = metrics(area);
  TextStyle s = ts(m.pillText, Color::rgb(0x1d4f7c));
  overlaySurface(c, r, 8, 0.90f, 4, 14, 0.10f);
  c.text(rightPillText(st), Rect{r.x + 1 + m.pillPad, r.y, r.w - 2 * m.pillPad + 2, r.h}, s);
}

void drawHint(Canvas& c, const Rect& area, const Rect& r, const std::wstring& t) {
  const Metrics m = metrics(area);
  TextStyle s = ts(m.hintText, Color::rgb(0x3a4654));
  softShadow(c, r, 8, 4, 14, Color::rgb(0x1f324a, 0.08f));
  c.fillRRect(r, 8, Color::rgb(0xffffff, 0.86f));
  c.strokeRRect(r, 8, theme::accent.withAlpha(0.16f));
  c.text(t, Rect{r.x + 1 + m.hintPad, r.y, r.w - 2 * m.hintPad + 2, r.h}, s);
}

void drawDebugPanel(Canvas& c, const Rect& area, const Rect& panel, const RuntimeStats& st);

// Draws `draw` into a bitmap just large enough for `element` and its shadow (`margin`).
template <class F>
void renderElement(std::vector<OverlayImage>& out, const Rect& area, const Rect& element, float margin, float scale,
                   F draw) {
  Factories& factories = Factories::get();
  if (!factories.valid() || !factories.wic()) return;
  // Whole physical pixels, inside the video area.
  const float left = std::floor(std::max(area.x, element.x - margin) * scale);
  const float top = std::floor(std::max(area.y, element.y - margin) * scale);
  const float right = std::ceil(std::min(area.right(), element.right() + margin) * scale);
  const float bottom = std::ceil(std::min(area.bottom(), element.bottom() + margin) * scale);
  if (right <= left || bottom <= top) return;
  OverlayImage image;
  image.x = static_cast<int>(left);
  image.y = static_cast<int>(top);
  image.width = static_cast<int>(right - left);
  image.height = static_cast<int>(bottom - top);

  ComPtr<IWICBitmap> bitmap;
  if (FAILED(factories.wic()->CreateBitmap(static_cast<UINT>(image.width), static_cast<UINT>(image.height),
                                           GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap)))
    return;
  const auto props = D2D1::RenderTargetProperties(
      D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
      96.0f * scale, 96.0f * scale);
  ComPtr<ID2D1RenderTarget> target;
  if (FAILED(factories.d2d()->CreateWicBitmapRenderTarget(bitmap.Get(), props, &target))) return;
  target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  target->BeginDraw();
  target->Clear(D2D1::ColorF(0, 0.0f));
  target->SetTransform(D2D1::Matrix3x2F::Translation(-left / scale, -top / scale));
  {
    Canvas c(target.Get());
    draw(c);
  }
  if (FAILED(target->EndDraw())) return;
  image.pixels.resize(static_cast<std::size_t>(image.width) * image.height * 4);
  if (FAILED(bitmap->CopyPixels(nullptr, static_cast<UINT>(image.width) * 4, static_cast<UINT>(image.pixels.size()),
                                image.pixels.data())))
    return;
  out.push_back(std::move(image));
}

}  // namespace

RuntimeView::RuntimeView(DisplayServices& svc) : svc_(svc) {}

void RuntimeView::onEnter(bool live) {
  live_ = live;
  hintVisible_ = true;
  hintDeadline_ = GetTickCount64() + 5000;
}

void RuntimeView::onTick() {
  if (live_ && hintVisible_ && GetTickCount64() >= hintDeadline_) hintVisible_ = false;
}

std::wstring RuntimeView::hintText() const {
  return std::wstring(windowed_ ? L"按 Esc 返回主界面" : L"按 Esc 退出全屏") + L" · 按 F1 显示/隐藏调试信息";
}

void RuntimeView::paintSelf(Canvas& c) {
  if (svc_.vm->live()) {
    c.fillRect(bounds, Color::rgb(0x000000));  // the video window lies on top
    return;
  }
  frame_.paint(c, bounds);
  const RuntimeStats st = svc_.vm->runtime();
  const bool debug = svc_.vm->settings().showDebug;
  if (pillsVisible()) {
    if (!debug) drawLeftPill(c, bounds, leftPillRect(bounds, st), st);  // the panel names the computer
    drawRightPill(c, bounds, rightPillRect(bounds, st), st);
  }
  if (debug) drawDebugPanel(c, bounds, panelRect(bounds), st);
  if (hintVisible_) drawHint(c, bounds, hintRect(bounds, hintText()), hintText());
}

std::vector<OverlayImage> RuntimeView::renderOverlays(Size size, float scale) const {
  std::vector<OverlayImage> out;
  const Rect area{0, 0, size.w, size.h};
  const RuntimeStats st = svc_.vm->runtime();
  const bool debug = svc_.vm->settings().showDebug;
  if (pillsVisible()) {
    if (!debug) {
      const Rect l = leftPillRect(area, st);
      renderElement(out, area, l, 24, scale, [&](Canvas& c) { drawLeftPill(c, area, l, st); });
    }
    if (!rightPillText(st).empty()) {
      const Rect r = rightPillRect(area, st);
      renderElement(out, area, r, 24, scale, [&](Canvas& c) { drawRightPill(c, area, r, st); });
    }
  }
  const Rect panel = panelRect(area);
  if (debug) renderElement(out, area, panel, 2, scale, [&](Canvas& c) { drawDebugPanel(c, area, panel, st); });
  if (hintVisible_) {
    const std::wstring text = hintText();
    const Rect h = hintRect(area, text);
    renderElement(out, area, h, 24, scale, [&](Canvas& c) { drawHint(c, area, h, text); });
  }
  return out;
}

namespace {

// Rows of the debug panel, relative to its top, and type sizes.
struct PanelRows {
  float radius, pad, header, big, bigSize, bar, legend, tiles, tileH, tileGap, tilePad, keySize, valueSize, unitSize;
};
constexpr PanelRows kCompactRows{10, 12, 11, 28, 24, 63, 78, 101, 40, 6, 6, 10.5f, 12.5f, 10.5f};
constexpr PanelRows kFullRows{12, 14, 13, 39, 30, 83, 98, 124, 46, 8, 8, 10, 13.5f, 9.5f};

// Legend entry text; a second from 1000 ms on keeps it short.
std::wstring legendText(const wchar_t* name, bool known, float ms) {
  std::wstring value = L"—";
  if (known) value = ms < 999.5f ? std::to_wstring(static_cast<int>(std::lround(static_cast<double>(ms)))) + L" ms"
                                 : fmt1(ms / 1000.0f) + L" s";
  return std::wstring(name) + L" " + value;
}

void drawDebugPanel(Canvas& c, const Rect& area, const Rect& panel, const RuntimeStats& st) {
  const bool compact = metrics(area).compact;
  const PanelRows& p = compact ? kCompactRows : kFullRows;
  // Half transparent, no shadow: the picture stays visible behind it. Text is dark enough for any picture.
  const Color heading = Color::rgb(0x0a4f8c), label = Color::rgb(0x2b333d), value = Color::rgb(0x0d1116);
  const Color good = Color::rgb(0x0a5c0a), warn = Color::rgb(0x7a4300), bad = Color::rgb(0x9b0f18);
  c.fillRRect(panel, p.radius, Color::rgb(0xffffff, 0.68f));
  c.strokeRRect(panel, p.radius, theme::accent.withAlpha(0.28f));
  const float x = panel.x + 1 + p.pad;
  const float w = panel.w - 2 - 2 * p.pad;
  const float right = x + w;

  // header
  TextStyle hs = ts(11, label);
  hs.h = HAlign::Right;
  const wchar_t* close = L"按 F1 隐藏";
  const float closeW = std::ceil(measureText(close, hs).w);
  TextStyle title = ts(11.5f, heading, true);
  title.ellipsis = true;
  c.text(st.hostName.empty() ? std::wstring(L"调试信息") : L"调试信息 · " + st.hostName,
         Rect{x, panel.y + p.header, w - closeW - 10, 15}, title);
  c.text(close, Rect{right - closeW - 2, panel.y + p.header + 1, closeW + 2, 15}, hs);

  // big latency number, baseline aligned with its caption and the health text
  {
    TextStyle big = ts(p.bigSize, value, true, true);
    wchar_t num[16] = L"—";
    if (st.latencyKnown)
      std::swprintf(num, 16, L"%d", static_cast<int>(std::lround(static_cast<double>(st.latencyMs))));
    TextMetrics m = measureTextEx(num, big);
    float baseline = panel.y + p.big + m.baseline - 1;
    c.runs({{num, big, 0}, {L"ms 画面延迟", ts(12, label), 8}}, x, baseline);
    if (!st.healthText.empty()) {
      const bool fine = st.healthText == L"连接良好";
      std::vector<Run> hr{{st.healthText, ts(11.5f, fine ? good : warn, true), 0}};
      float hw = runsWidth(hr);
      c.runs(hr, right - hw, baseline);
      c.fillEllipse({right - hw - 6 - 3.5f, baseline - 4.5f}, 3.5f, 3.5f, fine ? theme::dotGreen : theme::warn);
    }
  }

  // 3-segment bar
  {
    Rect bar{x, panel.y + p.bar, w, 6};
    c.fillRRect(bar, 3, Color::rgb(0x000000, 0.12f));
    const float parts[3] = {st.pcKnown ? st.pcMs : 0, st.netKnown ? st.netMs : 0, st.displayKnown ? st.displayMs : 0};
    const bool known[3] = {st.pcKnown, st.netKnown, st.displayKnown};
    float total = std::max(1.0f, parts[0] + parts[1] + parts[2]);
    c.pushClipRRect(bar, 3);
    float sx = bar.x;
    const Color cols[3] = {Color::rgb(0x0f6cbd), Color::rgb(0xd98a00), Color::rgb(0x2fa84f)};
    for (int i = 0; i < 3; ++i) {
      float pw = bar.w * parts[i] / total;
      c.fillRect(Rect{sx, bar.y, pw, bar.h}, cols[i]);
      sx += pw;
    }
    c.popClip();

    // legend: tightened when long values would not fit the panel
    const wchar_t* names[3] = {L"电脑处理", L"网络传输", L"屏幕显示"};
    std::wstring texts[3];
    for (int i = 0; i < 3; ++i) texts[i] = legendText(names[i], known[i], parts[i]);
    const float square = compact ? 4.0f : 5.0f;  // gap between colour square and text
    float size = 11.0f, gap = compact ? 9.0f : 14.0f;
    float used = 3 * (7 + square) + 2 * gap;
    for (const auto& t : texts) used += measureText(t, ts(size, label)).w;
    if (used > w) {
      size = 10.5f;
      gap = 6.0f;
    }
    float lx = x;
    float baseY = panel.y + p.legend + 11.5f;
    for (int i = 0; i < 3; ++i) {
      c.fillRRect(Rect{lx, baseY - 7, 7, 7}, 2, cols[i]);
      std::vector<Run> rr{{texts[i], ts(size, label), 0}};
      c.runs(rr, lx + 7 + square, baseY);
      lx += 7 + square + runsWidth(rr) + gap;
    }
  }

  // 4 tiles
  {
    struct Tile {
      const wchar_t* k;
      std::wstring v;
      const wchar_t* unit;
      Color vc;
    };
    // No decimals from 100 on: the tiles are narrow.
    const auto tile = [label](const wchar_t* k, bool known, float v, const wchar_t* unit, Color color) {
      if (!known) return Tile{k, L"—", L"", label};
      return Tile{k, v < 99.95f ? fmt1(v) : std::to_wstring(std::lround(v)), unit, color};
    };
    const Tile tiles[4] = {tile(L"网络波动", st.jitterKnown, st.jitterMs, L"ms", value),
                           tile(L"网速", st.mbpsKnown, st.mbps, L"Mbps", value),
                           tile(L"帧率", st.fpsKnown, st.actualFps, L"帧/秒", value),
                           tile(L"画面丢失", st.lossKnown, st.lossPct, L"%", st.lossPct < 1.0f ? good : bad)};
    float tw = (w - 3 * p.tileGap) / 4.0f;
    float ty = panel.y + p.tiles;
    for (int i = 0; i < 4; ++i) {
      Rect r{x + static_cast<float>(i) * (tw + p.tileGap), ty, tw, p.tileH};
      c.fillRRect(r, 7, Color::rgb(0xffffff, 0.35f));
      c.strokeRRect(r, 7, Color::rgb(0x000000, 0.10f));
      c.text(tiles[i].k, Rect{r.x + p.tilePad + 1, r.y + (compact ? 4.0f : 7.0f), r.w - p.tilePad - 3, 14},
             ts(p.keySize, label));
      TextStyle vs = ts(p.valueSize, tiles[i].vc, true, true);
      TextMetrics m = measureTextEx(tiles[i].v, vs);
      c.runs({{tiles[i].v, vs, 0}, {tiles[i].unit, ts(p.unitSize, label, false, true), 2}}, r.x + p.tilePad + 1,
             r.y + (compact ? 20.0f : 23.0f) + m.baseline);
    }
  }

  // latency sparkline (viewBox 360x30 stretched to the panel width); the compact panel has none
  if (!compact) {
    const auto& h = st.latencyHistory;
    if (h.size() >= 2) {
      float sy = panel.y + 179;
      std::vector<Point> pts;
      float dx = w / static_cast<float>(h.size() - 1);
      for (size_t i = 0; i < h.size(); ++i) {
        float y = 18.0f - (h[i] - st.historyCenter) * 0.5f;
        y = std::clamp(y, 1.0f, 29.0f);
        pts.push_back({x + dx * static_cast<float>(i), sy + y});
      }
      c.polyline(pts, theme::accent, 1.5f);
    }
  }
}

}  // namespace

}  // namespace ed::display
