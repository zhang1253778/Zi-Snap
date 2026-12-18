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
