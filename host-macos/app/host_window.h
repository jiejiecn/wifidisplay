// SPDX-License-Identifier: GPL-3.0-only
// The Host window: fixed 896x560 content, the top bar, the pages, the code dialog and the 设置 dialog.
#pragma once
#import "pages.h"

@interface EDHostWindow : NSObject <NSWindowDelegate, NSMenuItemValidation>
@property(nonatomic, readonly) NSWindow* window;
// The close button and ⌘W hide the window instead of ending the program (there is a menu bar icon).
@property(nonatomic) BOOL hidesOnClose;
@property(nonatomic, copy) void (^onHidden)(void);
@property(nonatomic, copy) void (^onClosed)(void);  // a window that does not hide was closed
@property(nonatomic, readonly) ed::mac::PageId page;
- (instancetype)initWithViewModel:(ed::host::IHostViewModel*)vm;
// 画面设置 shows the screen opened last, or the first one; without any it is the first page.
// A jump from the menu bar or a notification: closes the 设置 dialog.
- (void)showPage:(ed::mac::PageId)page;
// The program's own change of page (a connection succeeded, the screen shown is gone): closes it only if the page
// really changes.
- (void)followPage:(ed::mac::PageId)page;
// Every event of the window passes here before it is dispatched: a press takes the dialog's focus ring away.
- (void)noteEvent:(NSEvent*)event;
// The 设置 dialog over the current page; nothing happens while it is open or while the code dialog is.
- (void)openAppSettings;
- (void)showLowLatencyTip;  // of the open dialog (screenshots)
// 应用菜单「设置…」(⌘,): shows a hidden window first.
+ (NSMenuItem*)appSettingsMenuItem;
- (void)showAppSettings:(id)sender;
@property(nonatomic, copy) void (^bringToFront)(void);  // what shows it: -open. Tests replace it.
// Replaces the 设置 dialog's way to find the pointer, from its opening on (tests).
@property(nonatomic, copy) NSPoint (^pointerLocation)(void);
- (void)expandAddress;                // 找不到屏幕？ on 选择屏幕
- (void)setPendingMbps:(double)mbps;  // moves the slider of 画面设置 without applying
// Re-reads the view model into all pages.
- (void)modelChanged;
// Shows the window again (hidden or minimized) and brings it to the front.
- (void)open;
// Offscreen rendering; width and height 0 = the window's size.
- (BOOL)renderToPng:(NSString*)path width:(int)width height:(int)height scale:(int)scale;
@end
