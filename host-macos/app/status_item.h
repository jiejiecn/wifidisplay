// SPDX-License-Identifier: GPL-3.0-only
// The menu bar icon with its menu (docs/02-architecture.md sections 3.3 系统栏图标 and 3.4) and the
// notifications that stand in for the balloons.
#pragma once
#import <AppKit/AppKit.h>

#include <functional>
#include <string>
#include <vector>

#include "host_view_model.h"

@interface EDStatusItem : NSObject <NSMenuDelegate>
// The list of the 显示屏 submenu, asked each time the menu opens.
- (instancetype)initWithDisplays:(std::function<std::vector<ed::host::OnlineDisplay>()>)displays
                            open:(std::function<void()>)open
                         connect:(std::function<void(const std::wstring& id)>)connect;
// Shows a notification; clicking it runs `click`. `refused` runs when notifications are not allowed.
- (void)notify:(NSString*)title text:(NSString*)text click:(std::function<void()>)click
       refused:(std::function<void()>)refused;
- (void)remove;
@end
