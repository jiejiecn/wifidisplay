// SPDX-License-Identifier: GPL-3.0-only
#include "restore_guard.h"

#include <algorithm>
#include <cmath>

namespace ed::host::mac {

namespace {
const PhysicalDisplay* byId(const std::vector<PhysicalDisplay>& list, std::uint32_t id) {
    const auto it = std::find_if(list.begin(), list.end(), [id](const PhysicalDisplay& d) { return d.id == id; });
    return it == list.end() ? nullptr : &*it;
}
}  // namespace

bool sameState(const PhysicalDisplay& a, const PhysicalDisplay& b) {
    if (a.mirrorOf != b.mirrorOf) return false;
    const DisplayMode &m = a.mode, &n = b.mode;
    if (m.width != n.width || m.height != n.height || m.pixelWidth != n.pixelWidth ||
        m.pixelHeight != n.pixelHeight || std::abs(m.hz - n.hz) > 0.5)
        return false;
    // A mirror has its master's position.
    return a.mirrorOf != 0 || (a.x == b.x && a.y == b.y);
}

void RestoreGuard::begin(const std::vector<PhysicalDisplay>& current, std::uint64_t nowUs) {
    if (!active(nowUs)) {
        baseline_ = current;
        restores_ = 0;
    } else {
        for (const PhysicalDisplay& d : current)
            if (!byId(baseline_, d.id)) baseline_.push_back(d);
    }
    extend(nowUs);
}

void RestoreGuard::extend(std::uint64_t nowUs) { untilUs_ = nowUs + kWindowUs; }

std::vector<Restore> RestoreGuard::differing(const std::vector<PhysicalDisplay>& current, std::uint64_t nowUs) const {
    std::vector<Restore> result;
    if (!active(nowUs)) return result;
    bool mainThere = false;
    for (const PhysicalDisplay& d : baseline_)
        mainThere |= d.x == 0 && d.y == 0 && d.mirrorOf == 0 && byId(current, d.id);
    for (const PhysicalDisplay& wanted : baseline_) {
        const PhysicalDisplay* now = byId(current, wanted.id);
        if (!now) continue;
        PhysicalDisplay target = wanted;
        if (!mainThere) {
            target.x = now->x;
            target.y = now->y;
        }
        // A mirror of a display that is gone cannot be restored.
        if (target.mirrorOf && !byId(current, target.mirrorOf)) continue;
        if (!sameState(target, *now)) result.push_back({target, mainThere});
    }
    return result;
}

}  // namespace ed::host::mac
