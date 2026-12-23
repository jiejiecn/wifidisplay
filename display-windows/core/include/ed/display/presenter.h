// SPDX-License-Identifier: GPL-3.0-only
// D3D11 presentation of decoded NV12 pictures into a window, with a local overlay (debug OSD).
//
// Threading: every method is thread-safe. present()/clear()/snapshot() belong on the decode/present
// thread; setOverlay() and invalidate() are meant for the UI thread and never wait for the GPU.
// An internal thread repaints when the overlay or the window size changes and no frame arrives.
// The window's thread must keep pumping messages and must not block waiting for the presentation
// thread while a call is in progress. Destroy the presenter before the window.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "ed/display/decoder.h"

namespace ed::display {

// Premultiplied BGRA, drawn at 1:1 pixels with its top-left corner at (x, y) of the client area.
struct OverlayBitmap {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  int stride = 0;  // bytes per row; 0 = width * 4
  const std::uint8_t* pixels = nullptr;
};

enum class PresentStatus {
  Ok,
  Occluded,    // presented, but the window is not visible
  Skipped,     // nothing to draw into (minimised or empty window)
  DeviceLost,  // device dropped; it is rebuilt on the next call
  Failed,
};

struct PresentResult {
  PresentStatus status = PresentStatus::Failed;
  std::uint64_t presentedUs = 0;  // QPC microseconds when Present returned (Ok/Occluded)
};

struct Snapshot {
  int width = 0;
  int height = 0;
  std::vector<std::uint8_t> bgra;  // width * 4 bytes per row
};

struct IPresenter {
  virtual ~IPresenter() = default;

  virtual bool attach(HWND window) = 0;
  // Scales to the client area keeping the aspect ratio, with black bars.
  virtual PresentResult present(const DecodedFrame& frame) = 0;
  // Copies the bitmap; nullptr removes the overlay.
  virtual void setOverlay(const OverlayBitmap* overlay) = 0;
  // Several separate bitmaps (small boxes instead of one large one), drawn in order. Replaces whatever
  // setOverlay / setOverlays set before; count 0 removes them all.
  virtual void setOverlays(const OverlayBitmap* overlays, std::size_t count) = 0;
  // Forgets the last picture and shows black (end of session). The overlay stays.
  virtual PresentResult clear() = 0;
  // Vertical sync; on by default. Callable from any thread, never waits, applies to the next present.
  virtual void setVsync(bool on) = 0;
  // Asks for a repaint of the last picture, e.g. from WM_PAINT.
  virtual void invalidate() = 0;
  // Renders what would be on screen into memory; width/height 0 = the client size.
  virtual bool snapshot(int width, int height, Snapshot& out) = 0;
};

std::unique_ptr<IPresenter> createPresenter();

}  // namespace ed::display
