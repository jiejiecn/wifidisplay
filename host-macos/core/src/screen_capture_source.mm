// SPDX-License-Identifier: GPL-3.0-only
// Screen capture with ScreenCaptureKit: NV12 frames of one display, mouse pointer included.
//
// ScreenCaptureKit delivers only when something changes. A stream that the system stopped, or whose display
// changed its size, is made anew on a queue of its own while acquire() repeats the last picture.
#import <AppKit/AppKit.h>
#import <CoreMedia/CoreMedia.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <atomic>
#include <memory>

#include "ed/host/clock.h"
#include "ed/host/frame_source.h"
#include "ed/host/mac_permissions.h"
#include "ed/log/log.h"
#include "frame_mailbox.h"

namespace ed::host {
namespace {

struct CaptureState {
    mac::FrameMailbox mailbox;
    std::atomic<bool> stopped{false};  // by the system
};

}  // namespace
}  // namespace ed::host

@interface EDCaptureOutput : NSObject <SCStreamOutput, SCStreamDelegate>
- (instancetype)initWithState:(std::shared_ptr<ed::host::CaptureState>)state;
@end

@implementation EDCaptureOutput {
    std::shared_ptr<ed::host::CaptureState> _state;
}

- (instancetype)initWithState:(std::shared_ptr<ed::host::CaptureState>)state {
    if ((self = [super init])) _state = std::move(state);
    return self;
}

- (void)stream:(SCStream*)stream didOutputSampleBuffer:(CMSampleBufferRef)sample ofType:(SCStreamOutputType)type {
    if (type != SCStreamOutputTypeScreen || !CMSampleBufferIsValid(sample)) return;
    CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sample, false);
    if (attachments && CFArrayGetCount(attachments)) {
        NSDictionary* info = (__bridge NSDictionary*)CFArrayGetValueAtIndex(attachments, 0);
        const auto status = static_cast<SCFrameStatus>([info[SCStreamFrameInfoStatus] integerValue]);
        if (status != SCFrameStatusComplete && status != SCFrameStatusStarted) return;
    }
    CVImageBufferRef pixels = CMSampleBufferGetImageBuffer(sample);
    if (!pixels) return;
    const CMTime pts = CMSampleBufferGetPresentationTimeStamp(sample);
    // Host time, the time base of CLOCK_UPTIME_RAW.
    const std::uint64_t captureUs = CMTIME_IS_NUMERIC(pts)
                                        ? static_cast<std::uint64_t>(CMTimeGetSeconds(pts) * 1e6)
                                        : ed::host::qpcNowUs();
    _state->mailbox.put(ed::host::FrameTexture(pixels), captureUs);
}

- (void)stream:(SCStream*)stream didStopWithError:(NSError*)error {
    ed::log::warn("capture: the system stopped the stream: {}", std::string(error.localizedDescription.UTF8String));
    _state->stopped = true;
}

@end

namespace ed::host {
namespace {

constexpr std::int64_t kApiTimeoutNs = 3 * NSEC_PER_SEC;
constexpr std::uint64_t kCheckUs = 500'000, kRestartUs = 1'000'000;

bool fail(std::string* err, std::string text) {
    if (err) *err = std::move(text);
    return false;
}

std::string describe(NSError* error) {
    return error ? std::string(error.localizedDescription.UTF8String) : std::string("timed out");
}

// One running SCStream.
struct Stream {
    SCStream* stream = nil;
    EDCaptureOutput* output = nil;
    std::size_t width = 0, height = 0;

    void stop() {
        if (!stream) return;
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        [stream stopCaptureWithCompletionHandler:^(NSError*) {
            dispatch_semaphore_signal(done);
        }];
        dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, kApiTimeoutNs));
        stream = nil;
        output = nil;
    }
};

// The display's mode in pixels; zero while it has none.
std::pair<std::size_t, std::size_t> pixelSize(CGDirectDisplayID id) {
    CGDisplayModeRef mode = CGDisplayCopyDisplayMode(id);
    if (!mode) return {0, 0};
    const std::pair<std::size_t, std::size_t> size{CGDisplayModeGetPixelWidth(mode),
                                                   CGDisplayModeGetPixelHeight(mode)};
    CGDisplayModeRelease(mode);
    return size;
}

SCDisplay* shareableDisplay(CGDirectDisplayID id, std::string* err) {
    struct Result {
        SCDisplay* display = nil;
        NSError* error = nil;
    };
    auto result = std::make_shared<Result>();
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                               onScreenWindowsOnly:YES
                                                 completionHandler:^(SCShareableContent* content, NSError* error) {
                                                     for (SCDisplay* d in content.displays)
                                                         if (d.displayID == id) result->display = d;
                                                     result->error = error;
                                                     dispatch_semaphore_signal(done);
                                                 }];
    if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, kApiTimeoutNs)) != 0) {
        fail(err, "ScreenCaptureKit did not answer");
        return nil;
    }
    if (!result->display)
        fail(err, result->error ? describe(result->error) : "ScreenCaptureKit does not list the display");
    return result->display;
}

bool openStream(CGDirectDisplayID id, const std::shared_ptr<CaptureState>& state, Stream& out, std::string* err) {
    SCDisplay* display = shareableDisplay(id, err);
    if (!display) return false;
    const auto [width, height] = pixelSize(id);
    if (!width || !height) return fail(err, "the display has no mode");

    SCStreamConfiguration* config = [[SCStreamConfiguration alloc] init];
    config.width = width;
    config.height = height;
    // Above any display's refresh rate: every change is delivered.
    config.minimumFrameInterval = CMTimeMake(1, 240);
    config.pixelFormat = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    config.colorMatrix = kCGDisplayStreamYCbCrMatrix_ITU_R_709_2;
    config.colorSpaceName = kCGColorSpaceSRGB;
    config.showsCursor = YES;
    config.queueDepth = 5;

    out.output = [[EDCaptureOutput alloc] initWithState:state];
    out.stream = [[SCStream alloc] initWithFilter:[[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]]
                                    configuration:config
                                         delegate:out.output];
    NSError* error = nil;
    dispatch_queue_t queue = dispatch_queue_create(
        "ed.capture", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
    if (![out.stream addStreamOutput:out.output type:SCStreamOutputTypeScreen sampleHandlerQueue:queue error:&error]) {
        out.stream = nil;
        return fail(err, describe(error));
    }
    struct Started {
        NSError* error = nil;
    };
    auto started = std::make_shared<Started>();
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    state->stopped = false;
    [out.stream startCaptureWithCompletionHandler:^(NSError* e) {
        started->error = e;
        dispatch_semaphore_signal(done);
    }];
    if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, kApiTimeoutNs)) != 0 || started->error) {
        const std::string text = describe(started->error);
        out.stop();
        return fail(err, "capture did not start: " + text);
    }
    out.width = width;
    out.height = height;
    return true;
}

// Everything the restart queue touches; it outlives the source.
struct Capture {
    CGDirectDisplayID id = 0;
    std::shared_ptr<CaptureState> state = std::make_shared<CaptureState>();
    Stream stream;  // the queue's while `busy`
    std::atomic<bool> busy{false};
    std::atomic<std::size_t> width{0}, height{0};  // of the running stream; 0: none
};

class ScreenCaptureSource final : public IFrameSource {
public:
    ~ScreenCaptureSource() override { close(); }

    bool start(const OutputInfo& output, std::string* err) override {
        close();
        @autoreleasepool {
            if (!screenCaptureAllowed()) return fail(err, "screen recording is not allowed");
            wchar_t* end = nullptr;
            const auto id = static_cast<CGDirectDisplayID>(std::wcstoul(output.deviceName.c_str(), &end, 10));
            if (!id || (end && *end) || !CGDisplayIsOnline(id)) return fail(err, "no such display");
            auto capture = std::make_shared<Capture>();
            capture->id = id;
            // A display that has just arrived is listed a moment later.
            const std::uint64_t deadline = qpcNowUs() + 3'000'000;
            while (!openStream(id, capture->state, capture->stream, err)) {
                if (qpcNowUs() >= deadline) return false;
                usleep(100'000);
            }
            capture->width = capture->stream.width;
            capture->height = capture->stream.height;
            capture_ = std::move(capture);
            queue_ = dispatch_queue_create("ed.capture.restart", DISPATCH_QUEUE_SERIAL);
        }
        return true;
    }

    std::optional<CapturedFrame> acquire(int timeoutMs) override {
        if (!capture_) return std::nullopt;
        watch();
        return capture_->state->mailbox.take(timeoutMs);
    }

    FrameDevice* device() override { return nullptr; }

    bool lost() const override { return lost_; }

private:
    void watch() {
        const std::uint64_t now = qpcNowUs();
        Capture& c = *capture_;
        const bool stopped = c.state->stopped || !c.width;
        if (stopped) lost_ = true;
        if (!stopped && now - checkedUs_ < kCheckUs) return;
        checkedUs_ = now;
        const bool there = CGDisplayIsOnline(c.id);
        const auto size = pixelSize(c.id);
        const bool resized = there && size.first && (size.first != c.width || size.second != c.height);
        lost_ = stopped || !there;
        if ((!stopped && !resized) || !there || c.busy || now - restartedUs_ < kRestartUs) return;
        restartedUs_ = now;
        c.busy = true;
        dispatch_async(queue_, [capture = capture_] {
            @autoreleasepool {
                capture->stream.stop();
                capture->width = 0;
                capture->height = 0;
                std::string error;
                if (openStream(capture->id, capture->state, capture->stream, &error)) {
                    capture->width = capture->stream.width;
                    capture->height = capture->stream.height;
                } else {
                    log::debug("capture: not restarted yet: {}", error);
                }
                capture->busy = false;
            }
        });
    }

    void close() {
        if (!capture_) return;
        auto capture = std::move(capture_);
        dispatch_sync(queue_, ^{
            capture->stream.stop();
        });
        lost_ = false;
    }

    std::shared_ptr<Capture> capture_;
    dispatch_queue_t queue_ = nil;
    std::uint64_t checkedUs_ = 0, restartedUs_ = 0;
    bool lost_ = false;
};

}  // namespace

bool screenCaptureAllowed() { return CGPreflightScreenCaptureAccess(); }

void requestScreenCapture() { CGRequestScreenCaptureAccess(); }

std::unique_ptr<IFrameSource> createScreenCaptureSource() { return std::make_unique<ScreenCaptureSource>(); }

}  // namespace ed::host
