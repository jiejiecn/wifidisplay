// SPDX-License-Identifier: GPL-3.0-only
// The page that asks for the 6 digits a display shows; it covers the window below the top bar and is modal.
#pragma once
#import "controls.h"

#include "host_view_model.h"

@interface EDPairDialog : EDView
- (instancetype)initWithViewModel:(ed::host::IHostViewModel*)vm frame:(NSRect)frame;
- (void)refresh;
// What 粘贴 reads. Tests use their own, to leave the user's clipboard alone.
@property(nonatomic) NSPasteboard* pasteboard;
@end
