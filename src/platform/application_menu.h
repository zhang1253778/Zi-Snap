#pragma once

#include <QIcon>
#include <QString>

#include <functional>
#include <memory>

class QMenu;
class QWidget;

class ApplicationMenu final
{
public:
    enum class Activation { Capture, CaptureOrResume, Reopen };
    struct TrayIcons
    {
        QIcon light;
        QIcon dark;
        QIcon lightAccent;
        QIcon darkAccent;
        QIcon macTemplate;
    };

    ApplicationMenu(TrayIcons icons, const std::function<void(QMenu&)>& populate,
                    std::function<void(Activation)> activate);
    ~ApplicationMenu();

    bool isAvailable() const;
    bool showSettingsAtStartup() const;
    void setActive(bool active);
    void setDockIconVisible(bool visible);
    void activateApplication();
    void bringWindowToFront(QWidget& window);

private:
    struct Native;
    std::unique_ptr<Native> native_;
};

void configureBundlePluginPath();
void configurePlatformApplication();
void applyNativeWindowChrome(QWidget& window, bool darkTitleBar);
QString deployedPlatformPlugin();
