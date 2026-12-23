// SPDX-License-Identifier: GPL-3.0-only
// The Host window: fixed 896x560 content, the top bar, the pages and the code dialog.
#pragma once
#import "pages.h"

@interface EDHostWindow : NSObject <NSWindowDelegate>
@property(nonatomic, readonly) NSWindow* window;
// The close button and ⌘W hide the window instead of ending the program (there is a menu bar icon).
@property(nonatomic) BOOL hidesOnClose;
@property(nonatomic, copy) void (^onHidden)(void);
@property(nonatomic, copy) void (^onClosed)(void);  // a window that does not hide was closed
@property(nonatomic, readonly) ed::mac::PageId page;
- (instancetype)initWithViewModel:(ed::host::IHostViewModel*)vm;
// 画面设置 shows the screen opened last, or the first one; without any it is the first page.
- (void)showPage:(ed::mac::PageId)page;
- (void)expandAddress;                // 找不到屏幕？ on 选择屏幕
- (void)setPendingMbps:(double)mbps;  // moves the slider of 画面设置 without applying
// Re-reads the view model into all pages.
- (void)modelChanged;
// Shows the window again (hidden or minimized) and brings it to the front.
- (void)open;
// Offscreen rendering; width and height 0 = the window's size.
- (BOOL)renderToPng:(NSString*)path width:(int)width height:(int)height scale:(int)scale;
@end
