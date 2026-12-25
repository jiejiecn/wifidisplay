// SPDX-License-Identifier: GPL-3.0-only
// The controls of the "02 星轨" look as AppKit views. Controls that act are NSButtons or carry an accessibility
// role, so VoiceOver and keyboard access work with the custom drawing.
#pragma once
#import "ui_common.h"

// Flipped; redraws itself when its size changes.
@interface EDView : NSView
@end

@interface EDLabel : EDView
@property(nonatomic, copy) NSString* text;
@property(nonatomic) NSFont* font;
@property(nonatomic) NSColor* color;
@property(nonatomic) NSTextAlignment align;
@property(nonatomic) BOOL wrap;           // from the top, instead of one centred line
@property(nonatomic) CGFloat lineHeight;  // wrapped text only
+ (instancetype)label:(NSString*)text font:(NSFont*)font color:(NSColor*)color;
- (CGFloat)preferredWidth;
- (CGFloat)heightForWidth:(CGFloat)width;
@end

// A status dot and its word; lit and glowing while connected, hollow and lit while the screen is online and can
// be connected to. The dot starts 5 points in (room for the glow).
@interface EDStatus : EDView
@property(nonatomic, copy) NSString* text;
@property(nonatomic) BOOL lit;
@property(nonatomic) BOOL hollow;
@property(nonatomic) CGFloat fontSize;
@property(nonatomic, readonly) NSPoint dotCentre;
@property(nonatomic, readonly) CGFloat ringDiameter;  // of the hollow dot, the line included
@end

// The ring that spreads from a hollow dot: a picture only, neither clicked nor read out. A view of its own, so
// that the status need not be larger than its dot and word.
@interface EDPing : NSView
@property(nonatomic) CGFloat scale;    // of the ring, relative to the dot
@property(nonatomic) CGFloat opacity;  // 0 = no ring
// Centres the view on a dot of that diameter.
- (void)placeAt:(NSPoint)centre diameter:(CGFloat)diameter;
@end

// Base of the clickable controls.
@interface EDControl : NSButton
@property(nonatomic, copy) void (^onClicked)(void);
@property(nonatomic, readonly) BOOL hovered;
@property(nonatomic) CGFloat corner;  // of the focus ring
// Replaces AppKit's judgement of whether the control takes the keyboard (the 设置 dialog, tests).
@property(nonatomic, copy) BOOL (^focusable)(void);
- (NSTrackingAreaOptions)trackingActivity;  // when the pointer is followed: in the key window
@end

typedef NS_ENUM(NSInteger, EDButtonStyle) {
  EDButtonGo,      // the filled pill
  EDButtonQuiet,   // the outlined pill
  EDButtonAdd,     // the wide outlined pill of 添加屏幕
  EDButtonText,    // words and an icon
  EDButtonDanger,  // words in the warning colour
  EDButtonIcon,    // a round button with only an icon
};

@interface EDButton : EDControl
@property(nonatomic) EDButtonStyle style;
@property(nonatomic) ed::mac::Icon icon;
@property(nonatomic) CGFloat iconSize;
@property(nonatomic) CGFloat fontSize;
@property(nonatomic) BOOL light;          // a filled pill in a row: medium instead of bold
@property(nonatomic) BOOL compact;        // the top bar's pill: regular words, 7 from the icon
@property(nonatomic) NSColor* textColor;  // of a text button; nil = the secondary colour
+ (instancetype)button:(NSString*)title style:(EDButtonStyle)style icon:(ed::mac::Icon)icon;
- (CGFloat)preferredWidth;
@end

// 36x20.
@interface EDToggle : EDControl
@property(nonatomic) BOOL on;
@property(nonatomic) BOOL dimWhenOff;  // the greyer off state of the 设置 dialog
@property(nonatomic, copy) void (^onChanged)(BOOL on);
+ (instancetype)toggle:(NSString*)accessibleName;
@end

// The select box; its list is a native menu.
@interface EDDropdown : EDControl
@property(nonatomic) NSArray<NSString*>* items;
@property(nonatomic) NSInteger selected;
@property(nonatomic, copy) void (^onChanged)(NSInteger index);
+ (instancetype)dropdown:(NSString*)accessibleName;
// The list that a click opens.
- (NSMenu*)choices;
@end

// 2..20 Mbps in steps of 0.5, with a caption at each end.
@interface EDSlider : NSControl
@property(nonatomic) double value;
@property(nonatomic, copy) void (^onChanged)(double value);
- (NSString*)valueText;
- (void)userSetValue:(double)value;
@end

// A bordered box around a native text field.
@interface EDField : EDView <NSTextFieldDelegate>
@property(nonatomic, readonly) NSTextField* field;
@property(nonatomic, copy) void (^onSubmit)(void);
@property(nonatomic, copy) void (^onCancel)(void);  // Esc while typing
+ (instancetype)field:(NSString*)placeholder accessibleName:(NSString*)name;
@end

// A vertical list that scrolls by itself; rows go into `canvas`, inset so that focus rings are not cut.
@interface EDList : NSScrollView
@property(nonatomic, readonly) EDView* canvas;
// How far the canvas reaches beyond the rows on the left and right: 4 unless the rows draw further out.
@property(nonatomic) CGFloat side;
// Places the list so that its contents, `height` tall, start at the top left of `visible`.
- (void)place:(NSRect)visible contentHeight:(CGFloat)height;
@end
