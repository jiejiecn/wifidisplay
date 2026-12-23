// SPDX-License-Identifier: GPL-3.0-only
// The pages of the Host window (docs/mockups/v4/macos-host.md). Each covers the whole 896x560 window and lies
// on the picture the window draws for it.
#pragma once
#import "art.h"
#import "controls.h"

#include <functional>

#include "host_view_model.h"

namespace ed::mac {

enum class PageId { Screens = 0, Arrange, Connect, About, Settings };

struct HostServices {
  ed::host::IHostViewModel* vm = nullptr;
  std::function<void(PageId)> navigate;
  std::function<void(int screenId)> openSettings;
  std::function<void()> changed;  // something was done that the view model may not announce
};

}  // namespace ed::mac

@interface EDPage : EDView
- (instancetype)initWithServices:(ed::mac::HostServices*)services;
- (void)refresh;  // re-reads the view model and lays out
- (void)appear;   // the page has just become the current one
- (ed::mac::SceneKey)scene;
// The ‹ 返回 of every page but the first.
- (void)addBackButton;
@end

@interface EDScreensPage : EDPage
@end

@interface EDArrangePage : EDPage
@end

@interface EDConnectPage : EDPage
- (void)expandAddress;  // what 找不到屏幕？ does
@end

@interface EDAboutPage : EDPage
@end

@interface EDSettingsPage : EDPage
@property(nonatomic) int screenId;
- (BOOL)hasScreen;
- (void)discard;                      // forgets the choices that were not applied
- (void)setPendingMbps:(double)mbps;  // moves the slider without applying
@end
