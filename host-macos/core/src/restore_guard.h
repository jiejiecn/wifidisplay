// SPDX-License-Identifier: GPL-3.0-only
// What the physical displays looked like before an own change, and when to put them back. macOS changes
// their modes when a virtual display arrives, sometimes again seconds later. Pure.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

namespace ed::host::mac {

struct DisplayMode {
    int width = 0, height = 0;            // points
    int pixelWidth = 0, pixelHeight = 0;  // differ on HiDPI
    double hz = 0;                        // 0: unknown (built-in panels)
};

struct PhysicalDisplay {
    std::uint32_t id = 0;
    DisplayMode mode;
    int x = 0, y = 0;             // the main display is the one at 0,0
    std::uint32_t mirrorOf = 0;   // 0: not a mirror of another display
    std::shared_ptr<const void> native;  // the CGDisplayModeRef of `mode`, for restoring
};

bool sameState(const PhysicalDisplay& a, const PhysicalDisplay& b);

struct Restore {
    PhysicalDisplay wanted;
    bool origin = false;  // the position may be forced too
};

class RestoreGuard {
public:
    static constexpr std::uint64_t kWindowUs = 5'000'000;
    static constexpr int kMaxRestores = 6;  // then the system wins: no endless tug of war

    // Before an own change. While an earlier window is open its baseline stays: the current state may be
    // one that is still to be undone. Displays that are new since then are added.
    void begin(const std::vector<PhysicalDisplay>& current, std::uint64_t nowUs);
    // After the change (or a restore): the window runs from here.
    void extend(std::uint64_t nowUs);
    bool active(std::uint64_t nowUs) const { return nowUs < untilUs_; }
    // What to restore now. A display that is not there (unplugged) is left alone, and without the display
    // that was the main one no position is forced.
    std::vector<Restore> differing(const std::vector<PhysicalDisplay>& current, std::uint64_t nowUs) const;
    // Counts a restore; false: give up for this window.
    bool allowRestore() { return ++restores_ <= kMaxRestores; }
    const std::vector<PhysicalDisplay>& baseline() const { return baseline_; }

private:
    std::vector<PhysicalDisplay> baseline_;
    std::uint64_t untilUs_ = 0;
    int restores_ = 0;
};

}  // namespace ed::host::mac
