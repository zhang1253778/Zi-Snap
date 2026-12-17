#include "application_menu.h"

#import <AppKit/AppKit.h>
#include <Carbon/Carbon.h>
#include <mach-o/dyld.h>

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QImage>
#include <QMenu>
#include <QPointer>
#include <QTimer>
#include <QWidget>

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

struct ApplicationMenu::Native
{
    QMenu menu;
    QMenu dockMenu;
    QObject reopenContext;
    std::function<void(Activation)> activate;
    NSStatusItem* item = nil;
    ZiSnapMenuBarTarget* target = nil;
    AEEventHandlerUPP previousReopen = nullptr;
    SRefCon previousRefcon = 0;
    bool reopenInstalled = false;

    void installReopenHandler()
    {
        AEGetEventHandler(kCoreEventClass, kAEReopenApplication, &previousReopen, &previousRefcon, false);
        reopenInstalled = AEInstallEventHandler(kCoreEventClass, kAEReopenApplication, reopenFromDock,
                                                reinterpret_cast<SRefCon>(this), false) == noErr;
    }

    static OSErr reopenFromDock(const AppleEvent*, AppleEvent*, SRefCon context)
    {
        auto* native = reinterpret_cast<Native*>(context);
        QTimer::singleShot(0, &native->reopenContext, [native] { native->activate(Activation::Reopen); });
        return noErr;
    }
};

ApplicationMenu::ApplicationMenu(const QIcon& icon, const std::function<void(QMenu&)>& populate,
                                 std::function<void(Activation)> activate)
    : native_(std::make_unique<Native>())
{
    native_->activate = std::move(activate);
    native_->menu.setObjectName(QStringLiteral("ziSnapTrayMenu"));
    native_->dockMenu.setObjectName(QStringLiteral("ziSnapDockMenu"));
    populate(native_->menu);
    populate(native_->dockMenu);
    native_->dockMenu.setAsDockMenu();
    QTimer::singleShot(0, &native_->reopenContext, [native = native_.get()] { native->installReopenHandler(); });

    native_->item = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
    native_->item.visible = YES;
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
    native_->target->contextMenu = &native_->menu;
    native_->target->startCapture = [native = native_.get()] { native->activate(Activation::CaptureOrResume); };
    button.target = native_->target;
    button.action = @selector(activate:);
    [button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];
}

ApplicationMenu::~ApplicationMenu()
{
    if (native_->reopenInstalled && AERemoveEventHandler(kCoreEventClass, kAEReopenApplication,
                                                        Native::reopenFromDock, false) == noErr && native_->previousReopen) {
        AEInstallEventHandler(kCoreEventClass, kAEReopenApplication, native_->previousReopen, native_->previousRefcon, false);
    }
    if (native_->item) {
        native_->item.button.target = nil;
        [NSStatusBar.systemStatusBar removeStatusItem:native_->item];
    }
}

bool ApplicationMenu::isAvailable() const
{
    return native_->item.button != nil;
}

bool ApplicationMenu::showSettingsAtStartup() const { return true; }

void ApplicationMenu::setDockIconVisible(bool visible)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa") || !NSApp) return;
    const NSApplicationActivationPolicy target = visible
        ? NSApplicationActivationPolicyRegular
        : NSApplicationActivationPolicyAccessory;
    if (NSApp.activationPolicy != target) {
        [NSApp setActivationPolicy:target];
    }
    if (native_->item && !native_->item.visible) {
        native_->item.visible = YES;
    }
}

void ApplicationMenu::activateApplication()
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa") || !NSApp) return;
    const auto activate = ^{
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        [NSRunningApplication.currentApplication activateWithOptions:NSApplicationActivateIgnoringOtherApps];
#pragma clang diagnostic pop
    };
    activate();
    dispatch_async(dispatch_get_main_queue(), activate);
}

void ApplicationMenu::bringWindowToFront(QWidget& window)
{
    if (window.isMinimized()) window.showNormal();
    else if (!window.isVisible()) window.show();
    window.raise();
    window.activateWindow();
    if (QGuiApplication::platformName() != QLatin1String("cocoa") || !NSApp) return;

    const auto activateNative = [target = QPointer<QWidget>(&window)]() {
        if (!NSApp || !target || target->isHidden() || !target->testAttribute(Qt::WA_WState_Created)) return;
        NSView* view = (__bridge NSView*)reinterpret_cast<void*>(target->winId());
        NSWindow* nsWindow = view.window;
        if (nsWindow) {
            if (nsWindow.isMiniaturized) [nsWindow deminiaturize:nil];
            [nsWindow makeKeyAndOrderFront:nil];
        }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        [NSRunningApplication.currentApplication activateWithOptions:NSApplicationActivateIgnoringOtherApps];
#pragma clang diagnostic pop
        if (nsWindow) {
            [nsWindow makeKeyAndOrderFront:nil];
        }
    };
    activateNative();
    dispatch_async(dispatch_get_main_queue(), ^{
        activateNative();
    });
}

void configureBundlePluginPath()
{
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    QByteArray path(size, Qt::Uninitialized);
    if (_NSGetExecutablePath(path.data(), &size) == 0) {
        const QFileInfo executable(QFile::decodeName(path.constData()));
        QCoreApplication::addLibraryPath(executable.canonicalPath() + QStringLiteral("/../PlugIns"));
    }
}

QString deployedPlatformPlugin() { return QStringLiteral("platforms/libqcocoa.dylib"); }
