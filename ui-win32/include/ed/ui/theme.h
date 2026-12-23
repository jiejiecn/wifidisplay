// SPDX-License-Identifier: GPL-3.0-only
// Design tokens mirroring the :root variables of docs/mockups/style-c-fluent-light-v3.html
// (the colours are those of v2; the compact metrics come from the v3 block).
// All sizes are logical px at 96 DPI.
#pragma once
#include "ed/ui/geometry.h"

namespace ed::ui::theme {

inline constexpr Color page = Color::rgb(0xe9edf2);
inline constexpr Color win = Color::rgb(0xf7f8fa);
inline constexpr Color win2 = Color::rgb(0xeef1f5);
inline constexpr Color surface = Color::rgb(0xffffff);
inline constexpr Color surface2 = Color::rgb(0xf3f5f8);
inline constexpr Color surface3 = Color::rgb(0xf7f9fb);
inline constexpr Color border = Color::rgb(0x000000, 0.075f);
inline constexpr Color border2 = Color::rgb(0x000000, 0.14f);
inline constexpr Color text = Color::rgb(0x16191d);
inline constexpr Color textStrong = Color::rgb(0x14181d);
inline constexpr Color muted = Color::rgb(0x5c6470);
inline constexpr Color dim = Color::rgb(0x8a929e);
inline constexpr Color accent = Color::rgb(0x0f6cbd);
inline constexpr Color accent2 = Color::rgb(0x115ea3);
inline constexpr Color accentSoft = Color::rgb(0xe8f2fb);
inline constexpr Color accentLine = Color::rgb(0x0f6cbd, 0.25f);
inline constexpr Color ok = Color::rgb(0x0f7b0f);
inline constexpr Color okSoft = Color::rgb(0xe7f4e7);
inline constexpr Color okLine = Color::rgb(0x0f7b0f, 0.2f);
inline constexpr Color dotGreen = Color::rgb(0x2fa84f);
inline constexpr Color warn = Color::rgb(0x9d5d00);
inline constexpr Color danger = Color::rgb(0xc42b1c);
inline constexpr Color purple = Color::rgb(0x7b61d6);
inline constexpr Color purpleSoft = Color::rgb(0xf0ecfb);
inline constexpr Color purpleText = Color::rgb(0x6a4fc8);
inline constexpr Color white = Color::rgb(0xffffff);

// Metrics
inline constexpr float titleBarHeight = 36.0f;
inline constexpr float titleButtonWidth = 46.0f;
inline constexpr float cardRadius = 10.0f;
inline constexpr float controlRadius = 6.0f;

}  // namespace ed::ui::theme
