// SPDX-License-Identifier: GPL-3.0-only
#include "placement.h"

#include <algorithm>
#include <cstdlib>

namespace ed::host {

bool overlaps(const RECT& a, const RECT& b) {
    return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
}

bool touches(const RECT& a, const RECT& b) {
    const bool sharesY = a.top < b.bottom && b.top < a.bottom;
    const bool sharesX = a.left < b.right && b.left < a.right;
    return (sharesY && (a.right == b.left || b.right == a.left)) ||
           (sharesX && (a.bottom == b.top || b.bottom == a.top));
}

bool fits(const RECT& r, const std::vector<RECT>& others) {
    if (std::any_of(others.begin(), others.end(), [&r](const RECT& o) { return overlaps(r, o); })) return false;
    return std::any_of(others.begin(), others.end(), [&r](const RECT& o) { return touches(r, o); });
}

RECT placeScreen(const std::vector<RECT>& others, int width, int height, std::optional<POINT> remembered) {
    const auto at = [width, height](LONG x, LONG y) { return RECT{x, y, x + width, y + height}; };
    if (others.empty()) return at(0, 0);
    if (remembered) {
        const RECT r = at(remembered->x, remembered->y);
        if (fits(r, others)) return r;
    }
    const RECT* rightmost = &others.front();
    LONG primaryTop = 0;
    for (const RECT& o : others) {
        // Among equally far right ones, the one nearest the primary's top.
        if (o.right > rightmost->right || (o.right == rightmost->right && std::abs(o.top) < std::abs(rightmost->top)))
            rightmost = &o;
        if (o.left == 0 && o.top == 0) primaryTop = o.top;
    }
    RECT r = at(rightmost->right, primaryTop);
    if (!touches(r, *rightmost)) r = at(rightmost->right, rightmost->top);
    return r;
}

} // namespace ed::host
