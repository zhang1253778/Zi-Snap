#include "application_menu.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QMenu>
#include <QStyleHints>
#include <QSystemTrayIcon>
#include <QWidget>

#ifdef Q_OS_WIN
#include <QAbstractNativeEventFilter>
#include <QTimer>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <cwchar>
#endif

#include <utility>

namespace {

bool isTrayBackgroundDark()
{
#ifdef Q_OS_WIN
    DWORD value = 1;
    DWORD size = sizeof(value);
    const LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"SystemUsesLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &value,
        &size);
    if (status == ERROR_SUCCESS) return value == 0;
#endif
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
}

#ifdef Q_OS_WIN
class TaskbarThemeEventFilter final : public QAbstractNativeEventFilter
{
public:
    explicit TaskbarThemeEventFilter(std::function<void()> onChange)
        : onChange_(std::move(onChange))
    {
    }

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr*) override
    {
        if (eventType != "windows_generic_MSG" || !message) return false;
        const auto* msg = static_cast<const MSG*>(message);
        if (msg->message == WM_SETTINGCHANGE) {
            const auto* section = reinterpret_cast<const wchar_t*>(msg->lParam);
            if (!section || _wcsicmp(section, L"ImmersiveColorSet") == 0) {
                onChange_();
            }
        }
        return false;
    }

private:
    std::function<void()> onChange_;
};

class NativeWindowIcons final : public QObject
{
public:
    explicit NativeWindowIcons(QWidget* parent)
        : QObject(parent)
    {
    }

    ~NativeWindowIcons() override
    {
        clear();
    }

    void replace(HICON smallIcon, HICON bigIcon)
    {
        if (smallIcon) {
            if (small_) DestroyIcon(small_);
            small_ = smallIcon;
        }
        if (bigIcon) {
            if (big_) DestroyIcon(big_);
            big_ = bigIcon;
        }
    }

private:
    void clear()
    {
        if (small_) {
            DestroyIcon(small_);
            small_ = nullptr;
        }
        if (big_) {
            DestroyIcon(big_);
            big_ = nullptr;
        }
    }

    HICON small_ = nullptr;
    HICON big_ = nullptr;
};

int systemMetricForDpi(int index, UINT dpi)
{
    using GetSystemMetricsForDpiFn = int (WINAPI*)(int, UINT);
    static const auto fn = reinterpret_cast<GetSystemMetricsForDpiFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi"));
    if (fn) return fn(index, dpi);
    return GetSystemMetrics(index);
}

UINT windowDpi(HWND hwnd)
{
    using GetDpiForWindowFn = UINT (WINAPI*)(HWND);
    static const auto fn = reinterpret_cast<GetDpiForWindowFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    if (fn && hwnd) {
        const UINT dpi = fn(hwnd);
        if (dpi > 0) return dpi;
    }
    return 96;
}
#endif

} // namespace

struct ApplicationMenu::Native
{
    QMenu menu;
    QSystemTrayIcon tray;
    TrayIcons icons;
    bool active = false;
#ifdef Q_OS_WIN
    std::unique_ptr<TaskbarThemeEventFilter> themeFilter;
#endif

    void refreshIcon()
    {
        const bool dark = isTrayBackgroundDark();
        QIcon chosen;
        if (active) {
            chosen = dark ? icons.darkAccent : icons.lightAccent;
        }
        if (chosen.isNull()) {
            chosen = dark ? icons.dark : icons.light;
        }
        if (chosen.isNull()) {
            chosen = !icons.light.isNull() ? icons.light : icons.dark;
        }
        if (!chosen.isNull()) {
            tray.setIcon(chosen);
        }
        tray.setToolTip(active ? QStringLiteral("Zi-Snap · 正在录屏") : QStringLiteral("Zi-Snap"));
    }
};

ApplicationMenu::ApplicationMenu(TrayIcons icons, const std::function<void(QMenu&)>& populate,
                                 std::function<void(Activation)> activate)
    : native_(std::make_unique<Native>())
{
    native_->icons = std::move(icons);
    native_->menu.setObjectName(QStringLiteral("ziSnapTrayMenu"));
    populate(native_->menu);
    native_->refreshIcon();
    native_->tray.setContextMenu(&native_->menu);
    QObject::connect(&native_->tray, &QSystemTrayIcon::activated, &native_->tray,
                     [activate = std::move(activate)](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger) activate(Activation::Capture);
    });
    if (auto* hints = QGuiApplication::styleHints()) {
        QObject::connect(hints, &QStyleHints::colorSchemeChanged, &native_->tray,
                         [native = native_.get()](Qt::ColorScheme) { native->refreshIcon(); });
    }
#ifdef Q_OS_WIN
    if (auto* app = QCoreApplication::instance()) {
        native_->themeFilter = std::make_unique<TaskbarThemeEventFilter>([native = native_.get()] {
            QTimer::singleShot(0, &native->tray, [native] { native->refreshIcon(); });
        });
        app->installNativeEventFilter(native_->themeFilter.get());
    }
#endif
    native_->tray.show();
}

ApplicationMenu::~ApplicationMenu()
{
#ifdef Q_OS_WIN
    if (native_->themeFilter) {
        if (auto* app = QCoreApplication::instance()) {
            app->removeNativeEventFilter(native_->themeFilter.get());
        }
    }
#endif
}

bool ApplicationMenu::isAvailable() const { return QSystemTrayIcon::isSystemTrayAvailable(); }
bool ApplicationMenu::showSettingsAtStartup() const { return !isAvailable(); }

void ApplicationMenu::setActive(bool active)
{
    if (native_->active == active) return;
    native_->active = active;
    native_->refreshIcon();
}

void ApplicationMenu::setDockIconVisible(bool) {}
void ApplicationMenu::activateApplication() {}

void ApplicationMenu::bringWindowToFront(QWidget& window)
{
    if (window.isMinimized()) window.showNormal();
    else if (!window.isVisible()) window.show();
    window.raise();
    window.activateWindow();
}

void configureBundlePluginPath() {}

void configurePlatformApplication()
{
#ifdef Q_OS_WIN
    SetCurrentProcessExplicitAppUserModelID(L"io.github.zhang1253778.zisnap");
#endif
}

void applyNativeWindowChrome(QWidget& window, bool darkTitleBar)
{
#ifdef Q_OS_WIN
    if (!window.testAttribute(Qt::WA_WState_Created)) return;
    const HWND hwnd = reinterpret_cast<HWND>(window.winId());
    if (!hwnd) return;

    const BOOL dark = darkTitleBar ? TRUE : FALSE;
    constexpr DWORD kImmersiveDarkMode = 20;
    constexpr DWORD kImmersiveDarkModeLegacy = 19;
    if (FAILED(DwmSetWindowAttribute(hwnd, kImmersiveDarkMode, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(hwnd, kImmersiveDarkModeLegacy, &dark, sizeof(dark));
    }

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    constexpr WORD kAppIconResourceId = 101;
    const UINT dpi = windowDpi(hwnd);
    const int smallW = qMax(16, systemMetricForDpi(SM_CXSMICON, dpi));
    const int smallH = qMax(16, systemMetricForDpi(SM_CYSMICON, dpi));
    const int bigW = qMax(32, systemMetricForDpi(SM_CXICON, dpi));
    const int bigH = qMax(32, systemMetricForDpi(SM_CYICON, dpi));
    const auto loadSizedIcon = [instance](int width, int height) -> HICON {
        return reinterpret_cast<HICON>(LoadImageW(
            instance, MAKEINTRESOURCEW(kAppIconResourceId), IMAGE_ICON, width, height, LR_DEFAULTCOLOR));
    };
    HICON smallIcon = loadSizedIcon(smallW, smallH);
    HICON bigIcon = loadSizedIcon(bigW, bigH);
    if (smallIcon || bigIcon) {
        auto* holder = static_cast<NativeWindowIcons*>(window.findChild<QObject*>(
            QStringLiteral("ziSnapNativeWindowIcons"), Qt::FindDirectChildrenOnly));
        if (!holder) {
            holder = new NativeWindowIcons(&window);
            holder->setObjectName(QStringLiteral("ziSnapNativeWindowIcons"));
        }
        if (smallIcon) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
        if (bigIcon) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(bigIcon));
        holder->replace(smallIcon, bigIcon);
    }
#else
    Q_UNUSED(window);
    Q_UNUSED(darkTitleBar);
#endif
}

void flushClosedNativeWindows() {}

QString deployedPlatformPlugin()
{
#ifdef Q_OS_WIN
    return QStringLiteral("platforms/qwindows.dll");
#elif defined(Q_OS_LINUX)
    return QStringLiteral("platforms/libqxcb.so");
#else
    return {};
#endif
}
