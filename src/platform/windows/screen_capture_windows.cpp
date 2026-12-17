#include "platform/screen_capture.h"
#include "imaging/coordinate_mapper.h"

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
    bool available() const { return SUCCEEDED(result) || result == RPC_E_CHANGED_MODE; }
    ~ComApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};

QRectF elementBounds(HWND window, QPointF position)
{
    const ComApartment apartment;
    if (!apartment.available() || !IsWindow(window)) return {};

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
    if (match.monitor) return match.monitor;
    const qreal dpr = screen.devicePixelRatio() > 0 ? screen.devicePixelRatio() : 1.0;
    const auto center = screen.geometry().center();
    const POINT physical{qRound(center.x() * dpr), qRound(center.y() * dpr)};
    if (HMONITOR hit = MonitorFromPoint(physical, MONITOR_DEFAULTTONULL)) return hit;
    return MonitorFromPoint(POINT{center.x(), center.y()}, MONITOR_DEFAULTTONULL);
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
    QTransform toLogical;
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

    const QRect bounds = windowFrame(hwnd).intersected(scan.monitor);
    if (!bounds.isEmpty()) {
        scan.windows.append(scan.toLogical.mapRect(QRectF(bounds)));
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
    const QRect bounds = windowFrame(window).intersected(monitorBounds);
    if (bounds.isEmpty()) return {};
    for (auto* screen : QGuiApplication::screens()) {
        if (monitorFor(*screen) != monitor) continue;
        const auto toLogical = CoordinateMapper::between(monitorBounds, QRectF(QPointF(), screen->size()));
        return {screen, toLogical.mapRect(QRectF(bounds))};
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

bool setWindowMouseThrough(QWidget& window, bool enabled)
{
    const HWND hwnd = reinterpret_cast<HWND>(window.winId());
    if (!hwnd) return false;
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (enabled) ex |= (WS_EX_LAYERED | WS_EX_TRANSPARENT);
    else ex &= ~WS_EX_TRANSPARENT;
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    return true;
}

void setWindowShadowEnabled(QWidget&, bool) {}

bool isForegroundAppFullscreen()
{
    const HWND foreground = GetForegroundWindow();
    if (!foreground) return false;
    DWORD process = 0;
    if (!GetWindowThreadProcessId(foreground, &process) || process == GetCurrentProcessId()) return false;
    const QRect frame = windowFrame(foreground);
    const QRect monitor = monitorFrame(MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST));
    return !frame.isEmpty() && !monitor.isEmpty()
        && frame.width() >= monitor.width() - 2 && frame.height() >= monitor.height() - 2;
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
                   std::function<void(ScreenCapture)> finished, bool findElements, const QList<QWidget*>&)
{
    const QRect geometry = screen.geometry();
    const HMONITOR monitor = monitorFor(screen);
    WindowScan scan{monitorFrame(monitor)};
    if (findWindows && !scan.monitor.isEmpty()) {
        scan.toLogical = CoordinateMapper::between(scan.monitor, QRectF(QPointF(), geometry.size()));
        EnumWindows(appendWindow, reinterpret_cast<LPARAM>(&scan));
    }

    QImage image = screen.grabWindow(0).toImage();
    if (image.isNull()) {
        finished({.error = QStringLiteral("无法读取当前显示器，请重试。")});
        return;
    }
    ElementLookup findElement;
    if (findElements && !scan.handles.isEmpty()) {
        findElement = [handles = std::move(scan.handles), toLogical = scan.toLogical, toPhysical = scan.toLogical.inverted()]
            (qsizetype window, QPointF position) -> QRectF {
                if (window < 0 || window >= handles.size()) return {};
                const QRectF bounds = elementBounds(handles[window], toPhysical.map(position));
                return bounds.isEmpty() ? QRectF{} : toLogical.mapRect(bounds);
            };
    }
    finished({.image = std::move(image), .windows = std::move(scan.windows), .findElement = std::move(findElement)});
}
