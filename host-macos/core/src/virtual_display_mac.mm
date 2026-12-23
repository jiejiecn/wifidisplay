// SPDX-License-Identifier: GPL-3.0-only
// Virtual screens through the private CoreGraphics class CGVirtualDisplay (ADR-008), the only place in the
// project that uses it. The classes are looked up at run time: a system without them has no slots.
//
// macOS changes the modes of the physical displays when a virtual one arrives. Every own change is therefore
// guarded: for 5 s afterwards a thread compares the physical displays with their state before it and
// restores them. Restores last until logout (kCGConfigureForSession), nothing is written permanently.
//
// The process's picture of the displays is only brought up to date by NSApplication and a running main run
// loop (measured; without them a second screen "never appears" after the first configuration). Calls made on
// the main thread run that loop while they wait; calls from other threads rely on the application's.
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

#include "ed/host/clock.h"
#include "ed/host/mac_permissions.h"
#include "ed/host/virtual_display.h"
#include "ed/log/log.h"
#include "placement.h"
#include "restore_guard.h"

@interface CGVirtualDisplayMode : NSObject
- (instancetype)initWithWidth:(uint32_t)width height:(uint32_t)height refreshRate:(double)refreshRate;
@end

@interface CGVirtualDisplaySettings : NSObject
@property(nonatomic) uint32_t hiDPI;
@property(nonatomic, retain) NSArray* modes;
@end

@interface CGVirtualDisplayDescriptor : NSObject
@property(nonatomic) uint32_t vendorID, productID, serialNum, maxPixelsWide, maxPixelsHigh;
@property(nonatomic, copy) NSString* name;
@property(nonatomic) CGSize sizeInMillimeters;
@property(nonatomic, retain) dispatch_queue_t queue;
@property(nonatomic, copy) void (^terminationHandler)(id, id);
@end

@interface CGVirtualDisplay : NSObject
- (instancetype)initWithDescriptor:(CGVirtualDisplayDescriptor*)descriptor;
- (BOOL)applySettings:(CGVirtualDisplaySettings*)settings;
@property(nonatomic, readonly) uint32_t displayID;
@end

namespace ed::host {
namespace {

constexpr int kSlots = 2;
constexpr int kEndingMs = 2000;
// Fixed per slot, so that macOS remembers its arrangement of them.
constexpr std::uint32_t kVendor = 0x4544;  // "ED"
constexpr std::uint32_t kProduct = 0x5343;
constexpr std::uint32_t kMaxWidth = 3840, kMaxHeight = 2160;

std::atomic<bool> gEnding{false};  // endVirtualDisplayWaits()
std::atomic<int> gChanging{0};     // changes of the desktop in progress, on any thread
struct Changing {
    Changing() { ++gChanging; }
    ~Changing() { --gChanging; }
};

struct Classes {
    Class descriptor = NSClassFromString(@"CGVirtualDisplayDescriptor");
    Class display = NSClassFromString(@"CGVirtualDisplay");
    Class settings = NSClassFromString(@"CGVirtualDisplaySettings");
    Class mode = NSClassFromString(@"CGVirtualDisplayMode");
    bool ok() const { return descriptor && display && settings && mode; }
};

const Classes& classes() {
    static const Classes found;
    return found;
}

bool fail(std::string* err, std::string text) {
    if (err) *err = std::move(text);
    return false;
}

std::vector<CGDirectDisplayID> onlineDisplays() {
    CGDirectDisplayID ids[32];
    std::uint32_t count = 0;
    if (CGGetOnlineDisplayList(32, ids, &count) != kCGErrorSuccess) return {};
    return {ids, ids + count};
}

bool isOnline(CGDirectDisplayID id) {
    const auto all = onlineDisplays();
    return std::find(all.begin(), all.end(), id) != all.end();
}

// In the desktop: until it is, a new display reports 1x1.
bool inDesktop(CGDirectDisplayID id) { return isOnline(id) && CGDisplayBounds(id).size.width > 1; }

std::shared_ptr<const void> own(CGDisplayModeRef mode) {
    return {mode, [](const void* m) { CGDisplayModeRelease(static_cast<CGDisplayModeRef>(const_cast<void*>(m))); }};
}

mac::DisplayMode modeOf(CGDisplayModeRef m) {
    return {static_cast<int>(CGDisplayModeGetWidth(m)), static_cast<int>(CGDisplayModeGetHeight(m)),
            static_cast<int>(CGDisplayModeGetPixelWidth(m)), static_cast<int>(CGDisplayModeGetPixelHeight(m)),
            CGDisplayModeGetRefreshRate(m)};
}

std::vector<mac::PhysicalDisplay> physicalDisplays() {
    std::vector<mac::PhysicalDisplay> result;
    for (const CGDirectDisplayID id : onlineDisplays()) {
        if (CGDisplayVendorNumber(id) == kVendor) continue;
        CGDisplayModeRef mode = CGDisplayCopyDisplayMode(id);
        if (!mode) continue;
        mac::PhysicalDisplay d;
        d.id = id;
        d.mode = modeOf(mode);
        d.native = own(mode);
        const CGRect bounds = CGDisplayBounds(id);
        d.x = static_cast<int>(bounds.origin.x);
        d.y = static_cast<int>(bounds.origin.y);
        d.mirrorOf = CGDisplayMirrorsDisplay(id);
        result.push_back(std::move(d));
    }
    return result;
}

// The mode of the display with this size and rate; the caller releases it.
CGDisplayModeRef findMode(CGDirectDisplayID id, int width, int height, double hz) {
    NSDictionary* options = @{(__bridge NSString*)kCGDisplayShowDuplicateLowResolutionModes : @YES};
    CFArrayRef modes = CGDisplayCopyAllDisplayModes(id, (__bridge CFDictionaryRef)options);
    if (!modes) return nullptr;
    CGDisplayModeRef found = nullptr;
    for (CFIndex i = 0; i < CFArrayGetCount(modes) && !found; ++i) {
        auto mode = static_cast<CGDisplayModeRef>(const_cast<void*>(CFArrayGetValueAtIndex(modes, i)));
        if (static_cast<int>(CGDisplayModeGetWidth(mode)) == width &&
            static_cast<int>(CGDisplayModeGetHeight(mode)) == height &&
            static_cast<int>(CGDisplayModeGetPixelWidth(mode)) == width &&
            std::abs(CGDisplayModeGetRefreshRate(mode) - hz) < 0.5)
            found = CGDisplayModeRetain(mode);
    }
    CFRelease(modes);
    return found;
}

// Where and how an own screen is to be.
struct Placement {
    CGDirectDisplayID id = 0;
    int width = 0, height = 0, hz = 0;
    POINT origin{};
};

// One configuration transaction for the physical displays to restore and the own screens.
bool configure(const std::vector<mac::Restore>& restores, const std::vector<Placement>& screens, std::string* err) {
    if (restores.empty() && screens.empty()) return true;
    CGDisplayConfigRef config = nullptr;
    if (CGBeginDisplayConfiguration(&config) != kCGErrorSuccess) return fail(err, "CGBeginDisplayConfiguration failed");
    for (const mac::Restore& r : restores) {
        const auto& d = r.wanted;
        CGConfigureDisplayMirrorOfDisplay(config, d.id, d.mirrorOf);
        CGConfigureDisplayWithDisplayMode(
            config, d.id, static_cast<CGDisplayModeRef>(const_cast<void*>(d.native.get())), nullptr);
        if (r.origin && !d.mirrorOf) CGConfigureDisplayOrigin(config, d.id, d.x, d.y);
    }
    std::vector<CGDisplayModeRef> modes;
    for (const Placement& screen : screens) {
        CGConfigureDisplayMirrorOfDisplay(config, screen.id, kCGNullDirectDisplay);
        if (CGDisplayModeRef mode = findMode(screen.id, screen.width, screen.height, screen.hz)) {
            CGConfigureDisplayWithDisplayMode(config, screen.id, mode, nullptr);
            modes.push_back(mode);
        }
        CGConfigureDisplayOrigin(config, screen.id, screen.origin.x, screen.origin.y);
    }
    const CGError result = CGCompleteDisplayConfiguration(config, kCGConfigureForSession);
    for (CGDisplayModeRef mode : modes) CGDisplayModeRelease(mode);
    if (result != kCGErrorSuccess)
        return fail(err, "CGCompleteDisplayConfiguration failed (" + std::to_string(result) + ")");
    return true;
}

void sleepMs(int ms) {
    if (NSThread.isMainThread)
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, ms / 1000.0, false);
    else
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

template <class Predicate>
bool poll(int timeoutMs, Predicate done) {
    const std::uint64_t deadline = qpcNowUs() + static_cast<std::uint64_t>(timeoutMs) * 1000;
    while (!done()) {
        if (qpcNowUs() >= deadline) return false;
        sleepMs(10);
    }
    return true;
}

// poll() for a display to change: given up when the program ends.
template <class Predicate>
bool waitFor(int timeoutMs, Predicate done) {
    return poll(timeoutMs, [&] { return gEnding || done(); }) && !gEnding;
}

// Locks; the main thread keeps its run loop going while it waits, as whoever holds the lock may depend on it.
std::unique_lock<std::mutex> lockPumping(std::mutex& mutex) {
    std::unique_lock lock(mutex, std::try_to_lock);
    while (!lock.owns_lock() && NSThread.isMainThread) {
        sleepMs(5);
        (void)lock.try_lock();
    }
    if (!lock.owns_lock()) lock.lock();
    return lock;
}

RECT rectOfBounds(CGRect b) {
    const auto left = static_cast<LONG>(b.origin.x), top = static_cast<LONG>(b.origin.y);
    return {left, top, left + static_cast<LONG>(b.size.width), top + static_cast<LONG>(b.size.height)};
}

class CgVirtualBackend final : public IVirtualDisplayBackend {
public:
    explicit CgVirtualBackend(VirtualDisplayOptions options) : options_(std::move(options)) {
        // Only a hint to look sooner: without a run loop on the main thread it is never called, so the
        // guard polls as well.
        @autoreleasepool {
            if (NSThread.isMainThread) [NSApplication sharedApplication];
        }
        CGDisplayRegisterReconfigurationCallback(&CgVirtualBackend::reconfigured, this);
        guardThread_ = std::thread([this] { guardLoop(); });
    }

    // Ends the way removeAll() does: the guard is not waited for.
    ~CgVirtualBackend() override {
        removeAll();
        {
            const auto lock = lockPumping(mutex_);
            closing_ = true;
        }
        wake_.notify_all();
        guardThread_.join();
        CGDisplayRemoveReconfigurationCallback(&CgVirtualBackend::reconfigured, this);
    }

    int slots() override { return classes().ok() ? kSlots : 0; }

    std::optional<VirtualScreen> add(int slot, int width, int height, int refreshHz, std::string* err) override {
        const auto lock = lockPumping(mutex_);
        const Changing changing;
        if (gEnding) {
            fail(err, "the program is ending");
            return std::nullopt;
        }
        if (!classes().ok()) {
            fail(err, "this system has no virtual displays");
            return std::nullopt;
        }
        if (slot < 0 || slot >= kSlots || !validMode(width, height, refreshHz)) {
            fail(err, "invalid screen or mode");
            return std::nullopt;
        }
        @autoreleasepool {
            if (const auto held = held_.find(slot); held != held_.end()) {
                if (inDesktop(held->second.id)) {
                    if (!changeMode(slot, width, height, refreshHz, err)) return std::nullopt;
                    return findLocked(slot);
                }
                removeLocked(slot);  // the system took it away: make it anew
            }
            observeSettled();
            guard_.begin(physicalDisplays(), qpcNowUs());
            wake_.notify_all();
            rememberPlaces();
            const bool made = create(slot, width, height, refreshHz, err) && arrange(slot, err);
            guard_.extend(qpcNowUs());
            if (!made) {
                removeLocked(slot);
                return std::nullopt;
            }
        }
        return findLocked(slot);
    }

    bool setMode(int slot, int width, int height, int refreshHz, std::string* err) override {
        const auto lock = lockPumping(mutex_);
        const Changing changing;
        if (gEnding) return fail(err, "the program is ending");
        const auto held = held_.find(slot);
        if (held == held_.end() || !inDesktop(held->second.id))
            return fail(err, "the virtual screen is not in the desktop");
        if (!validMode(width, height, refreshHz)) return fail(err, "invalid mode");
        @autoreleasepool {
            return changeMode(slot, width, height, refreshHz, err);
        }
    }

    void remove(int slot) override {
        const auto lock = lockPumping(mutex_);
        const Changing changing;
        removeLocked(slot);
    }

    // The end of the backend's screens, on the way out of the program. Nothing here may depend on the main run
    // loop: the main thread is blocked joining the caller, so this process would not see the displays change
    // (CGGetOnlineDisplayList stays as it was). Nor is there a notice to wait for: releasing the object does
    // not call its termination handler (measured). All screens go at once and macOS itself puts the physical
    // displays back to its arrangement without them, also when the process is gone; so the guard ends here.
    void removeAll() override {
        const auto lock = lockPumping(mutex_);
        if (held_.empty()) return;
        @autoreleasepool {
            observeSettled();
            guard_ = {};
            held_.clear();  // releasing the objects removes the screens
        }
    }

    std::optional<VirtualScreen> find(int slot) override {
        const auto lock = lockPumping(mutex_);
        auto screen = findLocked(slot);
        // While the guard is at work a position may be a passing one.
        if (screen && !guard_.active(qpcNowUs())) observe(slot);
        return screen;
    }

    std::vector<MonitorInfo> monitors() override {
        const auto lock = lockPumping(mutex_);
        std::vector<MonitorInfo> result;
        @autoreleasepool {
            std::map<CGDirectDisplayID, std::wstring> names;
            for (NSScreen* screen in NSScreen.screens) {
                NSNumber* number = screen.deviceDescription[@"NSScreenNumber"];
                NSData* utf32 = [screen.localizedName dataUsingEncoding:NSUTF32LittleEndianStringEncoding];
                names[number.unsignedIntValue] =
                    std::wstring(static_cast<const wchar_t*>(utf32.bytes), utf32.length / sizeof(wchar_t));
            }
            for (const CGDirectDisplayID id : onlineDisplays()) {
                if (CGDisplayMirrorsDisplay(id) != kCGNullDirectDisplay || CGDisplayBounds(id).size.width <= 1) continue;
                MonitorInfo info;
                info.deviceName = std::to_wstring(id);
                info.name = names[id];
                info.rect = rectOfBounds(CGDisplayBounds(id));
                info.primary = CGDisplayIsMain(id);
                for (const auto& [slot, held] : held_) {
                    if (held.id != id) continue;
                    info.virtualSlot = slot;
                    if (!guard_.active(qpcNowUs())) observe(slot);
                }
                result.push_back(std::move(info));
            }
        }
        return result;
    }

private:
    struct Held {
        CGVirtualDisplay* display = nil;  // the screen lives as long as this object
        CGDirectDisplayID id = 0;
        int width = 0, height = 0, hz = 0;
        std::optional<POINT> place;  // where it was put last
    };

    // The screens where they are now: what to keep them at through a change.
    void rememberPlaces() {
        for (auto& [slot, held] : held_) {
            if (!inDesktop(held.id)) continue;
            const CGRect now = CGDisplayBounds(held.id);
            held.place = POINT{static_cast<LONG>(now.origin.x), static_cast<LONG>(now.origin.y)};
        }
    }

    std::vector<Placement> placements() const {
        std::vector<Placement> result;
        for (const auto& [slot, held] : held_)
            if (held.place && inDesktop(held.id))
                result.push_back({held.id, held.width, held.height, held.hz, *held.place});
        return result;
    }

    static bool validMode(int width, int height, int hz) {
        return width >= 64 && height >= 64 && width <= static_cast<int>(kMaxWidth) &&
               height <= static_cast<int>(kMaxHeight) && hz > 0 && hz <= 240;
    }

    static CGVirtualDisplaySettings* settingsFor(int width, int height, int hz) {
        CGVirtualDisplaySettings* settings = [[classes().settings alloc] init];
        settings.hiDPI = 0;  // one point is one pixel
        NSMutableArray* modes = [NSMutableArray array];
        for (const int rate : {hz, 60}) {
            if (rate == 60 && modes.count && hz == 60) break;
            [modes addObject:[[classes().mode alloc] initWithWidth:static_cast<uint32_t>(width)
                                                            height:static_cast<uint32_t>(height)
                                                       refreshRate:rate]];
        }
        settings.modes = modes;
        return settings;
    }

    bool create(int slot, int width, int height, int hz, std::string* err) {
        CGVirtualDisplayDescriptor* descriptor = [[classes().descriptor alloc] init];
        descriptor.queue = dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0);
        descriptor.name = [NSString stringWithFormat:@"扩展屏 %d", slot + 1];
        descriptor.vendorID = kVendor;
        descriptor.productID = kProduct + static_cast<std::uint32_t>(slot);
        descriptor.serialNum = static_cast<std::uint32_t>(slot) + 1;
        descriptor.maxPixelsWide = kMaxWidth;
        descriptor.maxPixelsHigh = kMaxHeight;
        descriptor.sizeInMillimeters = CGSizeMake(width * 25.4 / 96, height * 25.4 / 96);
        descriptor.terminationHandler = ^(id, id) {
        };
        CGVirtualDisplay* display = [[classes().display alloc] initWithDescriptor:descriptor];
        if (!display || ![display applySettings:settingsFor(width, height, hz)] || !display.displayID)
            return fail(err, "the virtual display could not be created");
        const CGDirectDisplayID id = display.displayID;
        held_[slot] = {display, id, width, height, hz, std::nullopt};
        if (!waitFor(5000, [id] { return inDesktop(id); }))
            return fail(err, "the virtual display did not appear within 5 s");
        return true;
    }

    // The screen into its mode and place, the others where they were, the physical displays back to the
    // guard's baseline.
    bool arrange(int slot, std::string* err) {
        Held& held = held_.at(slot);
        std::vector<RECT> others;
        for (const mac::PhysicalDisplay& d : guard_.baseline()) {
            if (d.mirrorOf || !isOnline(d.id)) continue;
            others.push_back({d.x, d.y, d.x + d.mode.width, d.y + d.mode.height});
        }
        for (const auto& [other, screen] : held_) {
            if (other == slot || !screen.place) continue;
            others.push_back(
                {screen.place->x, screen.place->y, screen.place->x + screen.width, screen.place->y + screen.height});
        }
        // A screen that stays keeps the place the user gave it, else the one of the last run.
        std::optional<POINT> wanted = held.place;
        if (const auto known = options_.positions.find(slot); !wanted && known != options_.positions.end())
            wanted = known->second;
        const RECT place = placeScreen(others, held.width, held.height, wanted);
        held.place = POINT{place.left, place.top};

        const auto right = [&] {
            CGDisplayModeRef mode = CGDisplayCopyDisplayMode(held.id);
            if (!mode) return false;
            const mac::DisplayMode m = modeOf(mode);
            CGDisplayModeRelease(mode);
            return m.width == held.width && m.height == held.height && std::abs(m.hz - held.hz) < 0.5 &&
                   CGDisplayMirrorsDisplay(held.id) == kCGNullDirectDisplay;
        };
        std::string error;
        for (int attempt = 0; attempt < 3 && !gEnding; ++attempt) {
            const auto restores = guard_.differing(physicalDisplays(), qpcNowUs());
            const bool applied = configure(restores, placements(), &error);
            if (applied && waitFor(1000, right)) return true;
            sleepMs(100);
        }
        return fail(err, error.empty() ? "macOS did not accept " + std::to_string(held.width) + "x" +
                                             std::to_string(held.height) + " at " + std::to_string(held.hz) + " Hz"
                                       : error);
    }

    bool changeMode(int slot, int width, int height, int hz, std::string* err) {
        Held& held = held_.at(slot);
        if (held.width == width && held.height == height && held.hz == hz) return true;
        observeSettled();
        guard_.begin(physicalDisplays(), qpcNowUs());
        wake_.notify_all();
        rememberPlaces();
        const Held before = held;
        bool done = [held.display applySettings:settingsFor(width, height, hz)];
        if (done) {
            held.width = width;
            held.height = height;
            held.hz = hz;
            const CGDirectDisplayID id = held.id;
            done = waitFor(3000, [&] {
                CGDisplayModeRef mode = findMode(id, width, height, hz);
                if (mode) CGDisplayModeRelease(mode);
                return mode != nullptr;
            }) && arrange(slot, err);
        } else {
            fail(err, "the virtual display did not take the mode");
        }
        if (!done) {
            held.width = before.width;
            held.height = before.height;
            held.hz = before.hz;
            if (err && err->empty()) *err = "the mode did not appear";
        }
        guard_.extend(qpcNowUs());
        return done;
    }

    void removeLocked(int slot) {
        const auto held = held_.find(slot);
        if (held == held_.end()) return;
        const CGDirectDisplayID id = held->second.id;
        @autoreleasepool {
            observeSettled();
            guard_.begin(physicalDisplays(), qpcNowUs());
            wake_.notify_all();
            rememberPlaces();
            held_.erase(held);  // releasing the object removes the screen
        }
        if (!waitFor(3000, [id] { return !isOnline(id); }) && !gEnding)
            log::warn("virtual display: screen {} is still there after its removal", slot);
        std::string error;
        if (!gEnding && !configure(guard_.differing(physicalDisplays(), qpcNowUs()), placements(), &error))
            log::warn("virtual display: {}", error);
        guard_.extend(qpcNowUs());
    }

    void restoreLocked() {
        const Changing changing;
        if (gEnding) return;
        const auto restores = guard_.differing(physicalDisplays(), qpcNowUs());
        if (restores.empty()) return;
        // Not while a display is dark: it takes no mode then. The window stays open until it wakes.
        for (const mac::Restore& r : restores) {
            if (!CGDisplayIsAsleep(r.wanted.id)) continue;
            guard_.extend(qpcNowUs());
            return;
        }
        if (!guard_.allowRestore()) return;
        for (const mac::Restore& r : restores)
            log::info("virtual display: restoring display {} to {}x{} at {},{}", r.wanted.id, r.wanted.mode.width,
                      r.wanted.mode.height, r.wanted.x, r.wanted.y);
        std::string error;
        if (!configure(restores, placements(), &error)) log::warn("virtual display: {}", error);
        guard_.extend(qpcNowUs());
    }

    void guardLoop() {
        std::unique_lock lock(mutex_);
        for (;;) {
            const bool active = guard_.active(qpcNowUs());
            if (closing_) return;
            if (active) {
                @autoreleasepool {
                    restoreLocked();
                }
                wake_.wait_for(lock, std::chrono::milliseconds(100));
            } else {
                wake_.wait_for(lock, std::chrono::seconds(1));
            }
        }
    }

    static void reconfigured(CGDirectDisplayID, CGDisplayChangeSummaryFlags flags, void* context) {
        if (!(flags & kCGDisplayBeginConfigurationFlag)) static_cast<CgVirtualBackend*>(context)->wake_.notify_all();
    }

    // Stores where the screens are, unless the guard is at work: a position may be a passing one then. Called
    // before an own change too, so that what the user chose until then is kept however soon the end comes.
    void observeSettled() {
        if (guard_.active(qpcNowUs())) return;
        for (const auto& [slot, held] : held_)
            if (inDesktop(held.id)) observe(slot);
    }

    void observe(int slot) {
        const CGRect bounds = CGDisplayBounds(held_.at(slot).id);
        const POINT position{static_cast<LONG>(bounds.origin.x), static_cast<LONG>(bounds.origin.y)};
        const auto known = options_.positions.find(slot);
        if (known != options_.positions.end() && known->second.x == position.x && known->second.y == position.y) return;
        options_.positions[slot] = position;
        if (options_.positionChanged) options_.positionChanged(slot, position);
    }

    std::optional<VirtualScreen> findLocked(int slot) {
        const auto held = held_.find(slot);
        if (held == held_.end() || !inDesktop(held->second.id)) return std::nullopt;
        const CGDirectDisplayID id = held->second.id;
        CGDisplayModeRef mode = CGDisplayCopyDisplayMode(id);
        if (!mode) return std::nullopt;
        VirtualScreen screen;
        screen.slot = slot;
        // A mirrored screen (the user's choice) is captured under the display it mirrors.
        const CGDirectDisplayID master = CGDisplayMirrorsDisplay(id);
        screen.deviceName = std::to_wstring(master != kCGNullDirectDisplay ? master : id);
        screen.rect = rectOfBounds(CGDisplayBounds(id));
        screen.width = static_cast<int>(CGDisplayModeGetWidth(mode));
        screen.height = static_cast<int>(CGDisplayModeGetHeight(mode));
        screen.refreshHz = static_cast<int>(std::lround(CGDisplayModeGetRefreshRate(mode)));
        CGDisplayModeRelease(mode);
        return screen;
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    VirtualDisplayOptions options_;
    std::map<int, Held> held_;
    mac::RestoreGuard guard_;
    bool closing_ = false;
    std::thread guardThread_;
};

}  // namespace

bool virtualDisplaysSupported() { return classes().ok(); }

void endVirtualDisplayWaits() {
    gEnding = true;
    if (NSThread.isMainThread) poll(kEndingMs, [] { return gChanging == 0; });
}

std::unique_ptr<IVirtualDisplayBackend> createCgVirtualBackend(VirtualDisplayOptions options) {
    return std::make_unique<CgVirtualBackend>(std::move(options));
}

}  // namespace ed::host
