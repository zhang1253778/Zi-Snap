#include "application_menu.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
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
    std::function<QMenu*()> ensureMenu;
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
        QMenu* contextMenu = ensureMenu ? ensureMenu() : nullptr;
        if (!contextMenu) return;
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

namespace {

NSImage* makeMultiScaleStatusImage(const QIcon& icon, qreal pointSize, bool isTemplate)
{
    if (icon.isNull()) return nil;
    NSImage* image = [[NSImage alloc] initWithSize:NSMakeSize(pointSize, pointSize)];
    for (const qreal scale : {1.0, 2.0}) {
        const int pixelSize = qRound(pointSize * scale);
        QPixmap pm = icon.pixmap(QSize(qRound(pointSize), qRound(pointSize)), scale);
        if (pm.isNull()) continue;
        QImage qimg = pm.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (qimg.width() != pixelSize || qimg.height() != pixelSize) {
            qimg = qimg.scaled(pixelSize, pixelSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
        if (CGImageRef cg = qimg.toCGImage()) {
            NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:cg];
            rep.size = NSMakeSize(pointSize, pointSize);
            [image addRepresentation:rep];
            CGImageRelease(cg);
        }
    }
    if (image.representations.count == 0) return nil;
    [image setTemplate:isTemplate];
    return image;
}

NSImage* makeDynamicAccentStatusImage(const QIcon& lightAccent, const QIcon& darkAccent, qreal pointSize)
{
    NSImage* lightImage = makeMultiScaleStatusImage(lightAccent, pointSize, NO);
    NSImage* darkImage = makeMultiScaleStatusImage(darkAccent, pointSize, NO);
    if (!lightImage && !darkImage) return nil;
    NSImage* dynamic = [NSImage imageWithSize:NSMakeSize(pointSize, pointSize)
                                      flipped:NO
                               drawingHandler:^BOOL(NSRect dstRect) {
        NSAppearance* appearance = NSAppearance.currentDrawingAppearance;
        NSAppearanceName match = [appearance bestMatchFromAppearancesWithNames:@[
            NSAppearanceNameAqua,
            NSAppearanceNameDarkAqua
        ]];
        const bool isDark = [match isEqualToString:NSAppearanceNameDarkAqua];
        NSImage* chosen = (isDark && darkImage) ? darkImage : (lightImage ? lightImage : darkImage);
        if (!chosen) return NO;
        [chosen drawInRect:dstRect fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0];
        return YES;
    }];
    [dynamic setTemplate:NO];
    return dynamic;
}

} // namespace

struct ApplicationMenu::Native
{
    std::optional<QMenu> menu;
    std::optional<QMenu> dockMenu;
    QObject reopenContext;
    std::function<void(QMenu&)> populate;
    QIcon lightAccentIcon;
    QIcon darkAccentIcon;
    std::function<std::pair<QIcon, QIcon>()> loadAccentIcons;
    std::function<void(Activation)> activate;
    NSStatusItem* item = nil;
    ZiSnapMenuBarTarget* target = nil;
    NSImage* idleImage = nil;
    NSImage* activeImage = nil;
    bool active = false;
    AEEventHandlerUPP previousReopen = nullptr;
    SRefCon previousRefcon = 0;
    bool reopenInstalled = false;

    QMenu* ensureContextMenu()
    {
        if (!menu) {
            menu.emplace();
            menu->setObjectName(QStringLiteral("ziSnapTrayMenu"));
            if (populate) populate(*menu);
        }
        return &*menu;
    }

    void ensureDockMenu()
    {
        if (!dockMenu) {
            dockMenu.emplace();
            dockMenu->setObjectName(QStringLiteral("ziSnapDockMenu"));
            if (populate) populate(*dockMenu);
            dockMenu->setAsDockMenu();
        }
    }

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

ApplicationMenu::ApplicationMenu(TrayIcons icons, const std::function<void(QMenu&)>& populate,
                                 std::function<void(Activation)> activate)
    : native_(std::make_unique<Native>())
{
    native_->populate = populate;
    native_->activate = std::move(activate);
    native_->lightAccentIcon = std::move(icons.lightAccent);
    native_->darkAccentIcon = std::move(icons.darkAccent);
    native_->loadAccentIcons = std::move(icons.loadAccentIcons);
    QTimer::singleShot(0, &native_->reopenContext, [native = native_.get()] { native->installReopenHandler(); });

    native_->item = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
    native_->item.visible = YES;
    NSStatusBarButton* button = native_->item.button;
    if (!button) return;

    const QIcon& templateSource = !icons.macTemplate.isNull() ? icons.macTemplate : icons.light;
    native_->idleImage = makeMultiScaleStatusImage(templateSource, 18.0, YES);
    if (native_->idleImage) {
        button.image = native_->idleImage;
    } else {
        button.title = @"Zi";
    }
    button.toolTip = @"Zi-Snap · 单击截图，右键打开菜单";
    [button setAccessibilityLabel:@"Zi-Snap"];
    native_->target = [[ZiSnapMenuBarTarget alloc] init];
    native_->target->ensureMenu = [native = native_.get()] { return native->ensureContextMenu(); };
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

void ApplicationMenu::setActive(bool active)
{
    native_->active = active;
    NSStatusBarButton* button = native_->item ? native_->item.button : nil;
    if (!button) return;
    if (active && !native_->activeImage) {
        if (native_->lightAccentIcon.isNull() && native_->darkAccentIcon.isNull() && native_->loadAccentIcons) {
            auto [lightAcc, darkAcc] = native_->loadAccentIcons();
            native_->lightAccentIcon = std::move(lightAcc);
            native_->darkAccentIcon = std::move(darkAcc);
        }
        native_->activeImage = makeDynamicAccentStatusImage(native_->lightAccentIcon, native_->darkAccentIcon, 18.0);
    }
    NSImage* image = (active && native_->activeImage) ? native_->activeImage : native_->idleImage;
    if (image) {
        button.image = image;
        button.title = @"";
    }
    button.toolTip = active
        ? @"Zi-Snap · 正在录屏，单击切回控制栏，右键打开菜单"
        : @"Zi-Snap · 单击截图，右键打开菜单";
}

void ApplicationMenu::setDockIconVisible(bool visible)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa") || !NSApp) return;
    if (visible) {
        native_->ensureDockMenu();
    } else {
        native_->dockMenu.reset();
    }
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

void configurePlatformApplication() {}

void applyNativeWindowChrome(QWidget&, bool) {}

void flushClosedNativeWindows()
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa") || !NSApp) return;
    @autoreleasepool {
        [CATransaction flush];
        NSEvent* wakeup = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                             location:NSZeroPoint
                                        modifierFlags:0
                                            timestamp:0
                                         windowNumber:0
                                              context:nil
                                              subtype:0
                                                data1:0
                                                data2:0];
        if (wakeup) {
            [NSApp postEvent:wakeup atStart:NO];
        }
    }
}

QString deployedPlatformPlugin() { return QStringLiteral("platforms/libqcocoa.dylib"); }
