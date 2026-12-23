// SPDX-License-Identifier: GPL-3.0-only
// Design tokens of the look both applications share, "星轨": the variables of .app in
// docs/mockups/style-cosmos-v6-display.html and style-cosmos-v7-host.html. All sizes are logical px at 96 DPI.
#pragma once
#include "ed/ui/geometry.h"

namespace ed::ui::theme {

inline constexpr Color surface = Color::rgb(0x0f1a2d);  // dialogs
inline constexpr Color border = Color::rgb(0xb6ceff, 0.125f);  // divider lines
inline constexpr Color border2 = Color::rgb(0xffffff, 0.149f);  // outlines of controls
inline constexpr Color text = Color::rgb(0xf5f9ff);
inline constexpr Color muted = Color::rgb(0xa1acc3);
inline constexpr Color dim = Color::rgb(0x728097);
inline constexpr Color accent = Color::rgb(0x7cffe3);
inline constexpr Color accent2 = Color::rgb(0xa6ffed);
inline constexpr Color warn = Color::rgb(0xffc091);
inline constexpr Color danger = Color::rgb(0xff9c94);
inline constexpr Color white = Color::rgb(0xffffff);

// Window frame and title bar (which has no fill of its own)
inline constexpr Color frame = Color::rgb(0xffffff, 0.12f);
inline constexpr Color captionText = text;
inline constexpr Color captionGlyph = Color::rgb(0xc3cbd9);
inline constexpr Color captionHover = Color::rgb(0xffffff, 0.08f);
inline constexpr Color captionPressed = Color::rgb(0xffffff, 0.14f);
inline constexpr Color closeHover = Color::rgb(0xc42b1c);
inline constexpr Color closePressed = Color::rgb(0xa32316);

// Buttons
inline constexpr Color buttonFill = Color::rgb(0xffffff, 0.043f);
inline constexpr Color buttonHover = Color::rgb(0xffffff, 0.09f);
inline constexpr Color buttonPressed = Color::rgb(0xffffff, 0.14f);
inline constexpr Color buttonText = text;
inline constexpr Color buttonLine = border2;
inline constexpr Color buttonLineHover = Color::rgb(0xffffff, 0.28f);
inline constexpr Color primaryText = Color::rgb(0x06271f);
inline constexpr Color primaryPressed = Color::rgb(0x5fe6cc);
inline constexpr Color ghostText = Color::rgb(0xcfdaeb);
inline constexpr Color ghostHover = Color::rgb(0xffffff, 0.08f);
inline constexpr Color ghostPressed = Color::rgb(0xffffff, 0.14f);
inline constexpr Color dangerFill = buttonFill;
inline constexpr Color dangerHover = Color::rgb(0xff9c94, 0.10f);
inline constexpr Color dangerPressed = Color::rgb(0xff9c94, 0.18f);
inline constexpr Color dangerLine = Color::rgb(0xff9c94, 0.35f);

// Dropdowns, their popup list and text fields
inline constexpr Color fieldFill = Color::rgb(0xffffff, 0.06f);
inline constexpr Color fieldDisabledFill = Color::rgb(0xffffff, 0.025f);
inline constexpr Color fieldText = text;
inline constexpr Color fieldLineHover = Color::rgb(0xffffff, 0.30f);
inline constexpr Color chevron = Color::rgb(0xaab6d1);
inline constexpr Color editFill = Color::rgb(0x1d283b);  // opaque: also behind the native EDIT
inline constexpr Color popupFill = Color::rgb(0x142036);  // opaque
inline constexpr Color popupLine = Color::rgb(0xffffff, 0.21f);
inline constexpr Color popupHover = Color::rgb(0xffffff, 0.08f);
inline constexpr Color popupSelectedText = accent;
inline constexpr Color popupShadow = Color::rgb(0x020719, 0.55f);

// Toggle
inline constexpr Color toggleOn = accent;
inline constexpr Color toggleOnHover = accent2;
inline constexpr Color toggleOff = Color::rgb(0xffffff, 0.12f);
inline constexpr Color toggleOffHover = Color::rgb(0xffffff, 0.18f);
inline constexpr Color toggleOffLine = Color::rgb(0xffffff, 0.20f);
inline constexpr Color toggleKnobOn = primaryText;
inline constexpr Color toggleKnobOff = Color::rgb(0xaab6d1);
inline constexpr Color toggleDisabledOff = Color::rgb(0xffffff, 0.06f);
inline constexpr Color toggleDisabledKnob = Color::rgb(0x5a6478);

// Progress ring
inline constexpr Color ringTrack = Color::rgb(0xffffff, 0.14f);

// Metrics
inline constexpr float titleBarHeight = 56.0f;
inline constexpr float captionButtonHeight = 40.0f;
inline constexpr float captionIconLeft = 23.0f;  // left, top: inside the window border
inline constexpr float captionIconTop = 15.0f;
inline constexpr float captionIconSize = 24.0f;
inline constexpr float captionTextLeft = 57.0f;
inline constexpr float captionTextSize = 15.0f;
inline constexpr float titleButtonWidth = 46.0f;
inline constexpr float controlRadius = 9.0f;
inline constexpr float buttonRadius = 100.0f;  // pills: never more than half the height

}  // namespace ed::ui::theme
