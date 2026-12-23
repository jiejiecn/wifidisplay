// SPDX-License-Identifier: GPL-3.0-only
// Where a virtual screen goes; pure functions.
#pragma once

#include <windows.h>

#include <optional>
#include <vector>

namespace ed::host {

bool overlaps(const RECT& a, const RECT& b);
// They share a piece of an edge (a corner is not enough).
bool touches(const RECT& a, const RECT& b);
// Overlaps none of `others` and touches at least one of them (Windows allows no gaps).
bool fits(const RECT& r, const std::vector<RECT>& others);

// The place of a new width x height screen among `others`: `remembered` if it still fits there, else right
// of the rightmost monitor, top aligned with the primary (or with that monitor, when they would not touch).
RECT placeScreen(const std::vector<RECT>& others, int width, int height, std::optional<POINT> remembered);

} // namespace ed::host
