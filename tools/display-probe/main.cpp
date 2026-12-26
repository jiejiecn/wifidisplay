// SPDX-License-Identifier: GPL-3.0-only
// wifidisplay-display-probe: decodes and presents an Annex-B H.264 file through ed_display_core and reports
// latency, held frames and CPU use. With --accept it is a Display without the user interface: it prints
// the pairing code, lets a computer pair and stream, and reports what it receives.
#include <windows.h>

#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "ed/display/decoder.h"
#include "ed/display/presenter.h"
#include "ed/display/session.h"
#include "ed/log/log.h"

using Microsoft::WRL::ComPtr;
using namespace ed::display;

namespace {

struct Options {
  std::wstring in;
  std::string decoder = "auto";
  int gpu = -1;
  double fps = 60;
  int width = 640, height = 360;
  bool hidden = false, overlayTest = false, corrupt = false, resizeTest = false;
  bool vsync = true;
  int dumpFrame = -1;
  std::wstring dumpPath;
  bool accept = false;  // --accept
  std::wstring dataDir;
  int port = 47800;
  int seconds = 60;
};

struct AccessUnit {
  std::size_t begin, end;
  bool keyframe;
};

std::uint64_t nowUs() {
  LARGE_INTEGER f, c;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&c);
  return static_cast<std::uint64_t>(static_cast<double>(c.QuadPart) * 1e6 / static_cast<double>(f.QuadPart));
}

// A new access unit starts at the first AUD/SEI/SPS/PPS or first-slice NAL after a slice.
std::vector<AccessUnit> splitAccessUnits(const std::vector<std::uint8_t>& d) {
  std::vector<AccessUnit> out;
  std::size_t start = 0;
  bool haveSlice = false, key = false;
  for (std::size_t i = 0; i + 3 < d.size(); ++i) {
    if (d[i] != 0 || d[i + 1] != 0 || d[i + 2] != 1) continue;
    const std::size_t code = (i > 0 && d[i - 1] == 0) ? i - 1 : i;
    const int type = d[i + 3] & 0x1F;
    const bool slice = type == 1 || type == 5;
    const bool firstSlice = slice && i + 4 < d.size() && (d[i + 4] & 0x80);
    if (haveSlice && (firstSlice || (type >= 6 && type <= 9))) {
      out.push_back({start, code, key});
      start = code;
      haveSlice = key = false;
    }
    haveSlice |= slice;
    key |= type == 5;
    i += 2;
  }
  if (haveSlice) out.push_back({start, d.size(), key});
  return out;
}

bool savePng(const std::wstring& path, const Snapshot& s) {
  ComPtr<IWICImagingFactory> factory;
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapEncoder> encoder;
  ComPtr<IWICBitmapFrameEncode> frame;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
      FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) ||
      FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
      FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
      FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)))
    return false;
  WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
  const UINT stride = static_cast<UINT>(s.width) * 4;
  return SUCCEEDED(frame->SetSize(static_cast<UINT>(s.width), static_cast<UINT>(s.height))) &&
         SUCCEEDED(frame->SetPixelFormat(&format)) && format == GUID_WICPixelFormat32bppBGRA &&
         SUCCEEDED(frame->WritePixels(static_cast<UINT>(s.height), stride, static_cast<UINT>(s.bgra.size()),
                                      const_cast<BYTE*>(s.bgra.data()))) &&
         SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

double percentile(std::vector<double> v, double p) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  return v[static_cast<std::size_t>(p * static_cast<double>(v.size() - 1) + 0.5)];
}

std::uint64_t processCpuUs() {
  FILETIME created, exited, kernel, user;
  if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0;
  const auto us = [](const FILETIME& t) {
    return ((static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime) / 10;
  };
  return us(kernel) + us(user);
}

// Half-transparent red square with an opaque green corner block, at (16, 16).
void testOverlay(IPresenter& presenter) {
  std::vector<std::uint8_t> px(128 * 64 * 4);
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 128; ++x) {
      std::uint8_t* p = &px[static_cast<std::size_t>(y * 128 + x) * 4];
      const bool corner = x < 16 && y < 16;
      p[0] = 0;
      p[1] = corner ? 255 : 0;
      p[2] = corner ? 0 : 128;
      p[3] = corner ? 255 : 128;
    }
  const OverlayBitmap bitmap{16, 16, 128, 64, 0, px.data()};
  presenter.setOverlay(&bitmap);
}

// Compares the scene with and without the overlay and checks premultiplied blending.
bool checkOverlay(IPresenter& presenter, int width, int height) {
  Snapshot plain, with;
  presenter.setOverlay(nullptr);
  if (!presenter.snapshot(width, height, plain)) return false;
  testOverlay(presenter);
  if (!presenter.snapshot(width, height, with)) return false;
  int bad = 0;
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const std::size_t i = (static_cast<std::size_t>(y) * width + x) * 4;
      const bool inside = x >= 16 && x < 144 && y >= 16 && y < 80;
      const bool corner = inside && x < 32 && y < 32;
      for (int c = 0; c < 3; ++c) {
        int want = plain.bgra[i + c];
        if (corner)
          want = c == 1 ? 255 : 0;
        else if (inside)
          want = (c == 2 ? 128 : 0) + want * 127 / 255;
        if (std::abs(want - with.bgra[i + c]) > 1) ++bad;
      }
    }
  std::printf("overlay blend check: %d wrong channel values -> %s\n", bad, bad ? "FAIL" : "ok");
  return bad == 0;
}

// Colour on screen at a client position of the window.
COLORREF screenPixel(HWND window, int x, int y) {
  POINT p{x, y};
  ClientToScreen(window, &p);
  const HDC screen = GetDC(nullptr);
  const COLORREF colour = GetPixel(screen, p.x, p.y);
  ReleaseDC(nullptr, screen);
  return colour;
}

int run(const Options& o, HWND window) {
  std::ifstream file(o.in.c_str(), std::ios::binary);
  std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  const auto units = splitAccessUnits(data);
  if (units.empty()) {
    std::printf("no access units in input\n");
    return 2;
  }

  const auto adapters = enumerateAdapters();
  for (std::size_t i = 0; i < adapters.size(); ++i) std::printf("gpu %zu: %ls\n", i, adapters[i].name.c_str());

  auto decoder = createDecoder();
  auto presenter = createPresenter();
  if (!presenter->attach(window)) return 2;
  presenter->setVsync(o.vsync);
  DecodeConfig config;
  config.decoder = ed::codec::decoderKindFromId(o.decoder);
  if (o.gpu >= 0 && o.gpu < static_cast<int>(adapters.size())) config.gpu = adapters[o.gpu].luid;
  std::string error;
  if (!decoder->configure(config, &error)) {
    std::printf("configure failed: %s\n", error.c_str());
    return 2;
  }
  if (o.overlayTest) testOverlay(*presenter);

  std::vector<double> toDecoded, toPresented, total;
  std::vector<std::uint64_t> submitted(units.size());
  int in = 0, out = 0, failures = 0, maxHeld = 0, held = 0, presentErrors = 0, occluded = 0, tagErrors = 0;
  std::int64_t lastTag = -1;
  int lastWidth = 0, lastHeight = 0;
  bool dumped = false;
  std::mt19937 rng(1);

  const HANDLE timer = CreateWaitableTimerW(nullptr, TRUE, nullptr);
  // Let device and pipeline creation settle before counting CPU.
  const std::uint64_t cpu0 = processCpuUs();
  const std::uint64_t start = nowUs();
  for (std::size_t i = 0; i < units.size(); ++i) {
    if (o.fps > 0) {
      const auto due = start + static_cast<std::uint64_t>(static_cast<double>(i) * 1e6 / o.fps);
      const auto now = nowUs();
      if (due > now) {
        LARGE_INTEGER wait;
        wait.QuadPart = -static_cast<LONGLONG>((due - now) * 10);
        if (timer && SetWaitableTimer(timer, &wait, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 1000);
      }
    }
    std::vector<std::uint8_t> au(data.begin() + static_cast<std::ptrdiff_t>(units[i].begin),
                                 data.begin() + static_cast<std::ptrdiff_t>(units[i].end));
    bool damaged = false;
    if (o.corrupt && i % 20 >= 7 && i % 20 <= 9) {
      damaged = true;
      if (i % 20 == 7) {
        au.resize(au.size() / 3 + 1);  // truncated
      } else if (i % 20 == 8) {
        for (std::size_t k = 8; k < au.size(); k += 1 + rng() % 40) au[k] = static_cast<std::uint8_t>(rng());
      } else {
        for (auto& b : au) b = static_cast<std::uint8_t>(rng());  // pure noise, no start code
      }
    }
    if (o.resizeTest && i % 15 == 10) {
      const int step = static_cast<int>(i / 15 % 3);
      SetWindowPos(window, nullptr, 0, 0, 320 + step * 160, 360 - step * 90,
                   SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    }
    submitted[i] = nowUs();
    ++in;
    ++held;
    const bool ok = decoder->decode(au, units[i].keyframe, static_cast<std::int64_t>(i), [&](const DecodedFrame& f) {
      const std::uint64_t decodedUs = nowUs();
      const PresentResult result = presenter->present(f);
      ++out;
      --held;
      if (f.tag <= lastTag || f.tag >= static_cast<std::int64_t>(units.size())) {
        ++tagErrors;
        return;
      }
      lastTag = f.tag;
      if (f.width != lastWidth || f.height != lastHeight) {
        std::printf("picture %dx%d from access unit %lld\n", f.width, f.height, static_cast<long long>(f.tag));
        lastWidth = f.width;
        lastHeight = f.height;
      }
      if (result.status == PresentStatus::Occluded) ++occluded;
      if (result.status != PresentStatus::Ok && result.status != PresentStatus::Occluded) {
        ++presentErrors;
        return;
      }
      const auto sent = submitted[static_cast<std::size_t>(f.tag)];
      toDecoded.push_back(static_cast<double>(decodedUs - sent) / 1000);
      toPresented.push_back(static_cast<double>(result.presentedUs - decodedUs) / 1000);
      total.push_back(static_cast<double>(result.presentedUs - sent) / 1000);
      if (f.tag == o.dumpFrame) {
        Snapshot snap;
        dumped = presenter->snapshot(f.width, f.height, snap) && savePng(o.dumpPath, snap);
      }
    });
    if (!ok) {
      ++failures;
      --held;  // the picture is reported lost, not held
      if (!damaged && !o.corrupt) std::printf("decode failed at access unit %zu\n", i);
    }
    held = std::max(held, 0);
    maxHeld = std::max(maxHeld, held);
  }
  const double wall = static_cast<double>(nowUs() - start);
  const double cpu = static_cast<double>(processCpuUs() - cpu0);
  if (timer) CloseHandle(timer);

  SYSTEM_INFO si{};
  GetSystemInfo(&si);
  const auto active = ed::codec::toId(decoder->active());
  std::printf("active decoder: %.*s\n", static_cast<int>(active.size()), active.data());
  std::printf("frames in %d, out %d, decode failures %d, present errors %d, occluded %d, tag errors %d\n", in, out,
              failures, presentErrors, occluded, tagErrors);
  std::printf("submit->decoded   median %.2f ms, p95 %.2f ms\n", percentile(toDecoded, 0.5), percentile(toDecoded, 0.95));
  std::printf("decoded->presented median %.2f ms, p95 %.2f ms\n", percentile(toPresented, 0.5),
              percentile(toPresented, 0.95));
  std::printf("submit->presented  median %.2f ms, p95 %.2f ms\n", percentile(total, 0.5), percentile(total, 0.95));
  std::printf("max frames held in decoder: %d\n", maxHeld);
  std::printf("process CPU: %.2f %% of machine (%lu logical processors)\n",
              100.0 * cpu / (wall * si.dwNumberOfProcessors), si.dwNumberOfProcessors);
  if (o.dumpFrame >= 0) std::printf("dump frame %d: %s\n", o.dumpFrame, dumped ? "written" : "FAILED");

  int code = out > 0 && tagErrors == 0 ? 0 : 1;
  if (o.overlayTest) {
    if (!checkOverlay(*presenter, lastWidth, lastHeight)) code = 1;
    // With no new video the change must still reach the screen (presenter's repaint thread).
    if (!o.hidden) {
      // The window must be on top for the screen read-back; it is still never activated.
      SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
      presenter->setOverlay(nullptr);
      Sleep(300);
      const COLORREF before = screenPixel(window, 20, 20);
      testOverlay(*presenter);
      Sleep(300);
      const COLORREF after = screenPixel(window, 20, 20);
      const bool shown = after == RGB(0, 255, 0) && before != after;
      std::printf("overlay without new video: screen %06lX -> %06lX %s\n", before, after, shown ? "ok" : "FAIL");
      if (!shown) code = 1;
    }
    const auto cleared = presenter->clear();
    Snapshot snap;
    bool black = presenter->snapshot(lastWidth, lastHeight, snap);
    if (black) black = snap.bgra[snap.bgra.size() / 2] == 0 && snap.bgra[snap.bgra.size() / 2 + 2] == 0;
    std::printf("clear to black: status %d, %s\n", static_cast<int>(cleared.status), black ? "ok" : "FAIL");
  }
  return code;
}

// Waits for a computer, printing one JSON line per event to stdout. The code appears only there.
int acceptHost(const Options& o, HWND window) {
  auto presenter = createPresenter();
  if (!presenter->attach(window)) return 2;
  presenter->setVsync(o.vsync);
  SessionConfig config;
  config.port = static_cast<std::uint16_t>(o.port);
  config.dataDir = o.dataDir;
  config.deviceName = "display-probe";
  config.appVersion = "probe";
  SessionCallbacks callbacks;
  callbacks.onPaired = [](const std::string&) { std::printf("{\"event\":\"paired\"}\n"); };
  callbacks.onStarted = [](const std::string&) { std::printf("{\"event\":\"started\"}\n"); };
  callbacks.onEnded = [](EndReason reason, const std::string&) {
    std::printf("{\"event\":\"ended\",\"reason\":%d}\n", static_cast<int>(reason));
  };
  DisplaySession session(*presenter, config, callbacks);
  if (!session.start()) {
    std::printf("cannot listen\n");
    return 2;
  }
  std::printf("{\"event\":\"listening\",\"port\":%u}\n", static_cast<unsigned>(session.port()));
  std::string shown;
  const std::uint64_t end = nowUs() + static_cast<std::uint64_t>(o.seconds) * 1'000'000;
  while (nowUs() < end) {
    const PairingStatus pairing = session.pairing();
    if (!pairing.code.empty() && pairing.code != shown) {
      shown = pairing.code;
      std::printf("{\"event\":\"code\",\"code\":\"%s\"}\n", shown.c_str());
    }
    std::fflush(stdout);
    Sleep(200);
  }
  session.stop();
  const auto frames = session.framesPresentedTotal();
  std::printf("frames presented: %llu\n", static_cast<unsigned long long>(frames));
  return frames > 0 ? 0 : 1;
}

LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
  if (message == WM_CLOSE) return 0;
  return DefWindowProcW(window, message, wp, lp);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  Options o;
  for (int i = 1; i < argc; ++i) {
    const std::wstring a = argv[i];
    const auto next = [&]() -> std::wstring { return i + 1 < argc ? argv[++i] : L""; };
    if (a == L"--in") o.in = next();
    else if (a == L"--decoder") {
      const std::wstring v = next();
      o.decoder.clear();
      for (wchar_t c : v) o.decoder += static_cast<char>(c);
    } else if (a == L"--gpu") o.gpu = _wtoi(next().c_str());
    else if (a == L"--fps") o.fps = _wtof(next().c_str());
    else if (a == L"--window") {
      const std::wstring v = next();
      if (swscanf_s(v.c_str(), L"%dx%d", &o.width, &o.height) != 2) return 2;
    } else if (a == L"--hidden") o.hidden = true;
    else if (a == L"--dump-frame") {
      o.dumpFrame = _wtoi(next().c_str());
      o.dumpPath = next();
    } else if (a == L"--overlay-test") o.overlayTest = true;
    else if (a == L"--corrupt") o.corrupt = true;
    else if (a == L"--resize-test") o.resizeTest = true;
    else if (a == L"--vsync") {
      const std::wstring v = next();
      if (v != L"on" && v != L"off") {
        std::printf("--vsync takes on or off\n");
        return 2;
      }
      o.vsync = v == L"on";
    } else if (a == L"--accept") o.accept = true;
    else if (a == L"--data-dir") o.dataDir = next();
    else if (a == L"--port") o.port = _wtoi(next().c_str());
    else if (a == L"--seconds") o.seconds = _wtoi(next().c_str());
    else {
      std::printf("unknown argument\n");
      return 2;
    }
  }
  if (o.accept ? o.dataDir.empty() : o.in.empty()) {
    std::printf("usage: wifidisplay-display-probe --in file.h264 [--decoder auto|hardware|software] [--gpu N] [--fps F]\n"
                "         [--window WxH] [--hidden] [--dump-frame N out.png] [--overlay-test] [--corrupt] [--resize-test]\n"
                "         [--vsync on|off]\n"
                "       wifidisplay-display-probe --accept --data-dir DIR [--port N] [--seconds N] [--window WxH] [--hidden]\n"
                "         [--vsync on|off]\n");
    return 2;
  }

  // Per-monitor DPI awareness where the system has it, so client pixels are physical pixels.
  if (auto user32 = GetModuleHandleW(L"user32.dll")) {
    using SetFn = BOOL(WINAPI*)(HANDLE);
    auto set = reinterpret_cast<SetFn>(reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
    if (set) set(reinterpret_cast<HANDLE>(static_cast<LONG_PTR>(-4)));
  }
  const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

  WNDCLASSW wc{};
  wc.lpfnWndProc = windowProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"EdDisplayProbe";
  RegisterClassW(&wc);
  // Borderless so that --window is the client size; never takes the focus.
  HWND window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"wifidisplay-display-probe", WS_POPUP, 40,
                                40, o.width, o.height, nullptr, nullptr, wc.hInstance, nullptr);
  if (!window) return 2;
  if (!o.hidden) ShowWindow(window, SW_SHOWNOACTIVATE);

  // The window thread only pumps messages; decoding and presenting run on their own thread.
  int code = 1;
  const DWORD mainThread = GetCurrentThreadId();
  MSG msg{};
  PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
  std::thread worker([&] {
    const HRESULT inner = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    code = o.accept ? acceptHost(o, window) : run(o, window);
    if (SUCCEEDED(inner)) CoUninitialize();
    PostThreadMessageW(mainThread, WM_QUIT, 0, 0);
  });
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
  worker.join();
  DestroyWindow(window);
  if (SUCCEEDED(com)) CoUninitialize();
  return code;
}
