#include "application_menu.h"

#include <QMenu>
#include <QSystemTrayIcon>

#include <utility>

struct ApplicationMenu::Native
{
    QMenu menu;
    QSystemTrayIcon tray;
};

ApplicationMenu::ApplicationMenu(const QIcon& icon, const std::function<void(QMenu&)>& populate,
                                 std::function<void(Activation)> activate)
    : native_(std::make_unique<Native>())
{
    native_->menu.setObjectName(QStringLiteral("ziSnapTrayMenu"));
    populate(native_->menu);
    native_->tray.setIcon(icon);
    native_->tray.setToolTip(QStringLiteral("Zi-Snap"));
    native_->tray.setContextMenu(&native_->menu);
    QObject::connect(&native_->tray, &QSystemTrayIcon::activated, &native_->tray,
                     [activate = std::move(activate)](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger) activate(Activation::Capture);
    });
    native_->tray.show();
}

ApplicationMenu::~ApplicationMenu() = default;

bool ApplicationMenu::isAvailable() const { return QSystemTrayIcon::isSystemTrayAvailable(); }
bool ApplicationMenu::showSettingsAtStartup() const { return !isAvailable(); }

void configureBundlePluginPath() {}

QString deployedPlatformPlugin()
{
#ifdef Q_OS_WIN
    return QStringLiteral("platforms/qwindows.dll");
#else
    return {};
#endif
}
