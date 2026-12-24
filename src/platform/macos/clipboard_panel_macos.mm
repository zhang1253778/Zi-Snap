#include "clipboard_panel.h"

#include <QApplication>
#include <QWidget>
#include <QtMath>

#import <AppKit/AppKit.h>

#include <utility>

@interface ZiSnapClipboardMenuView : NSView
- (void)trackPointer:(std::function<void(std::optional<QPoint>)>)handler;
@end

@implementation ZiSnapClipboardMenuView {
    std::function<void(std::optional<QPoint>)> pointerMoved_;
}
- (void)trackPointer:(std::function<void(std::optional<QPoint>)>)handler
{
    pointerMoved_ = std::move(handler);
    auto* area = [[NSTrackingArea alloc] initWithRect:NSZeroRect
        options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect
          owner:self userInfo:nil];
    [self addTrackingArea:area];
}
- (void)mouseEntered:(NSEvent*)event { [self mouseMoved:event]; }
- (void)mouseMoved:(NSEvent*)event
{
    const auto point = [self convertPoint:event.locationInWindow fromView:nil];
    pointerMoved_(QPoint(qFloor(point.x), qFloor(NSHeight(self.bounds) - point.y)));
}
- (void)mouseExited:(NSEvent*)event { pointerMoved_(std::nullopt); }
@end

@interface ZiSnapClipboardPanel : NSPanel
@property(nonatomic) BOOL acceptsKeyboardFocus;
- (void)hidePanel;
@end

@implementation ZiSnapClipboardPanel
- (BOOL)canBecomeKeyWindow { return self.acceptsKeyboardFocus; }
- (BOOL)canBecomeMainWindow { return NO; }
- (void)hidePanel
{
    [self orderOut:nil];
    [self.parentWindow removeChildWindow:self];
}
@end

namespace {

NSView* nativeView(QWidget& widget)
{
    return (__bridge NSView*)reinterpret_cast<void*>(widget.winId());
}

ZiSnapClipboardPanel* showPanelView(QWidget& content, const QRect& bounds, bool acceptsKeyboardFocus)
{
    const NSRect frame = NSMakeRect(bounds.x(), NSMaxY(NSScreen.screens.firstObject.frame) - bounds.y() - bounds.height(),
                                    bounds.width(), bounds.height());
    if (content.windowType() == Qt::Tool || content.windowType() == Qt::ToolTip || content.windowType() == Qt::Widget) {
        // Cocoa owns the panel and Qt owns the view placed inside it.
        auto flags = Qt::Window | Qt::SubWindow | Qt::FramelessWindowHint;
        if (!acceptsKeyboardFocus) flags |= Qt::WindowDoesNotAcceptFocus;
        if (content.windowFlags().testFlag(Qt::WindowTransparentForInput)) flags |= Qt::WindowTransparentForInput;
        content.setWindowFlags(flags);
        content.setAttribute(Qt::WA_QuitOnClose, false);
    }
    content.setFixedSize(bounds.size());
    NSView* view = nativeView(content);
    auto* panel = (ZiSnapClipboardPanel*)view.window;
    if (![panel isKindOfClass:ZiSnapClipboardPanel.class]) {
        panel = [[ZiSnapClipboardPanel alloc] initWithContentRect:frame
            styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
            backing:NSBackingStoreBuffered defer:NO];
        panel.acceptsKeyboardFocus = acceptsKeyboardFocus;
        panel.acceptsMouseMovedEvents = YES;
        panel.releasedWhenClosed = NO;
        panel.hidesOnDeactivate = NO;
        panel.becomesKeyOnlyIfNeeded = !acceptsKeyboardFocus;
        panel.excludedFromWindowsMenu = YES;
        panel.collectionBehavior = NSWindowCollectionBehaviorMoveToActiveSpace | NSWindowCollectionBehaviorFullScreenAuxiliary;
        panel.level = NSFloatingWindowLevel;
        panel.opaque = NO;
        panel.backgroundColor = NSColor.clearColor;
        panel.hasShadow = YES;
        panel.title = content.windowTitle().toNSString();
        if (!acceptsKeyboardFocus && !content.testAttribute(Qt::WA_TransparentForMouseEvents)) {
            panel.contentView = [[ZiSnapClipboardMenuView alloc] initWithFrame:panel.contentView.bounds];
        }
        // A Qt content view can apply its window state to the NSPanel.
        // Nest it so Qt only manages the embedded view.
        [panel.contentView addSubview:view];
        view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        QObject::connect(&content, &QObject::destroyed, QGuiApplication::instance(), [panel] {
            [panel hidePanel];
            panel.contentView = nil;
        });
    }
    content.show();
    panel.contentMaxSize = frame.size;
    [panel setFrame:frame display:NO];
    view.frame = panel.contentView.bounds;
    return panel;
}

} // namespace

bool showClipboardPanel(QWidget& content, const QRect& bounds, std::function<void()> outsideClick)
{
    Q_UNUSED(outsideClick);
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return false;
    // Keep Qt's native NSWindow and activate the app so macOS Text Services Manager (CJK IME)
    // attaches cleanly to the search box while background regular windows stay ordered back.
    content.setGeometry(bounds);
    content.show();
    NSView* view = nativeView(content);
    NSWindow* window = view.window;
    if (!window) return false;
    window.excludedFromWindowsMenu = YES;
    window.hidesOnDeactivate = NO;
    window.collectionBehavior = NSWindowCollectionBehaviorMoveToActiveSpace | NSWindowCollectionBehaviorFullScreenAuxiliary;
    window.level = NSFloatingWindowLevel;
    window.hasShadow = YES;
    [window orderFrontRegardless];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [NSRunningApplication.currentApplication activateWithOptions:NSApplicationActivateIgnoringOtherApps];
#pragma clang diagnostic pop
    [window makeKeyAndOrderFront:nil];
    [window makeFirstResponder:view];
    content.raise();
    content.activateWindow();
    return true;
}

bool showClipboardMenuPanel(QWidget& content, QWidget& owner, const QRect& bounds,
                            std::function<void(std::optional<QPoint>)> pointerMoved)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return false;
    NSWindow* parent = nativeView(owner).window;
    if (!parent) return false;
    auto* panel = showPanelView(content, bounds, false);
    // Qt Cocoa can suppress tracking events while the app is inactive. Track only this menu's view.
    auto* view = (ZiSnapClipboardMenuView*)panel.contentView;
    [view trackPointer:[widget = &content, pointerMoved = std::move(pointerMoved)](std::optional<QPoint> position) {
        QMetaObject::invokeMethod(widget, [pointerMoved, position] { pointerMoved(position); }, Qt::QueuedConnection);
    }];
    panel.alphaValue = parent.alphaValue;
    [parent addChildWindow:panel ordered:NSWindowAbove];
    [panel orderFrontRegardless];
    return true;
}

bool showClipboardFeedbackPanel(QWidget& content, const QRect& bounds)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return false;
    auto* panel = showPanelView(content, bounds, false);
    panel.ignoresMouseEvents = YES;
    [panel orderFrontRegardless];
    return true;
}

bool setClipboardPanelOpacity(QWidget& content, double opacity)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa") || !content.testAttribute(Qt::WA_WState_Created)) return false;
    auto* panel = nativeView(content).window;
    if (![panel isKindOfClass:ZiSnapClipboardPanel.class]) return false;
    panel.alphaValue = opacity;
    return true;
}

bool moveClipboardPanel(QWidget& content, QPoint topLeft)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa") || !content.testAttribute(Qt::WA_WState_Created)) return false;
    auto* panel = (ZiSnapClipboardPanel*)nativeView(content).window;
    if (![panel isKindOfClass:ZiSnapClipboardPanel.class]) return false;
    const NSRect frame = panel.frame;
    const NSPoint origin = NSMakePoint(topLeft.x(), NSMaxY(NSScreen.screens.firstObject.frame) - topLeft.y() - frame.size.height);
    [panel setFrameOrigin:origin];
    return true;
}

void hideClipboardPanel(QWidget& content)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa") || !content.testAttribute(Qt::WA_WState_Created)) return;
    auto* panel = (ZiSnapClipboardPanel*)nativeView(content).window;
    if ([panel isKindOfClass:ZiSnapClipboardPanel.class]) [panel hidePanel];
}
