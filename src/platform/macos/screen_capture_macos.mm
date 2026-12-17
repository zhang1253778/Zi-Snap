#include "platform/screen_capture.h"

#include <QWidget>
#include "cg_image.h"

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <QGuiApplication>
#include <QPointer>
#include <QScreen>
#include <QSet>

#include <cmath>
#include <cstdint>
#include <utility>
#include <unistd.h>

namespace {

struct RememberedForegroundApp
{
    NSRunningApplication* app = nil;
    NSRunningApplication* lastExternalApp = nil;
    id workspaceObserver = nil;
    uint64_t generation = 0;
};

RememberedForegroundApp& rememberedForegroundApp()
{
    static RememberedForegroundApp state;
    return state;
}

NSWindow* nativeWindow(QWidget& widget)
{
    NSView* view = (__bridge NSView*)reinterpret_cast<void*>(widget.winId());
    return view.window;
}

QList<QPointer<QWidget>> trackWidgets(const QList<QWidget*>& ownWindows)
{
    QList<QPointer<QWidget>> tracked;
    tracked.reserve(ownWindows.size());
    for (QWidget* widget : ownWindows) {
        if (widget) tracked.append(widget);
    }
    return tracked;
}

void orderOwnWindowsBack(const QList<QPointer<QWidget>>& ownWindows)
{
    for (const QPointer<QWidget>& widget : ownWindows) {
        if (!widget || !widget->isVisible() || widget->isMinimized()) continue;
        if (!widget->testAttribute(Qt::WA_WState_Created)) continue;
        if (NSWindow* nsWindow = nativeWindow(*widget)) {
            // Cross-process relativeTo window numbers are ignored by macOS WindowServer;
            // orderBack: uses relativeTo:0 and reliably sends background windows behind other apps.
            [nsWindow orderBack:nil];
        }
    }
}

void activateRememberedApplication(NSRunningApplication* app)
{
    if (!app || app.terminated) return;
    if (@available(macOS 14.0, *)) {
        [NSApp yieldActivationToApplication:app];
    }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [app activateWithOptions:NSApplicationActivateIgnoringOtherApps];
#pragma clang diagnostic pop
}

void restoreTargetApplication(NSRunningApplication* app, const QList<QWidget*>& ownWindows, uint64_t expectedGeneration)
{
    const auto tracked = trackWidgets(ownWindows);
    const auto applyRestore = [app, tracked, expectedGeneration](bool alwaysActivate) {
        if (rememberedForegroundApp().generation != expectedGeneration) return;
        orderOwnWindowsBack(tracked);
        if (!app || app.terminated) return;
        if (!alwaysActivate && !NSApp.isActive) return;
        activateRememberedApplication(app);
        orderOwnWindowsBack(tracked);
    };

    applyRestore(true);
    dispatch_async(dispatch_get_main_queue(), ^{
        applyRestore(false);
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(60 * NSEC_PER_MSEC)),
                   dispatch_get_main_queue(), ^{
        applyRestore(false);
    });
}

QString captureFailure(const QString& step, NSError* error)
{
    if (!error) return step;

    if ([error.domain isEqualToString:SCStreamErrorDomain] && error.code == SCStreamErrorUserDeclined) {
        return QStringLiteral("macOS 拒绝了当前运行的 ZiSnap 获取屏幕。请核对录屏授权对应的应用包，"
                              "完全退出后从这一路径重开：\n%1\n（系统错误 %2）")
            .arg(QString::fromNSString(NSBundle.mainBundle.bundlePath)).arg(error.code);
    }

    return QStringLiteral("%1（%2 %3）\n%4")
        .arg(step, QString::fromNSString(error.domain)).arg(error.code)
        .arg(QString::fromNSString(error.localizedDescription));
}

struct VisibleWindows
{
    QList<QRectF> bounds;
    QList<pid_t> owners;
};

VisibleWindows visibleWindows(CGRect display, pid_t processId, const QSet<CGWindowID>& includedWindowIds)
{
    const auto options = kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements;
    NSArray<NSDictionary*>* entries = CFBridgingRelease(
        CGWindowListCopyWindowInfo(options, kCGNullWindowID));
    VisibleWindows windows;
    for (NSDictionary* entry in entries) {
        NSNumber* owner = entry[(__bridge NSString*)kCGWindowOwnerPID];
        NSNumber* layer = entry[(__bridge NSString*)kCGWindowLayer];
        NSNumber* windowNumber = entry[(__bridge NSString*)kCGWindowNumber];
        const bool ownIncluded = owner && owner.intValue == processId && windowNumber
            && includedWindowIds.contains(static_cast<CGWindowID>(windowNumber.unsignedIntValue));
        if (!owner || (owner.intValue == processId && !ownIncluded) || !layer || layer.intValue != 0) {
            continue;
        }

        CFDictionaryRef value = (__bridge CFDictionaryRef)entry[(__bridge NSString*)kCGWindowBounds];
        CGRect bounds;
        if (!value || !CGRectMakeWithDictionaryRepresentation(value, &bounds)) {
            continue;
        }
        const CGRect clipped = CGRectIntersection(bounds, display);
        if (!CGRectIsEmpty(clipped)) {
            windows.bounds.append(QRectF(clipped.origin.x - display.origin.x,
                                         clipped.origin.y - display.origin.y,
                                         clipped.size.width, clipped.size.height));
            windows.owners.append(owner.intValue);
        }
    }
    return windows;
}

QRectF elementBounds(pid_t owner, QPointF globalPosition)
{
    @autoreleasepool {
        AXUIElementRef application = AXUIElementCreateApplication(owner);
        if (!application) return {};
        AXUIElementSetMessagingTimeout(application, 0.15f);
        AXUIElementRef element = nullptr;
        const AXError found = AXUIElementCopyElementAtPosition(application, globalPosition.x(), globalPosition.y(), &element);
        CFRelease(application);
        if (found != kAXErrorSuccess || !element) return {};

        AXUIElementSetMessagingTimeout(element, 0.15f);
        NSArray<NSString*>* attributes = @[(__bridge NSString*)kAXPositionAttribute, (__bridge NSString*)kAXSizeAttribute];
        CFArrayRef values = nullptr;
        const AXError read = AXUIElementCopyMultipleAttributeValues(element, (__bridge CFArrayRef)attributes,
                                                                    kAXCopyMultipleAttributeOptionStopOnError, &values);
        CFRelease(element);
        if (!values) return {};
        CGPoint position{};
        CGSize size{};
        bool valid = false;
        if (read == kAXErrorSuccess && CFArrayGetCount(values) == 2) {
            const auto posValue = static_cast<AXValueRef>(CFArrayGetValueAtIndex(values, 0));
            const auto sizeValue = static_cast<AXValueRef>(CFArrayGetValueAtIndex(values, 1));
            valid = CFGetTypeID(posValue) == AXValueGetTypeID() && CFGetTypeID(sizeValue) == AXValueGetTypeID()
                && AXValueGetValue(posValue, kAXValueTypeCGPoint, &position)
                && AXValueGetValue(sizeValue, kAXValueTypeCGSize, &size);
        }
        CFRelease(values);
        return valid ? QRectF(position.x, position.y, size.width, size.height) : QRectF{};
    }
}

QList<QRectF> frontmostAppWindows()
{
    const pid_t active = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
    if (active <= 0 || active == getpid()) return {};
    const auto options = kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements;
    NSArray<NSDictionary*>* entries = CFBridgingRelease(CGWindowListCopyWindowInfo(options, kCGNullWindowID));
    QList<QRectF> result;
    for (NSDictionary* entry in entries) {
        NSNumber* owner = entry[(__bridge NSString*)kCGWindowOwnerPID];
        NSNumber* layer = entry[(__bridge NSString*)kCGWindowLayer];
        CFDictionaryRef value = (__bridge CFDictionaryRef)entry[(__bridge NSString*)kCGWindowBounds];
        CGRect bounds;
        if (!owner || owner.intValue != active || !layer || layer.intValue != 0 || !value
            || !CGRectMakeWithDictionaryRepresentation(value, &bounds) || CGRectIsEmpty(bounds)) continue;
        result.append(QRectF(bounds.origin.x, bounds.origin.y, bounds.size.width, bounds.size.height));
    }
    return result;
}

} // namespace

CaptureTarget focusedCaptureTarget()
{
    for (const QRectF& window : frontmostAppWindows()) {
        CaptureTarget target;
        for (auto* screen : QGuiApplication::screens()) {
            const QRectF visible = window.intersected(QRectF(screen->geometry()));
            if (visible.width() * visible.height() > target.region.width() * target.region.height()) {
                target = {screen, visible.translated(-screen->geometry().topLeft())};
            }
        }
        if (target.screen) return target;
    }
    return {};
}

bool excludeCaptureControls(QWidget& controls)
{
    controls.setProperty("zisnapExcludeFromRecording", true);
    return true;
}

void setScreenshotOverlayLevel(QWidget& overlay)
{
    // Qt's stay-on-top level can sit below another app's screenshot overlay.
    nativeWindow(overlay).level = NSPopUpMenuWindowLevel;
}

void installExternalAppFocusTracker()
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return;
    auto& state = rememberedForegroundApp();
    if (state.workspaceObserver) return;

    NSRunningApplication* active = NSWorkspace.sharedWorkspace.frontmostApplication;
    if (active && active.processIdentifier > 0 && active.processIdentifier != getpid()) {
        state.lastExternalApp = active;
    }

    state.workspaceObserver = [NSWorkspace.sharedWorkspace.notificationCenter
        addObserverForName:NSWorkspaceDidActivateApplicationNotification
                    object:nil
                     queue:NSOperationQueue.mainQueue
                usingBlock:^(NSNotification* notification) {
                    NSRunningApplication* activated = notification.userInfo[NSWorkspaceApplicationKey];
                    if (activated && activated.processIdentifier > 0 && activated.processIdentifier != getpid()) {
                        rememberedForegroundApp().lastExternalApp = activated;
                    }
                }];
}

void rememberForegroundAppBeforeCapture()
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return;
    auto& state = rememberedForegroundApp();
    ++state.generation;
    NSRunningApplication* active = NSWorkspace.sharedWorkspace.frontmostApplication;
    if (!active || active.processIdentifier <= 0 || active.processIdentifier == getpid()) {
        state.app = nil;
        return;
    }
    state.app = active;
    state.lastExternalApp = active;
}

void orderWindowsBelowRememberedApp(const QList<QWidget*>& ownWindows)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return;
    const auto& state = rememberedForegroundApp();
    if (!state.app || state.app.terminated) return;
    orderOwnWindowsBack(trackWidgets(ownWindows));
}

void restoreForegroundAppAfterCapture(const QList<QWidget*>& ownWindows)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return;
    auto& state = rememberedForegroundApp();
    NSRunningApplication* app = state.app;
    const uint64_t expectedGeneration = state.generation;
    state.app = nil;
    if (!app || app.terminated) return;
    restoreTargetApplication(app, ownWindows, expectedGeneration);
}

void orderWindowsBackOnMac(const QList<QWidget*>& ownWindows)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return;
    orderOwnWindowsBack(trackWidgets(ownWindows));
}

void restoreLastExternalAppOnMac(const QList<QWidget*>& ownWindows)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return;
    auto& state = rememberedForegroundApp();
    const uint64_t expectedGeneration = ++state.generation;
    NSRunningApplication* app = state.lastExternalApp;
    if (app && app.terminated) {
        state.lastExternalApp = nil;
        app = nil;
    }
    restoreTargetApplication(app, ownWindows, expectedGeneration);
}

void clearRememberedForegroundApp()
{
    auto& state = rememberedForegroundApp();
    ++state.generation;
    state.app = nil;
}

bool setWindowMouseThrough(QWidget& window, bool enabled)
{
    NSWindow* nsWindow = nativeWindow(window);
    if (!nsWindow) return false;
    [nsWindow setIgnoresMouseEvents:enabled ? YES : NO];
    return true;
}

void setWindowShadowEnabled(QWidget& window, bool enabled)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return;
    if (!window.testAttribute(Qt::WA_WState_Created)) return;
    NSWindow* nsWindow = nativeWindow(window);
    if (!nsWindow) return;
    [nsWindow setHasShadow:enabled ? YES : NO];
    [nsWindow invalidateShadow];
}

bool isForegroundAppFullscreen()
{
    const auto windows = frontmostAppWindows();
    if (windows.isEmpty()) return false;
    const QRectF window = windows.first();
    for (auto* screen : QGuiApplication::screens()) {
        const QRectF scr = screen->geometry();
        if (window.width() >= scr.width() - 2 && window.height() >= scr.height() - 2 && window.intersects(scr)) {
            return true;
        }
    }
    return false;
}

bool scrollCaptureTarget()
{
    if (!CGPreflightPostEventAccess()) return false;
    const auto event = CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitLine, 1, -1);
    if (!event) return false;
    CGEventPost(kCGHIDEventTap, event);
    CFRelease(event);
    return true;
}

bool requestWindowElementAccess()
{
    NSDictionary* options = @{(__bridge NSString*)kAXTrustedCheckOptionPrompt: @YES};
    return AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)options);
}

void captureScreen(QScreen& screen, QObject& context, bool findWindows,
                   std::function<void(ScreenCapture)> finished, bool findElements,
                   const QList<QWidget*>& includedOwnWindows)
{
    if (@available(macOS 14.0, *)) {
        const QPoint center = screen.geometry().center();
        CGDirectDisplayID displayId = 0;
        uint32_t displays = 0;
        if (CGGetDisplaysWithPoint(CGPointMake(center.x(), center.y()), 1, &displayId, &displays)
                != kCGErrorSuccess || displays == 0) {
            finished({.error = QStringLiteral("无法找到要截图的显示器。")});
            return;
        }

        QSet<CGWindowID> includedWindowIds;
        for (auto* window : includedOwnWindows) {
            if (!window) continue;
            if (NSWindow* nsWindow = nativeWindow(*window)) {
                includedWindowIds.insert(static_cast<CGWindowID>(nsWindow.windowNumber));
            }
        }
        const pid_t processId = getpid();
        const QPointer<QObject> recipient(&context);
        const auto deliver = [recipient, finished = std::move(finished)](ScreenCapture result) {
            dispatch_async(dispatch_get_main_queue(), ^{
                if (recipient) {
                    finished(result);
                }
            });
        };

        [SCShareableContent getShareableContentWithCompletionHandler:
            ^(SCShareableContent* content, NSError* contentError) {
                if (contentError || !content) {
                    deliver({.error = captureFailure(QStringLiteral("无法读取可截图的屏幕。"), contentError)});
                    return;
                }

                SCDisplay* target = nil;
                for (SCDisplay* display in content.displays) {
                    if (display.displayID == displayId) {
                        target = display;
                        break;
                    }
                }
                if (!target) {
                    deliver({.error = QStringLiteral("当前显示器已断开或无法截图。")});
                    return;
                }

                NSMutableArray<SCWindow*>* excludedWindows = [NSMutableArray array];
                for (SCWindow* candidate in content.windows) {
                    if (candidate.owningApplication.processID == processId
                        && !includedWindowIds.contains(candidate.windowID)) {
                        [excludedWindows addObject:candidate];
                    }
                }

                SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:target
                                                               excludingWindows:excludedWindows];
                SCStreamConfiguration* config = [[SCStreamConfiguration alloc] init];
                config.width = std::lround(filter.contentRect.size.width * filter.pointPixelScale);
                config.height = std::lround(filter.contentRect.size.height * filter.pointPixelScale);
                config.showsCursor = NO;
                const CGRect displayBounds = CGDisplayBounds(displayId);
                const auto windows = findWindows ? visibleWindows(displayBounds, processId, includedWindowIds) : VisibleWindows{};
                ElementLookup findElement;
                if (findElements && !windows.owners.isEmpty() && AXIsProcessTrusted()) {
                    const QPointF origin(displayBounds.origin.x, displayBounds.origin.y);
                    findElement = [owners = windows.owners, origin, processId](qsizetype window, QPointF position) -> QRectF {
                        if (window < 0 || window >= owners.size() || owners[window] == processId) return {};
                        return elementBounds(owners[window], position + origin).translated(-origin);
                    };
                }

                [SCScreenshotManager captureImageWithFilter:filter configuration:config
                    completionHandler:^(CGImageRef source, NSError* captureError) {
                        if (captureError || !source) {
                            deliver({.error = captureFailure(QStringLiteral("无法取得截图。"), captureError)});
                            return;
                        }

                        QImage image = MacImage::fromCGImage(source);
                        if (image.isNull()) {
                            deliver({.error = QStringLiteral("无法读取截图图像。")});
                            return;
                        }
                        image.setDevicePixelRatio(filter.pointPixelScale);
                        deliver({.image = std::move(image), .windows = windows.bounds, .findElement = findElement});
                    }];
            }];
    } else {
        finished({.error = QStringLiteral("区域截图需要 macOS 14 或更新版本。")});
    }
}
