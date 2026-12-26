// SPDX-License-Identifier: GPL-3.0-only
#import "status_item.h"

#import <UserNotifications/UserNotifications.h>

#import "ui_common.h"

using namespace ed::mac;
using ed::host::OnlineDisplay;
using ed::host::ScreenState;

@interface EDStatusItem () <UNUserNotificationCenterDelegate>
@end

@implementation EDStatusItem {
  NSStatusItem* _item;
  std::function<std::vector<OnlineDisplay>()> _displays;
  std::function<void()> _open, _click;
  std::function<void(const std::wstring&)> _connect;
  std::vector<OnlineDisplay> _listed;  // by menu item tag
}

- (instancetype)initWithDisplays:(std::function<std::vector<OnlineDisplay>()>)displays
                            open:(std::function<void()>)open
                         connect:(std::function<void(const std::wstring&)>)connect {
  if (!(self = [super init])) return nil;
  _displays = std::move(displays);
  _open = std::move(open);
  _connect = std::move(connect);
  _item = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
  _item.button.image = [NSImage imageWithSystemSymbolName:@"display" accessibilityDescription:@"无线扩展屏"];
  _item.button.toolTip = @"无线扩展屏 · 电脑端";
  NSMenu* menu = [NSMenu new];
  menu.autoenablesItems = NO;
  menu.delegate = self;
  _item.menu = menu;
  if (NSBundle.mainBundle.bundleIdentifier) UNUserNotificationCenter.currentNotificationCenter.delegate = self;
  return self;
}

- (void)menuNeedsUpdate:(NSMenu*)menu {
  [menu removeAllItems];
  NSMenuItem* open = [menu addItemWithTitle:@"打开主界面" action:@selector(openWindow:) keyEquivalent:@""];
  open.target = self;
  [menu addItem:NSMenuItem.separatorItem];

  NSMenu* screens = [NSMenu new];
  screens.autoenablesItems = NO;
  _listed = _displays();
  for (size_t i = 0; i < _listed.size(); ++i) {
    const OnlineDisplay& d = _listed[i];
    NSString* title = ns(d.name);
    if (d.state == ScreenState::Connected) title = [title stringByAppendingString:@"（已连接）"];
    if (d.state == ScreenState::Connecting) title = [title stringByAppendingString:@"（正在连接…）"];
    if (d.state == ScreenState::Reconnecting) title = [title stringByAppendingString:@"（正在重新连接…）"];
    NSMenuItem* item = [screens addItemWithTitle:title action:@selector(connectDisplay:) keyEquivalent:@""];
    item.target = self;
    item.tag = static_cast<NSInteger>(i);
    item.enabled = d.state == ScreenState::Disconnected;
    item.state = d.state == ScreenState::Connected ? NSControlStateValueOn : NSControlStateValueOff;
  }
  if (_listed.empty()) [screens addItemWithTitle:@"没有在线的显示屏" action:nil keyEquivalent:@""].enabled = NO;
  [menu addItemWithTitle:@"显示屏" action:nil keyEquivalent:@""].submenu = screens;

  [menu addItem:NSMenuItem.separatorItem];
  NSMenuItem* quit = [menu addItemWithTitle:@"退出" action:@selector(terminate:) keyEquivalent:@""];
  quit.target = NSApp;
}

- (void)openWindow:(id)sender {
  _open();
}

- (void)connectDisplay:(NSMenuItem*)item {
  const auto i = static_cast<size_t>(item.tag);
  if (i < _listed.size()) _connect(_listed[i].id);
}

- (void)notify:(NSString*)title text:(NSString*)text click:(std::function<void()>)click
       refused:(std::function<void()>)refused {
  if (!NSBundle.mainBundle.bundleIdentifier) {  // no notification centre for a bare executable
    if (refused) refused();
    return;
  }
  _click = std::move(click);
  UNUserNotificationCenter* centre = UNUserNotificationCenter.currentNotificationCenter;
  [centre requestAuthorizationWithOptions:UNAuthorizationOptionAlert
                        completionHandler:^(BOOL granted, NSError*) {
                          if (!granted) {
                            if (refused) dispatch_async(dispatch_get_main_queue(), ^{
                              refused();
                            });
                            return;
                          }
                          UNMutableNotificationContent* content = [UNMutableNotificationContent new];
                          content.title = title;
                          content.body = text;
                          [centre addNotificationRequest:[UNNotificationRequest requestWithIdentifier:@"wifidisplay-host"
                                                                                              content:content
                                                                                              trigger:nil]
                                   withCompletionHandler:nil];
                        }];
}

- (void)userNotificationCenter:(UNUserNotificationCenter*)center
       willPresentNotification:(UNNotification*)notification
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))handler {
  handler(UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList);
}

- (void)userNotificationCenter:(UNUserNotificationCenter*)center
    didReceiveNotificationResponse:(UNNotificationResponse*)response
             withCompletionHandler:(void (^)(void))handler {
  dispatch_async(dispatch_get_main_queue(), ^{
    if (self->_click) self->_click();
  });
  handler();
}

- (void)remove {
  if (_item) [NSStatusBar.systemStatusBar removeStatusItem:_item];
  _item = nil;
}
@end
