#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "capture_session.h"
#include "global_shortcut.h"
#include "image_workspace.h"
#include "region_overlay.h"
#include "platform/screen_capture.h"
#include "settings_window.h"
#include "theme/snowair_icons.h"
#include "text_tools.h"

#include <QApplication>
#include <QBuffer>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QMenu>
#include <QMessageBox>
#include <QPluginLoader>
#include <QPointer>
#include <QScreen>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QUrl>

#include <array>
#include <cstdlib>
#include <optional>
#include <string_view>
#include <utility>

#ifdef Q_OS_MACOS
#include "macos/menu_bar_macos.h"
#include <Carbon/Carbon.h>
#include <mach-o/dyld.h>
#endif

namespace {

class ZiSnapApplication final : public QObject
{
public:
    ZiSnapApplication()
        : shortcuts_{GlobalShortcut([this] { startCapture(CaptureMode::Region); }),
                     GlobalShortcut([this] { startCapture(CaptureMode::FullScreen); }),
                     GlobalShortcut([this] { startCapture(CaptureMode::Repeat); }),
                     GlobalShortcut([this] { startCapture(CaptureMode::FocusedWindow); }),
                     GlobalShortcut([this] { startCapture(CaptureMode::Recording); }),
                     GlobalShortcut([this] { startCapture(CaptureMode::Demo); })},
          settings_(preferences_, [this](const CapturePreferences& next, SettingsWindow::Change change) {
                        return apply(next, change);
                    },
                    [this](CaptureMode mode) { startCapture(mode); },
                    [this](bool suspended) { suspendShortcuts(suspended); })
    {
        const auto icon = snowAirIcon(L'\ue636', 24, QColor("#34c759"));
        menu_.setObjectName(QStringLiteral("ziSnapTrayMenu"));
        populateMenu(menu_);
#ifdef Q_OS_MACOS
        menuBarIcon_.emplace(icon, menu_, [this] {
            if (!showRecordingControls()) startCapture();
        });
        trayAvailable_ = menuBarIcon_->isAvailable();
        dockMenu_.setObjectName(QStringLiteral("ziSnapDockMenu"));
        populateMenu(dockMenu_);
        dockMenu_.setAsDockMenu();
#else
        trayAvailable_ = QSystemTrayIcon::isSystemTrayAvailable();
        tray_.setIcon(icon);
        tray_.setToolTip(QStringLiteral("Zi-Snap"));
        tray_.setContextMenu(&menu_);
        connect(&tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
            if (reason == QSystemTrayIcon::Trigger) startCapture();
        });
        tray_.show();
#endif
        QApplication::setQuitOnLastWindowClosed(!trayAvailable_);

        captureTimeout_.setSingleShot(true);
        connect(&captureTimeout_, &QTimer::timeout, this, [this] {
            ++captureRequest_;
            capturing_ = false;
            showCaptureError(QStringLiteral("等待屏幕采集超时。请处理系统授权提示后再试。"));
        });

        for (int i = 0; i < captureModeCount; ++i) shortcuts_[i].setSequence(preferences_.shortcuts[i]);
        refreshShortcutStatus();

#ifdef Q_OS_MACOS
        QTimer::singleShot(0, this, [this] {
            AEGetEventHandler(kCoreEventClass, kAEReopenApplication, &previousReopen_, &previousRefcon_, false);
            reopenInstalled_ = AEInstallEventHandler(kCoreEventClass, kAEReopenApplication, reopenFromDock,
                                                      reinterpret_cast<SRefCon>(this), false) == noErr;
            showSettings();
        });
#else
        if (!trayAvailable_) showSettings();
#endif
    }

    ~ZiSnapApplication() override
    {
#ifdef Q_OS_MACOS
        if (reopenInstalled_ && AERemoveEventHandler(kCoreEventClass, kAEReopenApplication,
                                                     reopenFromDock, false) == noErr && previousReopen_) {
            AEInstallEventHandler(kCoreEventClass, kAEReopenApplication, previousReopen_, previousRefcon_, false);
        }
#endif
    }

private:
    void populateMenu(QMenu& menu)
    {
        menu.addAction(QStringLiteral("区域截图"), this, [this] { startCapture(); });
        menu.addAction(QStringLiteral("截取全屏"), this, [this] { startCapture(CaptureMode::FullScreen); });
        menu.addAction(QStringLiteral("重复截图"), this, [this] { startCapture(CaptureMode::Repeat); });
        menu.addAction(QStringLiteral("截取焦点窗口"), this, [this] {
            QTimer::singleShot(0, this, [this] { startCapture(CaptureMode::FocusedWindow); });
        });
        menu.addAction(QStringLiteral("滚动长截图"), this, [this] { startCapture(CaptureMode::Region, CaptureTool::Long); });
        menu.addAction(QStringLiteral("屏幕录制"), this, [this] { startCapture(CaptureMode::Recording); });
        menu.addAction(QStringLiteral("演示画布"), this, [this] { startCapture(CaptureMode::Demo); });
        menu.addSeparator();
        menu.addAction(QStringLiteral("图片编辑"), this, [] { showImageEditor(); });
        menu.addAction(QStringLiteral("快捷翻译"), this, [] { showTextTools(); });
        menu.addAction(QStringLiteral("截图历史"), this, [this] {
            showSettings();
            settings_.selectHistoryPage();
        });
        menu.addAction(QStringLiteral("打开截图目录"), this, [] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(screenshotDirectory()));
        });
        menu.addSeparator();
        menu.addAction(QStringLiteral("设置中心"), this, &ZiSnapApplication::showSettings);
        menu.addAction(QStringLiteral("退出"), qApp, &QApplication::quit);
    }

#ifdef Q_OS_MACOS
    static OSErr reopenFromDock(const AppleEvent*, AppleEvent*, SRefCon context)
    {
        auto* app = reinterpret_cast<ZiSnapApplication*>(context);
        QTimer::singleShot(0, app, [app] {
            if (!app->showRecordingControls()) app->showSettings();
        });
        return noErr;
    }
#endif

    SettingsWindow::ApplyResult apply(const CapturePreferences& next, SettingsWindow::Change change)
    {
        const bool updateShortcut = change == SettingsWindow::Change::Shortcut;
        std::array<QKeySequence, captureModeCount> previous;
        for (int i = 0; i < captureModeCount; ++i) previous[i] = shortcuts_[i].sequence();

        if (updateShortcut) {
            const bool retry = next.shortcuts == preferences_.shortcuts;
            for (int i = 0; i < captureModeCount; ++i) {
                if (next.shortcuts[i].isEmpty() && next.shortcuts[i] != preferences_.shortcuts[i]) {
                    shortcuts_[i].setSequence({});
                }
            }
            for (int i = 0; i < captureModeCount; ++i) {
                if (!retry && next.shortcuts[i] == preferences_.shortcuts[i]) continue;
                const auto result = shortcuts_[i].setSequence(next.shortcuts[i]);
                if (result == GlobalShortcut::Result::Applied) continue;

                restoreShortcuts(previous);
                if (result == GlobalShortcut::Result::Unsupported) {
                    return {QStringLiteral("请使用修饰键加字母、数字或空格，或选择 F1–F12。"), i};
                }
                return {QStringLiteral("无法注册 %1。它可能已被系统或其他应用占用。")
                            .arg(next.shortcuts[i].toString(QKeySequence::NativeText)), i};
            }
        }
        if (!next.save()) {
            if (updateShortcut) restoreShortcuts(previous);
            return {QStringLiteral("无法写入设置，请检查本机权限。")};
        }
        preferences_ = next;
        if (updateShortcut) refreshShortcutStatus();
        return {};
    }

    void restoreShortcuts(const std::array<QKeySequence, captureModeCount>& previous)
    {
        for (int i = 0; i < captureModeCount; ++i) {
            if (shortcuts_[i].sequence() != previous[i]) shortcuts_[i].setSequence({});
        }
        for (int i = 0; i < captureModeCount; ++i) shortcuts_[i].setSequence(previous[i]);
        refreshShortcutStatus();
    }

    void refreshShortcutStatus()
    {
        for (int i = 0; i < captureModeCount; ++i) {
            settings_.setShortcutAvailable(i, shortcuts_[i].sequence() == preferences_.shortcuts[i]);
        }
    }

    void suspendShortcuts(bool suspended)
    {
        for (int i = 0; i < captureModeCount; ++i) {
            shortcuts_[i].setSequence(suspended ? QKeySequence{} : preferences_.shortcuts[i]);
        }
        if (!suspended) refreshShortcutStatus();
    }

    void showSettings()
    {
        if (overlay_) {
            overlay_->close();
        } else if (capturing_) {
            ++captureRequest_;
            captureTimeout_.stop();
            capturing_ = false;
        }
        settings_.showNormal();
        settings_.raise();
        settings_.activateWindow();
    }

    void startCapture(CaptureMode mode = CaptureMode::Region, std::optional<CaptureTool> nextTool = {})
    {
        if (capturing_ || QApplication::activeModalWidget()) return;
        if (mode == CaptureMode::Recording && showRecordingControls()) return;
        if (mode == CaptureMode::Demo) {
            showDemo();
            return;
        }
        if (mode == CaptureMode::Recording) nextTool = CaptureTool::Record;
        CaptureTarget target;
        if (mode == CaptureMode::FocusedWindow) {
            target = focusedCaptureTarget();
            if (!target.screen) {
                showCaptureError(QStringLiteral("未找到可截图的前台窗口。请切换到目标应用后再试。"));
                return;
            }
        } else if (mode == CaptureMode::Repeat) {
            const auto stored = CapturePreferences::lastSelection();
            const auto region = stored.value(QStringLiteral("region")).toRectF();
            if (region.isEmpty()) {
                showCaptureError(QStringLiteral("还没有可重复的选区。请先完成一次复制或保存。"));
                return;
            }
            QList<QScreen*> matches;
            const QString serial = stored.value(QStringLiteral("serial")).toString();
            for (auto* display : QApplication::screens()) {
                if (display->name() != stored.value(QStringLiteral("screen")).toString()) continue;
                if (!serial.isEmpty() && display->serialNumber() != serial) continue;
                matches.append(display);
            }
            if (matches.size() > 1 && stored.contains(QStringLiteral("origin"))) {
                const auto origin = stored.value(QStringLiteral("origin")).toPoint();
                matches.removeIf([origin](const QScreen* display) { return display->geometry().topLeft() != origin; });
            }
            if (matches.size() == 1) {
                auto* display = matches.first();
                const auto clipped = region.intersected(QRectF(QPointF(), display->size()));
                if (clipped.width() >= 3 && clipped.height() >= 3) {
                    target = {display, clipped};
                }
            }
            if (!target.screen) {
                showCaptureError(QStringLiteral("上一次截图的显示器或选区已不可用。"));
                return;
            }
        } else {
            target.screen = QApplication::screenAt(QCursor::pos());
            if (target.screen && mode == CaptureMode::FullScreen) {
                target.region = QRectF(QPointF(), target.screen->size());
            }
        }
        const QPointer<QScreen> screen = target.screen;
        if (!screen) {
            showCaptureError(QStringLiteral("无法找到鼠标所在的显示器。"));
            return;
        }

        capturing_ = true;
        const auto request = ++captureRequest_;
        captureTimeout_.start(12000);
        if (trayAvailable_) settings_.hide();
        // Wait for the tray menu to close before reading the screen.
        QTimer::singleShot(100, this, [this, screen, initialRegion = target.region, request, nextTool] {
            if (request != captureRequest_) return;
            if (!screen) {
                captureTimeout_.stop();
                capturing_ = false;
                showCaptureError(QStringLiteral("显示器已断开，请重试。"));
                return;
            }

            captureScreen(*screen, *this, preferences_.snapToWindows,
                [this, screen, initialRegion, request, nextTool](ScreenCapture capture) {
                    if (request != captureRequest_) return;
                    captureTimeout_.stop();
                    if (capture.image.isNull() || !screen) {
                        capturing_ = false;
                        showCaptureError(capture.error.isEmpty()
                            ? QStringLiteral("显示器已断开，请重试。") : capture.error);
                        return;
                    }

                    const QPointer<ZiSnapApplication> owner(this);
                    auto* overlay = new RegionOverlay(*screen, std::move(capture.image),
                        std::move(capture.windows), preferences_, [owner] {
                            if (!owner) return;
                            owner->overlay_.clear();
                            owner->capturing_ = false;
                        }, std::move(capture.findElement));
                    overlay_ = overlay;
                    overlay->enableTools([owner](CaptureTool tool, QImage image, QRectF position) {
                        if (owner) owner->openCaptureTool(tool, std::move(image), position);
                    });
                    if (nextTool) overlay->selectForTool(*nextTool);
                    if (!initialRegion.isEmpty()) overlay->selectRegion(initialRegion);
                    overlay->show();
                    overlay->raise();
                    overlay->activateWindow();
                    overlay->setFocus();
                }, preferences_.snapToElements);
        });
    }

    void showDemo()
    {
        auto* screen = QApplication::screenAt(QCursor::pos());
        if (!screen) return;
        QImage image(screen->size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(preferences_.whiteboard ? QColor(Qt::white) : QColor(0, 0, 0, 1));
        capturing_ = true;
        if (trayAvailable_) settings_.hide();
        const QPointer<ZiSnapApplication> owner(this);
        auto* demo = new RegionOverlay(*screen, std::move(image), {}, preferences_, [owner] {
            if (owner) {
                owner->overlay_.clear();
                owner->capturing_ = false;
            }
        }, {}, true);
        overlay_ = demo;
        demo->show();
        demo->raise();
        demo->activateWindow();
    }

    bool showRecordingControls()
    {
        if (!recordingControls_) return false;
        recordingControls_->showNormal();
        recordingControls_->raise();
        recordingControls_->activateWindow();
        return true;
    }

    void openCaptureTool(CaptureTool tool, QImage image, QRectF position)
    {
        switch (tool) {
        case CaptureTool::Pin: showPinnedImage(std::move(image), position); break;
        case CaptureTool::Long: showCaptureSession(position, false, preferences_.recordFramesPerSecond); break;
        case CaptureTool::Record:
            if (!showRecordingControls()) recordingControls_ = showCaptureSession(position, true, preferences_.recordFramesPerSecond);
            break;
        case CaptureTool::Ocr: showTextTools(std::move(image), false); break;
        case CaptureTool::Translate: showTextTools(std::move(image)); break;
        case CaptureTool::Editor: showImageEditor(std::move(image)); break;
        }
    }

    void showCaptureError(const QString& error)
    {
        auto* dialog = new QMessageBox(QMessageBox::Warning, QStringLiteral("Zi-Snap 截图失败"),
                                       error, QMessageBox::Ok, settings_.isVisible() ? &settings_ : nullptr);
        dialog->setTextFormat(Qt::PlainText);
        dialog->setWindowModality(Qt::ApplicationModal);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->show();
        dialog->raise();
        dialog->activateWindow();
    }

    bool trayAvailable_ = false;
    bool capturing_ = false;
    quint64 captureRequest_ = 0;
    QTimer captureTimeout_;
    QPointer<RegionOverlay> overlay_;
    QPointer<QWidget> recordingControls_;
    CapturePreferences preferences_ = CapturePreferences::load();
    std::array<GlobalShortcut, captureModeCount> shortcuts_;
    SettingsWindow settings_;
    QMenu menu_;
#ifdef Q_OS_MACOS
    QMenu dockMenu_;
    AEEventHandlerUPP previousReopen_ = nullptr;
    SRefCon previousRefcon_ = 0;
    bool reopenInstalled_ = false;
    std::optional<MacMenuBarIcon> menuBarIcon_;
#else
    QSystemTrayIcon tray_;
#endif
};

#ifdef Q_OS_MACOS
void addBundlePluginPath()
{
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    QByteArray path(size, Qt::Uninitialized);
    if (_NSGetExecutablePath(path.data(), &size) == 0) {
        const QFileInfo executable(QFile::decodeName(path.constData()));
        QCoreApplication::addLibraryPath(executable.canonicalPath() + QStringLiteral("/../PlugIns"));
    }
}
#endif

int checkRuntime(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
#if defined(Q_OS_MACOS)
    const auto platformPlugin = QStringLiteral("platforms/libqcocoa.dylib");
#else
    const auto platformPlugin = QStringLiteral("platforms/qwindows.dll");
#endif
    QPluginLoader platform;
    for (const auto& path : QCoreApplication::libraryPaths()) {
        const auto file = QDir(path).filePath(platformPlugin);
        if (!QFile::exists(file)) continue;
        platform.setFileName(file);
        if (platform.load()) break;
    }
    if (!platform.isLoaded()) {
        qCritical("Could not load the Qt platform plugin: %s", qPrintable(platform.errorString()));
        return EXIT_FAILURE;
    }
#endif
    QImage sample(16, 16, QImage::Format_RGB32);
    sample.fill(Qt::white);
    QBuffer encoded;
    if (!encoded.open(QIODevice::WriteOnly) || !sample.save(&encoded, "JPEG")
        || QImage::fromData(encoded.data(), "JPEG").size() != sample.size()) {
        qCritical("The deployed JPEG image plugin could not encode and decode an image.");
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

} // namespace

int main(int argc, char* argv[])
{
#ifdef Q_OS_MACOS
    addBundlePluginPath();
#endif
    if (argc == 2 && std::string_view(argv[1]) == "--check-runtime") return checkRuntime(argc, argv);

    QApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("Zi-Snap"));
    app.setOrganizationDomain(QStringLiteral("zhang1253778.github.io"));
    app.setApplicationName(QStringLiteral("ZiSnap"));
    app.setApplicationVersion(QStringLiteral(ZISNAP_VERSION));
    app.setWindowIcon(snowAirIcon(L'\ue636', 48, QColor("#34c759")));
    ZiSnapApplication controller;
    return app.exec();
}
