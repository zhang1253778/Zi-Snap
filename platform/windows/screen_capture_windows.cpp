#include "platform/screen_capture.h"

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QPixmap>
#include <QScreen>
#include <QWidget>
#include <qt_windows.h>
#include <dwmapi.h>
#include <UIAutomation.h>
#include <wrl/client.h>

#include <utility>

namespace {

using Microsoft::WRL::ComPtr;

struct ComApartment
{
    const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};

QRectF elementBounds(HWND window, QPointF position)
{
    const ComApartment apartment;
    if (FAILED(apartment.result) || !IsWindow(window)) return {};

    ComPtr<IUIAutomation> automation;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(automation.GetAddressOf())))) return {};
    ComPtr<IUIAutomation2> timed;
    if (FAILED(automation.As(&timed))) return {};
    timed->put_ConnectionTimeout(80);
    timed->put_TransactionTimeout(80);

    ComPtr<IUIAutomationCacheRequest> cache;
    ComPtr<IUIAutomationCondition> controls;
    ComPtr<IUIAutomationElement> parent;
    if (FAILED(automation->CreateCacheRequest(cache.GetAddressOf()))
        || FAILED(automation->get_ControlViewCondition(controls.GetAddressOf()))
        || FAILED(cache->put_TreeFilter(controls.Get()))
        || FAILED(cache->put_TreeScope(static_cast<TreeScope>(TreeScope_Element | TreeScope_Children)))
        || FAILED(cache->AddProperty(UIA_BoundingRectanglePropertyId))
        || FAILED(cache->AddProperty(UIA_IsOffscreenPropertyId))
        || FAILED(automation->ElementFromHandle(window, parent.GetAddressOf()))) return {};

    QElapsedTimer timer;
    timer.start();
    QRectF result;
    for (int depth = 0; depth < 12 && timer.elapsed() < 180; ++depth) {
        ComPtr<IUIAutomationElement> snapshot;
        ComPtr<IUIAutomationElementArray> children;
        int count = 0;
        if (FAILED(parent->BuildUpdatedCache(cache.Get(), snapshot.GetAddressOf()))
            || FAILED(snapshot->GetCachedChildren(children.GetAddressOf())) || !children
            || FAILED(children->get_Length(&count))) break;

        ComPtr<IUIAutomationElement> matchingChild;
        QRectF matchingBounds;
        // Look at the topmost siblings first and keep the closest-sized hit in this layer.
        for (int i = count - 1; i >= 0 && i >= count - 512; --i) {
            ComPtr<IUIAutomationElement> child;
            BOOL offscreen = FALSE;
            RECT bounds{};
            if (FAILED(children->GetElement(i, child.GetAddressOf()))
                || FAILED(child->get_CachedIsOffscreen(&offscreen)) || offscreen
                || FAILED(child->get_CachedBoundingRectangle(&bounds))) continue;
            const QRectF rect(bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top);
            if (!rect.isEmpty() && rect.contains(position) && (matchingBounds.isEmpty()
                || rect.width() * rect.height() < matchingBounds.width() * matchingBounds.height())) {
                matchingChild = std::move(child);
                matchingBounds = rect;
            }
        }
        if (!matchingChild) break;
        parent = std::move(matchingChild);
        result = matchingBounds;
    }
    return result;
}

struct MonitorMatch { QString name; HMONITOR monitor = nullptr; };

BOOL CALLBACK matchMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM data)
{
    auto& match = *reinterpret_cast<MonitorMatch*>(data);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, reinterpret_cast<MONITORINFO*>(&info))
        || QString::fromWCharArray(info.szDevice) != match.name) return TRUE;
    match.monitor = monitor;
    return FALSE;
}

HMONITOR monitorFor(const QScreen& screen)
{
    MonitorMatch match{screen.name()};
    EnumDisplayMonitors(nullptr, nullptr, matchMonitor, reinterpret_cast<LPARAM>(&match));
    const auto center = screen.geometry().center();
    return match.monitor ? match.monitor : MonitorFromPoint(POINT{center.x(), center.y()}, MONITOR_DEFAULTTONULL);
}

QRect windowFrame(HWND window)
{
    RECT bounds{};
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds)))
        && !GetWindowRect(window, &bounds)) return {};
    return QRect(bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top);
}

QRect monitorFrame(HMONITOR monitor)
{
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, &info)) return {};
    const RECT bounds = info.rcMonitor;
    return QRect(bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top);
}

struct WindowScan
{
    QRect monitor;
    QSize logicalSize;
    QList<QRectF> windows;
    QList<HWND> handles;
};

BOOL CALLBACK appendWindow(HWND hwnd, LPARAM data)
{
    auto& scan = *reinterpret_cast<WindowScan*>(data);
    DWORD owner = 0;
    GetWindowThreadProcessId(hwnd, &owner);
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || owner == GetCurrentProcessId() ||
        hwnd == GetShellWindow() || (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
        return TRUE;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
        return TRUE;

    const QRect local = windowFrame(hwnd).intersected(scan.monitor).translated(-scan.monitor.topLeft());
    if (!local.isEmpty()) {
        const qreal sx = qreal(scan.logicalSize.width()) / scan.monitor.width();
        const qreal sy = qreal(scan.logicalSize.height()) / scan.monitor.height();
        scan.windows.append(QRectF(local.x() * sx, local.y() * sy, local.width() * sx, local.height() * sy));
        scan.handles.append(hwnd);
    }
    return TRUE;
}

} // namespace

CaptureTarget focusedCaptureTarget()
{
    HWND window = GetForegroundWindow();
    DWORD owner = 0;
    if (!window || !IsWindowVisible(window) || IsIconic(window) || window == GetShellWindow()) return {};
    GetWindowThreadProcessId(window, &owner);
    if (owner == GetCurrentProcessId()) return {};
    const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONULL);
    const QRect monitorBounds = monitorFrame(monitor);
    const QRect local = windowFrame(window).intersected(monitorBounds).translated(-monitorBounds.topLeft());
    if (local.isEmpty()) return {};
    for (auto* screen : QGuiApplication::screens()) {
        if (monitorFor(*screen) != monitor) continue;
        const qreal sx = qreal(screen->size().width()) / monitorBounds.width();
        const qreal sy = qreal(screen->size().height()) / monitorBounds.height();
        return {screen, QRectF(local.x() * sx, local.y() * sy, local.width() * sx, local.height() * sy)};
    }
    return {};
}

bool excludeCaptureControls(QWidget& controls)
{
    using GetVersion = LONG (WINAPI*)(OSVERSIONINFOW*);
    const auto version = reinterpret_cast<GetVersion>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    if (!version || version(&info) != 0 || info.dwBuildNumber < 19041) return false;
    return SetWindowDisplayAffinity(reinterpret_cast<HWND>(controls.winId()), 0x11) != FALSE;
}

bool scrollCaptureTarget()
{
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return false;
    const HWND window = WindowFromPoint(cursor);
    DWORD process = 0;
    if (!window || !GetWindowThreadProcessId(window, &process) || process == GetCurrentProcessId()) return false;
    return PostMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), MAKELPARAM(cursor.x, cursor.y)) != FALSE;
}

void captureScreen(QScreen& screen, QObject&, bool findWindows,
                   std::function<void(ScreenCapture)> finished, bool findElements)
{
    const QRect geometry = screen.geometry();
    const HMONITOR monitor = monitorFor(screen);
    WindowScan scan{monitorFrame(monitor), geometry.size()};
    if (findWindows && !scan.monitor.isEmpty()) EnumWindows(appendWindow, reinterpret_cast<LPARAM>(&scan));

    QImage image = screen.grabWindow(0).toImage();
    if (image.isNull()) {
        finished({.error = QStringLiteral("无法读取当前显示器，请重试。")});
        return;
    }
    image.setDevicePixelRatio(1);
    ElementLookup findElement;
    if (findElements && !scan.handles.isEmpty()) {
        const qreal sx = qreal(scan.logicalSize.width()) / scan.monitor.width();
        const qreal sy = qreal(scan.logicalSize.height()) / scan.monitor.height();
        findElement = [handles = std::move(scan.handles), origin = scan.monitor.topLeft(), sx, sy]
            (qsizetype window, QPointF position) {
                const QRectF bounds = elementBounds(handles[window], origin + QPointF(position.x() / sx, position.y() / sy));
                if (bounds.isEmpty()) return QRectF{};
                return QRectF((bounds.x() - origin.x()) * sx, (bounds.y() - origin.y()) * sy,
                              bounds.width() * sx, bounds.height() * sy);
            };
    }
    finished({.image = std::move(image), .windows = std::move(scan.windows), .findElement = std::move(findElement)});
}
