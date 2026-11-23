#include "menu_bar_macos.h"

#import <AppKit/AppKit.h>

#include <QIcon>
#include <QImage>
#include <QMenu>

#include <utility>

@interface ZiSnapMenuBarTarget : NSObject {
@public
    QMenu* contextMenu;
    std::function<void()> startCapture;
}
- (void)activate:(NSStatusBarButton*)button;
@end

@implementation ZiSnapMenuBarTarget
- (void)activate:(NSStatusBarButton*)button
{
    NSEvent* event = NSApp.currentEvent;
    if (event.type == NSEventTypeRightMouseUp ||
        (event.type == NSEventTypeLeftMouseUp && (event.modifierFlags & NSEventModifierFlagControl))) {
        const NSRect bounds = button.bounds;
        const CGFloat bottom = button.isFlipped ? NSMaxY(bounds) : NSMinY(bounds);
        [contextMenu->toNSMenu() popUpMenuPositioningItem:nil
                                              atLocation:NSMakePoint(NSMinX(bounds), bottom)
                                                   inView:button];
        return;
    }
    startCapture();
}
@end

struct MacMenuBarIcon::Native
{
    NSStatusItem* item = nil;
    ZiSnapMenuBarTarget* target = nil;
};

MacMenuBarIcon::MacMenuBarIcon(const QIcon& icon, QMenu& menu, std::function<void()> capture)
    : native_(std::make_unique<Native>())
{
    native_->item = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
    NSStatusBarButton* button = native_->item.button;
    if (!button) return;

    if (CGImageRef image = icon.pixmap(QSize(36, 36)).toImage().toCGImage()) {
        button.image = [[NSImage alloc] initWithCGImage:image size:NSMakeSize(18, 18)];
        CGImageRelease(image);
    } else {
        button.title = @"Zi";
    }
    button.toolTip = @"Zi-Snap · 单击截图，右键打开菜单";
    [button setAccessibilityLabel:@"Zi-Snap"];
    native_->target = [[ZiSnapMenuBarTarget alloc] init];
    native_->target->contextMenu = &menu;
    native_->target->startCapture = std::move(capture);
    button.target = native_->target;
    button.action = @selector(activate:);
    [button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];
}

MacMenuBarIcon::~MacMenuBarIcon()
{
    if (native_->item) {
        native_->item.button.target = nil;
        [NSStatusBar.systemStatusBar removeStatusItem:native_->item];
    }
}

bool MacMenuBarIcon::isAvailable() const
{
    return native_->item.button != nil;
}
