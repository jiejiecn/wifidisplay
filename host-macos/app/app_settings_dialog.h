// SPDX-License-Identifier: GPL-3.0-only
// The 设置 dialog of the whole program (not the settings of one screen, EDSettingsPage): 开机自动启动, 低延迟模式
// and what this program is. It covers the whole window with its mask and is modal.
#pragma once
#import "controls.h"

#include "host_view_model.h"

@interface EDAppSettingsDialog : EDView
// Whether there is a 画面 group is taken from the view model once, here.
- (instancetype)initWithViewModel:(ed::host::IHostViewModel*)vm frame:(NSRect)frame;
- (void)refresh;
- (void)cancel;  // Esc: the bubble first, then the dialog
@property(nonatomic, copy) void (^onClose)(void);  // ✕, 完成 and Esc
// Whether the controls take the keyboard: 系统设置「键盘导航」. Tests replace it.
@property(nonatomic, copy) BOOL (^keyboardNavigation)(void);
// Where the pointer is, in window coordinates. Tests replace it.
@property(nonatomic, copy) NSPoint (^pointerLocation)(void);
@property(nonatomic, readonly) NSRect panel;
// The bubble of the ! icon.
@property(nonatomic, readonly) BOOL tipShown;
@property(nonatomic, readonly) NSTimer* tipTimer;  // nil unless the pointer's 0.3 s are running
- (void)showTip;     // as after a click on the icon (screenshots)
- (void)dismissTip;  // and whatever would bring it up by itself
// The mouse was pressed somewhere in the window: the focus ring goes.
- (void)mousePressed;
@end
