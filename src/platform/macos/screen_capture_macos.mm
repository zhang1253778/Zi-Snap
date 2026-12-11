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

NSWindow* nativeWindow(QWidget& widget)
{
    NSView* view = (__bridge NSView*)reinterpret_cast<void*>(widget.winId());
    return view.window;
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

VisibleWindows visibleWindows(CGRect display, pid_t processId)
{
    const auto options = kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements;
    NSArray<NSDictionary*>* entries = CFBridgingRelease(
        CGWindowListCopyWindowInfo(options, kCGNullWindowID));
    VisibleWindows windows;
    for (NSDictionary* entry in entries) {
        NSNumber* owner = entry[(__bridge NSString*)kCGWindowOwnerPID];
        NSNumber* layer = entry[(__bridge NSString*)kCGWindowLayer];
        if (!owner || owner.intValue == processId || !layer || layer.intValue != 0) {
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

} // namespace

CaptureTarget focusedCaptureTarget()
{
    const pid_t active = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
    if (active <= 0 || active == getpid()) return {};
    const auto options = kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements;
    NSArray<NSDictionary*>* entries = CFBridgingRelease(CGWindowListCopyWindowInfo(options, kCGNullWindowID));
    for (NSDictionary* entry in entries) {
        NSNumber* owner = entry[(__bridge NSString*)kCGWindowOwnerPID];
        NSNumber* layer = entry[(__bridge NSString*)kCGWindowLayer];
        CFDictionaryRef value = (__bridge CFDictionaryRef)entry[(__bridge NSString*)kCGWindowBounds];
        CGRect bounds;
        if (owner.intValue != active || !layer || layer.intValue != 0 || !value
            || !CGRectMakeWithDictionaryRepresentation(value, &bounds) || CGRectIsEmpty(bounds)) continue;

        const QRectF window(bounds.origin.x, bounds.origin.y, bounds.size.width, bounds.size.height);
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

bool excludeCaptureControls(QWidget&) { return true; }

void setScreenshotOverlayLevel(QWidget& overlay)
{
    // Qt's stay-on-top level can sit below another app's screenshot overlay.
    nativeWindow(overlay).level = NSPopUpMenuWindowLevel;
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
    const pid_t active = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
    if (active <= 0 || active == getpid()) return false;
    const auto options = kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements;
    NSArray<NSDictionary*>* entries = CFBridgingRelease(CGWindowListCopyWindowInfo(options, kCGNullWindowID));
    for (NSDictionary* entry in entries) {
        NSNumber* owner = entry[(__bridge NSString*)kCGWindowOwnerPID];
        NSNumber* layer = entry[(__bridge NSString*)kCGWindowLayer];
        CFDictionaryRef value = (__bridge CFDictionaryRef)entry[(__bridge NSString*)kCGWindowBounds];
        CGRect bounds;
        if (!owner || owner.intValue != active || !layer || layer.intValue != 0 || !value
            || !CGRectMakeWithDictionaryRepresentation(value, &bounds) || CGRectIsEmpty(bounds)) continue;
        const QRectF window(bounds.origin.x, bounds.origin.y, bounds.size.width, bounds.size.height);
        for (auto* screen : QGuiApplication::screens()) {
            const QRectF scr = screen->geometry();
            if (window.width() >= scr.width() - 2 && window.height() >= scr.height() - 2
                && window.intersects(scr)) {
                return true;
            }
        }
        return false;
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
            includedWindowIds.insert(static_cast<CGWindowID>(nativeWindow(*window).windowNumber));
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
                const auto windows = findWindows ? visibleWindows(displayBounds, processId) : VisibleWindows{};
                ElementLookup findElement;
                if (findElements && !windows.owners.isEmpty() && AXIsProcessTrusted()) {
                    const QPointF origin(displayBounds.origin.x, displayBounds.origin.y);
                    findElement = [owners = windows.owners, origin](qsizetype window, QPointF position) {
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
