#include "platform/screen_capture.h"
#include "clipboard_paste.h"
#include "config/perf_trace.h"

#include <QWidget>
#include "cg_image.h"

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <Carbon/Carbon.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <QGuiApplication>
#include <QMutex>
#include <QMutexLocker>
#include <QPointer>
#include <QScreen>
#include <QSet>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <utility>
#include <unistd.h>

namespace {

struct RememberedForegroundApp
{
    NSRunningApplication* app = nil;
    NSRunningApplication* lastExternalApp = nil;
    id workspaceObserver = nil;
    id resignActiveObserver = nil;
    uint64_t generation = 0;
    uint64_t externalFocusGeneration = 0;
    uint64_t parkGeneration = 0;
    QList<QPointer<QWidget>> parkedWindows;
};

RememberedForegroundApp& rememberedForegroundApp()
{
    static RememberedForegroundApp state;
    return state;
}

void trackExternalApplication(NSRunningApplication* app)
{
    const auto pid = app.processIdentifier;
    if (pid <= 0 || pid == getpid()) return;
    auto& state = rememberedForegroundApp();
    if (state.lastExternalApp.processIdentifier != pid) ++state.externalFocusGeneration;
    state.lastExternalApp = app;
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
    const auto& parked = rememberedForegroundApp().parkedWindows;
    for (const QPointer<QWidget>& widget : ownWindows) {
        if (!widget || !widget->isVisible() || widget->isMinimized()) continue;
        if (parked.contains(widget)) continue;
        if (!widget->testAttribute(Qt::WA_WState_Created)) continue;
        if (NSWindow* nsWindow = nativeWindow(*widget)) {
            // Cross-process relativeTo window numbers are ignored by macOS WindowServer;
            // orderBack: uses relativeTo:0 and reliably sends background windows behind other apps.
            [nsWindow orderBack:nil];
        }
    }
}

void unparkOwnWindowsBack()
{
    auto& state = rememberedForegroundApp();
    if (state.resignActiveObserver) {
        [NSNotificationCenter.defaultCenter removeObserver:state.resignActiveObserver];
        state.resignActiveObserver = nil;
    }
    ++state.parkGeneration;
    auto parked = std::exchange(state.parkedWindows, {});
    for (const QPointer<QWidget>& widget : parked) {
        if (!widget || !widget->isVisible() || widget->isMinimized()) continue;
        if (!widget->testAttribute(Qt::WA_WState_Created)) continue;
        if (NSWindow* nsWindow = nativeWindow(*widget)) {
            if (!nsWindow.isKeyWindow && !nsWindow.isMainWindow) {
                [nsWindow orderBack:nil];
            }
        }
    }
}

void parkOwnWindowsUntilResignActive(const QList<QPointer<QWidget>>& ownWindows)
{
    if (!NSApp || !NSApp.isActive || ownWindows.isEmpty()) return;
    auto& state = rememberedForegroundApp();
    if (state.resignActiveObserver) {
        [NSNotificationCenter.defaultCenter removeObserver:state.resignActiveObserver];
        state.resignActiveObserver = nil;
    }
    QList<QPointer<QWidget>> newlyParked;
    for (const QPointer<QWidget>& widget : ownWindows) {
        if (!widget || !widget->isVisible() || widget->isMinimized()) continue;
        if (!widget->testAttribute(Qt::WA_WState_Created)) continue;
        if (NSWindow* nsWindow = nativeWindow(*widget)) {
            // Temporarily order out background regular windows while the active key tool window
            // closes so AppKit cannot auto-promote them to the front during NSWindow -orderOut:.
            // Once NSApp resigns active, unparkOwnWindowsBack() orders them back at the bottom.
            [nsWindow orderOut:nil];
            newlyParked.append(widget);
        }
    }
    if (newlyParked.isEmpty()) return;
    for (const auto& widget : newlyParked) {
        if (!state.parkedWindows.contains(widget)) state.parkedWindows.append(widget);
    }
    const uint64_t expectedParkGeneration = ++state.parkGeneration;
    state.resignActiveObserver = [NSNotificationCenter.defaultCenter
        addObserverForName:NSApplicationDidResignActiveNotification
                    object:NSApp
                     queue:NSOperationQueue.mainQueue
                usingBlock:^(NSNotification*) {
                    if (rememberedForegroundApp().parkGeneration == expectedParkGeneration) {
                        unparkOwnWindowsBack();
                    }
                }];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(180 * NSEC_PER_MSEC)),
                   dispatch_get_main_queue(), ^{
        if (rememberedForegroundApp().parkGeneration == expectedParkGeneration) {
            unparkOwnWindowsBack();
        }
    });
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
    bool hasExcludedOwnWindows = false;
};

NSArray<NSDictionary*>* onScreenWindows()
{
    return CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
                                                       kCGNullWindowID));
}

bool hasVisibleExcludedOwnWindow(CGRect displayBounds, const QSet<CGWindowID>& includedWindowIds)
{
    if (!NSApp) return false;
    // Convert Quartz top-left displayBounds to AppKit bottom-left coordinates for intersection check.
    const CGFloat primaryHeight = CGDisplayBounds(CGMainDisplayID()).size.height;
    const NSRect appKitDisplay = NSMakeRect(
        displayBounds.origin.x,
        primaryHeight - (displayBounds.origin.y + displayBounds.size.height),
        displayBounds.size.width,
        displayBounds.size.height);
    for (NSWindow* win in NSApp.windows) {
        if (!win.isVisible || win.alphaValue <= 0.0) continue;
        if (win.level == NSStatusWindowLevel || win.level == 25) continue;
        NSString* cls = NSStringFromClass(win.class);
        if ([cls containsString:@"StatusBar"] || [cls containsString:@"MenuBar"] || [cls containsString:@"TUINSWindow"]) {
            continue;
        }
        const CGWindowID wid = static_cast<CGWindowID>(win.windowNumber);
        if (wid != 0 && includedWindowIds.contains(wid)) continue;
        if (!NSIsEmptyRect(NSIntersectionRect(win.frame, appKitDisplay))) {
            return true;
        }
    }
    return false;
}

VisibleWindows collectSnappingWindows(CGRect display, pid_t processId, const QSet<CGWindowID>& includedWindowIds)
{
    @autoreleasepool {
        VisibleWindows windows;
        for (NSDictionary* entry in onScreenWindows()) {
            NSNumber* owner = entry[(__bridge NSString*)kCGWindowOwnerPID];
            NSNumber* layer = entry[(__bridge NSString*)kCGWindowLayer];
            NSNumber* windowNumber = entry[(__bridge NSString*)kCGWindowNumber];
            if (!owner || !layer) continue;

            const bool isOwn = (owner.intValue == processId);
            const CGWindowID wid = windowNumber ? static_cast<CGWindowID>(windowNumber.unsignedIntValue) : 0;
            const bool ownIncluded = isOwn && windowNumber && includedWindowIds.contains(wid);

            CFDictionaryRef value = (__bridge CFDictionaryRef)entry[(__bridge NSString*)kCGWindowBounds];
            CGRect bounds;
            const bool hasBounds = value && CGRectMakeWithDictionaryRepresentation(value, &bounds);
            const CGRect clipped = hasBounds ? CGRectIntersection(bounds, display) : CGRectNull;

            if ((isOwn && !ownIncluded) || layer.intValue != 0 || !hasBounds) {
                continue;
            }
            if (!CGRectIsEmpty(clipped)) {
                windows.bounds.append(QRectF(clipped.origin.x - display.origin.x,
                                             clipped.origin.y - display.origin.y,
                                             clipped.size.width, clipped.size.height));
                windows.owners.append(owner.intValue);
            }
        }
        return windows;
    }
}

VisibleWindows scanOnScreenWindows(CGRect display, pid_t processId, const QSet<CGWindowID>& includedWindowIds,
                                   bool collectSnapping)
{
    VisibleWindows windows = collectSnapping
        ? collectSnappingWindows(display, processId, includedWindowIds)
        : VisibleWindows{};
    windows.hasExcludedOwnWindows = hasVisibleExcludedOwnWindow(display, includedWindowIds);
    return windows;
}

struct CachedDisplayEntry
{
    CGDirectDisplayID displayId = 0;
    CGRect bounds = CGRectZero;
    uint64_t generation = 0;
    SCDisplay* display API_AVAILABLE(macos(14.0)) = nil;
};

struct DisplayCache
{
    QMutex mutex;
    std::atomic<uint64_t> generation{1};
    bool callbackRegistered = false;
    QList<CachedDisplayEntry> entries;

    static void onDisplayReconfigured(CGDirectDisplayID, CGDisplayChangeSummaryFlags, void* userInfo)
    {
        auto* self = static_cast<DisplayCache*>(userInfo);
        self->generation.fetch_add(1, std::memory_order_relaxed);
    }

    static DisplayCache& instance()
    {
        static DisplayCache cache;
        return cache;
    }

    void ensureCallback()
    {
        const QMutexLocker lock(&mutex);
        if (callbackRegistered) return;
        CGDisplayRegisterReconfigurationCallback(&DisplayCache::onDisplayReconfigured, this);
        callbackRegistered = true;
    }

    API_AVAILABLE(macos(14.0))
    SCDisplay* find(CGDirectDisplayID displayId, CGRect bounds)
    {
        const uint64_t gen = generation.load(std::memory_order_relaxed);
        const QMutexLocker lock(&mutex);
        for (const auto& entry : entries) {
            if (entry.generation == gen && entry.displayId == displayId && CGRectEqualToRect(entry.bounds, bounds)) {
                return entry.display;
            }
        }
        return nil;
    }

    API_AVAILABLE(macos(14.0))
    void invalidate(CGDirectDisplayID displayId)
    {
        const QMutexLocker lock(&mutex);
        entries.removeIf([displayId](const CachedDisplayEntry& entry) {
            return entry.displayId == displayId;
        });
    }

    API_AVAILABLE(macos(14.0))
    void store(CGDirectDisplayID displayId, CGRect bounds, SCDisplay* display)
    {
        if (!display) return;
        const uint64_t gen = generation.load(std::memory_order_relaxed);
        const QMutexLocker lock(&mutex);
        entries.removeIf([gen, displayId](const CachedDisplayEntry& entry) {
            return entry.generation != gen || entry.displayId == displayId;
        });
        entries.append(CachedDisplayEntry{displayId, bounds, gen, display});
    }
};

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

NSArray<NSDictionary*>* visibleApplicationWindows(pid_t pid)
{
    auto* windows = [NSMutableArray<NSDictionary*> array];
    for (NSDictionary* entry in onScreenWindows()) {
        NSNumber* owner = entry[(__bridge NSString*)kCGWindowOwnerPID];
        NSNumber* layer = entry[(__bridge NSString*)kCGWindowLayer];
        if (owner && owner.intValue == pid && layer && layer.intValue == 0) [windows addObject:entry];
    }
    return windows;
}

QList<QRectF> frontmostAppWindows()
{
    const pid_t active = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
    if (active <= 0 || active == getpid()) return {};
    QList<QRectF> result;
    for (NSDictionary* entry in visibleApplicationWindows(active)) {
        CFDictionaryRef value = (__bridge CFDictionaryRef)entry[(__bridge NSString*)kCGWindowBounds];
        CGRect bounds;
        if (!value || !CGRectMakeWithDictionaryRepresentation(value, &bounds) || CGRectIsEmpty(bounds)) continue;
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

std::atomic<int> gScreenCapturePreflight{-1}; // -1 unknown, 0 denied, 1 granted

bool screenCapturePreflightGranted()
{
    const int cached = gScreenCapturePreflight.load(std::memory_order_acquire);
    if (cached == 1) return true;
    const bool granted = CGPreflightScreenCaptureAccess();
    gScreenCapturePreflight.store(granted ? 1 : 0, std::memory_order_release);
    return granted;
}

void prewarmScreenCaptureMetadata()
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return;
    // Warm read-only TCC preflight off main thread (zero UI, zero prompt, zero pixel capture).
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        const bool granted = CGPreflightScreenCaptureAccess();
        gScreenCapturePreflight.store(granted ? 1 : 0, std::memory_order_release);
        if (!granted) return;
        // macOS 15.2+ uses captureImageInRect directly on the fast path and does not need SCShareableContent prewarm.
        if (@available(macOS 15.2, *)) {
            PerfTrace::record("startup.sc_prewarm_done", 0, 1, "preflight_only");
            return;
        }
        if (@available(macOS 14.4, *)) {
            DisplayCache::instance().ensureCallback();
            [SCShareableContent getCurrentProcessShareableContentWithCompletionHandler:^(SCShareableContent* content, NSError* error) {
                @autoreleasepool {
                    if (error || !content) return;
                    for (SCDisplay* display in content.displays) {
                        const CGDirectDisplayID did = display.displayID;
                        DisplayCache::instance().store(did, CGDisplayBounds(did), display);
                    }
                    PerfTrace::record("startup.sc_prewarm_done", 0, static_cast<std::int64_t>(content.displays.count));
                }
            }];
        }
    });
}

void setScreenshotOverlayLevel(QWidget& overlay)
{
    // Qt's stay-on-top level can sit below another app's screenshot overlay.
    NSWindow* win = nativeWindow(overlay);
    win.level = NSPopUpMenuWindowLevel;
    win.animationBehavior = NSWindowAnimationBehaviorNone;
}

void activateScreenshotOverlay(QWidget& overlay)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa") || !NSApp) return;
    if (overlay.isHidden() || !overlay.testAttribute(Qt::WA_WState_Created)) return;
    NSView* view = (__bridge NSView*)reinterpret_cast<void*>(overlay.winId());
    NSWindow* nsWindow = view.window;
    if (!nsWindow) return;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [NSRunningApplication.currentApplication activateWithOptions:NSApplicationActivateIgnoringOtherApps];
#pragma clang diagnostic pop
    [nsWindow makeKeyAndOrderFront:nil];
    [nsWindow makeFirstResponder:view];
}

void installExternalAppFocusTracker()
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return;
    auto& state = rememberedForegroundApp();
    if (state.workspaceObserver) return;

    trackExternalApplication(NSWorkspace.sharedWorkspace.frontmostApplication);

    state.workspaceObserver = [NSWorkspace.sharedWorkspace.notificationCenter
        addObserverForName:NSWorkspaceDidActivateApplicationNotification
                    object:nil
                     queue:NSOperationQueue.mainQueue
                usingBlock:^(NSNotification* notification) {
                    trackExternalApplication(notification.userInfo[NSWorkspaceApplicationKey]);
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
    trackExternalApplication(active);
}

void orderWindowsBelowRememberedApp(const QList<QWidget*>& ownWindows)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return;
    const auto& state = rememberedForegroundApp();
    if (!state.app || state.app.terminated) return;
    orderOwnWindowsBack(trackWidgets(ownWindows));
}

void parkRegularWindowsForFocusHandoffOnMac(const QList<QWidget*>& ownWindows)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return;
    parkOwnWindowsUntilResignActive(trackWidgets(ownWindows));
}

void restoreForegroundAppAfterCapture(const QList<QWidget*>& ownWindows)
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return;
    auto& state = rememberedForegroundApp();
    NSRunningApplication* app = state.app;
    const uint64_t expectedGeneration = state.generation;
    state.app = nil;
    if (!app || app.terminated) return;
    const auto tracked = trackWidgets(ownWindows);
    parkOwnWindowsUntilResignActive(tracked);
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
    unparkOwnWindowsBack();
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

std::uint64_t clipboardSequenceNumber()
{
    return QGuiApplication::platformName() == QLatin1String("cocoa") ? NSPasteboard.generalPasteboard.changeCount : 0;
}

namespace {

id clipboardAccessibilityAttribute(id element, CFStringRef attribute)
{
    CFTypeRef value = nullptr;
    if (AXUIElementCopyAttributeValue((__bridge AXUIElementRef)element, attribute, &value) != kAXErrorSuccess) return nil;
    return CFBridgingRelease(value);
}

id focusedClipboardField(id application, pid_t pid)
{
    if (id field = clipboardAccessibilityAttribute(application, kAXFocusedUIElementAttribute)) return field;
    id system = CFBridgingRelease(AXUIElementCreateSystemWide());
    id field = clipboardAccessibilityAttribute(system, kAXFocusedUIElementAttribute);
    pid_t owner = 0;
    if (field && AXUIElementGetPid((__bridge AXUIElementRef)field, &owner) == kAXErrorSuccess && owner == pid) return field;
    return nil;
}

id focusedClipboardWindow(id application, pid_t pid)
{
    if (id window = clipboardAccessibilityAttribute(application, kAXFocusedWindowAttribute)) return window;
    if (id field = focusedClipboardField(application, pid)) return clipboardAccessibilityAttribute(field, kAXWindowAttribute);
    return nil;
}

CGWindowID frontClipboardWindowId(pid_t pid)
{
    NSDictionary* window = visibleApplicationWindows(pid).firstObject;
    return [window[(__bridge NSString*)kCGWindowNumber] unsignedIntValue];
}

} // namespace

ClipboardPasteTarget foregroundClipboardPasteTarget()
{
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return {};
    NSRunningApplication* app = NSWorkspace.sharedWorkspace.frontmostApplication;
    if (!app || app.processIdentifier == getpid()) return {};
    const auto pid = app.processIdentifier;
    trackExternalApplication(app);
    const auto focusGeneration = rememberedForegroundApp().externalFocusGeneration;
    const auto restore = [app, pid, focusGeneration] {
        if (rememberedForegroundApp().externalFocusGeneration != focusGeneration) return;
        NSRunningApplication* current = NSWorkspace.sharedWorkspace.frontmostApplication;
        if (!current || current.processIdentifier == getpid()
            || (current.processIdentifier == pid && NSApp.isActive && NSApp.keyWindow)) {
            activateRememberedApplication(app);
        }
    };
    using Result = ClipboardPasteResult;
    if (!CGPreflightPostEventAccess() || !hasWindowElementAccess()) return {restore, [] { return Result::AccessDenied; }};
    id accessibilityApp = CFBridgingRelease(AXUIElementCreateApplication(pid));
    AXUIElementSetMessagingTimeout((__bridge AXUIElementRef)accessibilityApp, 0.075f);
    id window = focusedClipboardWindow(accessibilityApp, pid);
    const auto windowId = frontClipboardWindowId(pid);
    if (!window && !windowId) return {restore, [] { return Result::NoTargetWindow; }};
    return {restore, [pid, app, accessibilityApp, window, windowId, focusGeneration] {
        if (app.terminated || rememberedForegroundApp().externalFocusGeneration != focusGeneration) return Result::TargetChanged;
        const auto frontmost = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
        if (!frontmost || frontmost == getpid()) return Result::WaitingForFocus;
        if (frontmost != pid) return Result::TargetChanged;
        // Some editors rebuild AX elements as focus returns. Use the original native window
        // as a fallback and let the verified application route Paste to its current caret.
        const bool sameAccessibilityWindow = window && [window isEqual:focusedClipboardWindow(accessibilityApp, pid)];
        const auto currentWindowId = !sameAccessibilityWindow && windowId ? frontClipboardWindowId(pid) : 0;
        if (!matchesClipboardPasteWindow(sameAccessibilityWindow, windowId, currentWindowId)) {
            return Result::WaitingForFocus;
        }
        if (NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier != pid) return Result::TargetChanged;
        constexpr auto modifiers = kCGEventFlagMaskCommand | kCGEventFlagMaskControl
            | kCGEventFlagMaskAlternate | kCGEventFlagMaskShift;
        if (CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState) & modifiers) return Result::WaitingForFocus;
        const auto down = CGEventCreateKeyboardEvent(nullptr, kVK_ANSI_V, true);
        const auto up = CGEventCreateKeyboardEvent(nullptr, kVK_ANSI_V, false);
        if (down && up) {
            CGEventSetFlags(down, kCGEventFlagMaskCommand);
            CGEventSetFlags(up, kCGEventFlagMaskCommand);
            CGEventPostToPid(pid, down);
            CGEventPostToPid(pid, up);
        }
        if (down) CFRelease(down);
        if (up) CFRelease(up);
        return down && up ? Result::Sent : Result::Unavailable;
    }};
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

bool hasWindowElementAccess()
{
    return AXIsProcessTrusted();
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
        const std::uint64_t req = PerfTrace::activeCaptureRequest();
        const CGRect displayBounds = CGDisplayBounds(displayId);
        const QPointer<QObject> recipient(&context);
        const auto deliver = [recipient, req, finished = std::move(finished)](ScreenCapture result) {
            PerfTrace::record("T4.main_queue_enqueue", req);
            dispatch_async(dispatch_get_main_queue(), ^{
                PerfTrace::record("T4.main_queue_run", req);
                if (recipient) {
                    finished(result);
                }
            });
        };

        const auto makeElementLookup = [displayBounds, processId, findElements](const VisibleWindows& windows) -> ElementLookup {
            if (!findElements || windows.owners.isEmpty()) return {};
            const QPointF origin(displayBounds.origin.x, displayBounds.origin.y);
            return [owners = windows.owners, origin, processId](qsizetype window, QPointF position) -> QRectF {
                if (window < 0 || window >= owners.size() || owners[window] == processId) return {};
                if (!hasWindowElementAccess()) return {};
                return elementBounds(owners[window], position + origin).translated(-origin);
            };
        };

        const auto runScreenshot = [deliver, req, displayId, makeElementLookup](
            SCDisplay* target, NSArray<SCWindow*>* excludedWindows, VisibleWindows windows,
            std::function<void()> onCacheRetry) {
            SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:target
                                                           excludingWindows:excludedWindows];
            SCStreamConfiguration* config = [[SCStreamConfiguration alloc] init];
            const qreal pointPixelScale = filter.pointPixelScale;
            config.width = std::lround(filter.contentRect.size.width * pointPixelScale);
            config.height = std::lround(filter.contentRect.size.height * pointPixelScale);
            config.showsCursor = NO;
            config.pixelFormat = kCVPixelFormatType_32BGRA;
            config.colorSpaceName = kCGColorSpaceSRGB;
            PerfTrace::record("T2.filter_end", req);

            ElementLookup findElement = makeElementLookup(windows);

            PerfTrace::record("T3.shot_begin", req, 0, "sample_buffer");
            [SCScreenshotManager captureSampleBufferWithFilter:filter configuration:config
                completionHandler:^(CMSampleBufferRef sampleBuffer, NSError* captureError) {
                    @autoreleasepool {
                        PerfTrace::record("T3.shot_end", req);
                        CVImageBufferRef pixelBuffer = sampleBuffer ? CMSampleBufferGetImageBuffer(sampleBuffer) : nullptr;
                        if (captureError || !pixelBuffer) {
                            const bool userDeclined = captureError
                                && [captureError.domain isEqualToString:SCStreamErrorDomain]
                                && captureError.code == SCStreamErrorUserDeclined;
                            if (userDeclined) {
                                gScreenCapturePreflight.store(0, std::memory_order_release);
                            }
                            if (!userDeclined && onCacheRetry) {
                                PerfTrace::record("T2.shareable_retry", req);
                                DisplayCache::instance().invalidate(displayId);
                                onCacheRetry();
                                return;
                            }
                            deliver({.error = captureFailure(QStringLiteral("无法取得截图。"), captureError)});
                            return;
                        }

                        PerfTrace::record("T4.from_cgimage_begin", req);
                        QImage image = MacImage::fromPixelBuffer(pixelBuffer);
                        PerfTrace::record("T4.from_cgimage_end", req, image.isNull() ? 0 : image.sizeInBytes());
                        if (image.isNull()) {
                            deliver({.error = QStringLiteral("无法读取截图图像。")});
                            return;
                        }
                        image.setDevicePixelRatio(pointPixelScale);
                        deliver({.image = std::move(image), .windows = windows.bounds, .findElement = findElement});
                    }
                }];
        };

        DisplayCache::instance().ensureCallback();
        const uint64_t displayGeneration = DisplayCache::instance().generation.load(std::memory_order_relaxed);
        const bool hasExcludedOwn = hasVisibleExcludedOwnWindow(displayBounds, includedWindowIds);
        const bool preflightGranted = screenCapturePreflightGranted();

        const auto queryShareableAndCapture = [deliver, req, displayId, displayBounds, processId,
                                               includedWindowIds, runScreenshot](VisibleWindows scanned) {
            const auto handleContent = ^(SCShareableContent* content, NSError* contentError) {
                @autoreleasepool {
                    PerfTrace::record("T2.shareable_end", req);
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

                    DisplayCache::instance().store(displayId, displayBounds, target);

                    NSMutableArray<SCWindow*>* excludedWindows = [NSMutableArray array];
                    for (SCWindow* candidate in content.windows) {
                        if (candidate.owningApplication.processID == processId
                            && !includedWindowIds.contains(candidate.windowID)) {
                            [excludedWindows addObject:candidate];
                        }
                    }
                    runScreenshot(target, excludedWindows, scanned, {});
                }
            };

            PerfTrace::record("T2.shareable_begin", req, 0, "cache_miss");
            if (@available(macOS 14.4, *)) {
                if (gScreenCapturePreflight.load(std::memory_order_acquire) == 1) {
                    [SCShareableContent getCurrentProcessShareableContentWithCompletionHandler:handleContent];
                    return;
                }
            }
            [SCShareableContent getShareableContentExcludingDesktopWindows:YES
                                                       onScreenWindowsOnly:YES
                                                         completionHandler:handleContent];
        };

        // Fast path A (macOS 15.2+): when Screen Recording access is already granted and no own
        // windows need exclusion, captureImageInRect avoids SCShareableContent enumeration and
        // stream filter setup entirely (~12 ms vs ~38-80 ms). Window snapping scan runs in
        // parallel with the asynchronous capture so it adds ~0 ms to the critical path.
        if (@available(macOS 15.2, *)) {
            if (preflightGranted && !hasExcludedOwn) {
                const qreal fallbackDpr = screen.devicePixelRatio() > 0.0 ? screen.devicePixelRatio() : 1.0;
                auto scannedSlot = std::make_shared<VisibleWindows>();
                dispatch_group_t scanGroup = dispatch_group_create();
                if (findWindows) {
                    dispatch_group_async(scanGroup, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                        @autoreleasepool {
                            PerfTrace::record("T2.windows_begin", req);
                            VisibleWindows result = collectSnappingWindows(displayBounds, processId, includedWindowIds);
                            if (DisplayCache::instance().generation.load(std::memory_order_relaxed) == displayGeneration) {
                                *scannedSlot = std::move(result);
                            }
                            PerfTrace::record("T2.windows_end", req, static_cast<std::int64_t>(scannedSlot->bounds.size()));
                        }
                    });
                } else {
                    PerfTrace::record("T2.windows_begin", req);
                    PerfTrace::record("T2.windows_end", req, 0);
                }

                PerfTrace::record("T2.shareable_begin", req, 0, "direct_rect");
                PerfTrace::record("T2.shareable_end", req, 0, "direct_rect");
                PerfTrace::record("T2.filter_end", req, 0, "direct_rect");
                PerfTrace::record("T3.shot_begin", req, 0, "image_rect15");
                [SCScreenshotManager captureImageInRect:displayBounds
                    completionHandler:^(CGImageRef cgImage, NSError* captureError) {
                        @autoreleasepool {
                            PerfTrace::record("T3.shot_end", req, 0, "image_rect15");
                            dispatch_group_wait(scanGroup, DISPATCH_TIME_FOREVER);
                            if (captureError || !cgImage) {
                                if (cgImage) CGImageRelease(cgImage);
                                const bool userDeclined = captureError
                                    && [captureError.domain isEqualToString:SCStreamErrorDomain]
                                    && captureError.code == SCStreamErrorUserDeclined;
                                if (userDeclined) {
                                    gScreenCapturePreflight.store(0, std::memory_order_release);
                                }
                                if (!userDeclined) {
                                    PerfTrace::record("T2.shareable_retry", req);
                                    queryShareableAndCapture(*scannedSlot);
                                    return;
                                }
                                deliver({.error = captureFailure(QStringLiteral("无法取得截图。"), captureError)});
                                return;
                            }
                            PerfTrace::record("T4.from_cgimage_begin", req);
                            QImage image = MacImage::fromCGImage(cgImage);
                            // captureImageInRect: transfers a +1 CGImageRef (IOSurface-backed) that
                            // ScreenCaptureKit does not release after invoking the completionHandler.
                            CGImageRelease(cgImage);
                            PerfTrace::record("T4.from_cgimage_end", req, image.isNull() ? 0 : image.sizeInBytes());
                            if (image.isNull()) {
                                deliver({.error = QStringLiteral("无法读取截图图像。")});
                                return;
                            }
                            const qreal scale = displayBounds.size.width > 0.0
                                ? qreal(image.width()) / qreal(displayBounds.size.width)
                                : fallbackDpr;
                            image.setDevicePixelRatio(scale > 0.0 ? scale : fallbackDpr);
                            ElementLookup findElement = makeElementLookup(*scannedSlot);
                            deliver({.image = std::move(image), .windows = scannedSlot->bounds, .findElement = std::move(findElement)});
                        }
                    }];
                return;
            }
        }

        PerfTrace::record("T2.windows_begin", req);
        auto scanned = scanOnScreenWindows(displayBounds, processId, includedWindowIds, findWindows);
        scanned.hasExcludedOwnWindows = hasExcludedOwn;
        PerfTrace::record("T2.windows_end", req, static_cast<std::int64_t>(scanned.bounds.size()));

        // Fast path B (macOS 14.0-15.1): reuse stable SCDisplay descriptor when Screen Recording
        // access is granted and live window scan confirms no own windows require exclusion.
        if (preflightGranted && !hasExcludedOwn) {
            if (SCDisplay* cachedDisplay = DisplayCache::instance().find(displayId, displayBounds)) {
                PerfTrace::record("T2.shareable_begin", req, 0, "cache_hit");
                PerfTrace::record("T2.shareable_end", req, 0, "cache_hit");
                runScreenshot(cachedDisplay, @[], scanned, [queryShareableAndCapture, scanned]() {
                    queryShareableAndCapture(scanned);
                });
                return;
            }
        }

        queryShareableAndCapture(std::move(scanned));
    } else {
        finished({.error = QStringLiteral("区域截图需要 macOS 14 或更新版本。")});
    }
}
