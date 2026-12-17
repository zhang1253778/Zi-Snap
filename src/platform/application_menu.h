#pragma once

#include <QString>

#include <functional>
#include <memory>

class QIcon;
class QMenu;
class QWidget;

class ApplicationMenu final
{
public:
    enum class Activation { Capture, CaptureOrResume, Reopen };
    ApplicationMenu(const QIcon& icon, const std::function<void(QMenu&)>& populate,
                    std::function<void(Activation)> activate);
    ~ApplicationMenu();

    bool isAvailable() const;
    bool showSettingsAtStartup() const;
    void setDockIconVisible(bool visible);
    void activateApplication();
    void bringWindowToFront(QWidget& window);

private:
    struct Native;
    std::unique_ptr<Native> native_;
};

void configureBundlePluginPath();
QString deployedPlatformPlugin();
