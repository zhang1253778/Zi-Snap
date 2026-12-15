#include "application_menu.h"
#include "clipboard_monitor.h"
#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "config/clipboard_history.h"
#include "capture/capture_session.h"
#include "global_shortcut.h"
#include "editor/image_workspace.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "capture/long_capture.h"
#include "overlay/region_overlay.h"
#include "platform/screen_capture.h"
#include "settings/settings_window.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QBuffer>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QMenu>
#include <QMessageBox>
#include <QPluginLoader>
#include <QPointer>
#include <QScreen>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <array>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace {

class ZiSnapApplication final : public QObject
{
public:
    explicit ZiSnapApplication(QApplication& app)
        : themes_(app, preferences_.theme),
          settings_(themes_, clipboardHistory_, preferences_, [this](const CapturePreferences& next, SettingsWindow::Change change) {
                        return apply(next, change);
                    },
                    [this](ActionId action) { runAction(action, true); },
                    [this](bool suspended) { suspendShortcuts(suspended); })
    {
        for (const auto kind : CaptureOutput::kinds) pruneSavedCaptures(kind, preferences_.output(kind).retentionDays);
        updateClipboardMonitor();
        const auto icon = snowAirIcon(SnowAirIcon::Logo, 24, QColor("#34c759"));
        applicationMenu_.emplace(icon, [this](QMenu& menu) { populateMenu(menu); }, [this](ApplicationMenu::Activation action) {
            using Activation = ApplicationMenu::Activation;
            if (action != Activation::Capture && showRecordingControls()) return;
            if (action == Activation::Reopen) showSettings();
            else startCapture(ActionId::Region, true);
        });
        trayAvailable_ = applicationMenu_->isAvailable();
        QApplication::setQuitOnLastWindowClosed(!trayAvailable_);

        captureTimeout_.setSingleShot(true);
        connect(&captureTimeout_, &QTimer::timeout, this, [this] {
            ++captureRequest_;
            capturing_ = false;
            showCaptureError(QStringLiteral("等待屏幕采集超时。请处理系统授权提示后再试。"));
        });

        for (const auto& action : ActionRegistry::actions()) {
            if (!action.supportsGlobalShortcut()) continue;
            const int index = int(action.id);
            shortcuts_[index].emplace([this, id = action.id] {
                if (preferences_.pauseHotkeyInFullscreen && isForegroundAppFullscreen()) return;
                runAction(id, false);
            });
            shortcuts_[index]->setSequence(preferences_.shortcuts[index]);
        }
        refreshShortcutStatus();

        if (applicationMenu_->showSettingsAtStartup()) QTimer::singleShot(0, this, &ZiSnapApplication::showSettings);
    }

private:
    void populateMenu(QMenu& menu)
    {
        auto group = ActionRegistry::actions().front().menuGroup;
        for (const auto& action : ActionRegistry::actions()) {
            if (action.menuGroup != group) menu.addSeparator();
            group = action.menuGroup;
            auto* item = menu.addAction(action.name, this, [this, id = action.id] { runAction(id, true); });
            if (action.supportsGlobalShortcut()) {
                const auto& seq = preferences_.shortcuts[int(action.id)];
                if (!seq.isEmpty()) {
                    item->setShortcut(seq);
                    item->setShortcutVisibleInContextMenu(true);
                }
            }
        }
    }

    void runAction(ActionId id, bool fromUi = true)
    {
        switch (id) {
        case ActionId::Region:
        case ActionId::FullScreen:
        case ActionId::Repeat:
        case ActionId::Recording:
        case ActionId::Demo:
        case ActionId::LongCapture:
            startCapture(id, fromUi);
            break;
        case ActionId::FocusedWindow:
            QTimer::singleShot(0, this, [this, fromUi] { startCapture(ActionId::FocusedWindow, fromUi); });
            break;
        case ActionId::ImageEditor: showImageEditor(); break;
        case ActionId::QuickTranslate:
            settings_.selectTranslationPage();
            presentSettings();
            break;
        case ActionId::History:
            showSettings();
            settings_.selectHistoryPage();
            break;
        case ActionId::OpenDirectory:
            QDesktopServices::openUrl(QUrl::fromLocalFile(screenshotDirectory()));
            break;
        case ActionId::Settings: showSettings(); break;
        case ActionId::Quit: QApplication::quit(); break;
        case ActionId::Count: Q_UNREACHABLE();
        }
    }

    SettingsWindow::ApplyResult apply(const CapturePreferences& next, SettingsWindow::Change change)
    {
        const bool updateShortcut = change == SettingsWindow::Change::Shortcut;
        GlobalShortcutSequences previous;
        for (int i = 0; i < globalShortcutCount; ++i) previous[i] = shortcuts_[i]->sequence();

        if (updateShortcut) {
            const bool retry = next.shortcuts == preferences_.shortcuts;
            for (int i = 0; i < globalShortcutCount; ++i) {
                if (next.shortcuts[i].isEmpty() && next.shortcuts[i] != preferences_.shortcuts[i]) {
                    shortcuts_[i]->setSequence({});
                }
            }
            for (int i = 0; i < globalShortcutCount; ++i) {
                if (!retry && next.shortcuts[i] == preferences_.shortcuts[i]) continue;
                const auto result = shortcuts_[i]->setSequence(next.shortcuts[i]);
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
        updateClipboardMonitor();
        themes_.setPreference(preferences_.theme);
        if (updateShortcut) refreshShortcutStatus();
        return {};
    }

    void updateClipboardMonitor()
    {
        if (preferences_.clipboardHistoryEnabled == bool(clipboardMonitor_)) return;
        clipboardMonitor_ = preferences_.clipboardHistoryEnabled ? monitorClipboard(clipboardHistory_) : nullptr;
    }

    void restoreShortcuts(const GlobalShortcutSequences& previous)
    {
        for (int i = 0; i < globalShortcutCount; ++i) {
            if (shortcuts_[i]->sequence() != previous[i]) shortcuts_[i]->setSequence({});
        }
        for (int i = 0; i < globalShortcutCount; ++i) shortcuts_[i]->setSequence(previous[i]);
        refreshShortcutStatus();
    }

    void refreshShortcutStatus()
    {
        for (int i = 0; i < globalShortcutCount; ++i) {
            settings_.setShortcutAvailable(i, shortcuts_[i]->sequence() == preferences_.shortcuts[i]);
        }
    }

    void suspendShortcuts(bool suspended)
    {
        for (int i = 0; i < globalShortcutCount; ++i) {
            shortcuts_[i]->setSequence(suspended ? QKeySequence{} : preferences_.shortcuts[i]);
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
        presentSettings();
    }

    void presentSettings()
    {
        settings_.showNormal();
        settings_.raise();
        settings_.activateWindow();
    }

    CaptureTarget resolveRepeatTarget() const
    {
        const auto stored = CapturePreferences::lastSelection();
        const auto region = stored.value(QStringLiteral("region")).toRectF();
        if (region.isEmpty()) return {};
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
        if (matches.size() != 1) return {};
        auto* display = matches.first();
        const auto clipped = region.intersected(QRectF(QPointF(), display->size()));
        if (clipped.width() < 3 || clipped.height() < 3) return {};
        return {display, clipped};
    }

    CaptureTarget resolveCaptureTarget(ActionId mode, QString& error) const
    {
        if (mode == ActionId::FocusedWindow) {
            const auto target = focusedCaptureTarget();
            if (!target.screen) error = QStringLiteral("未找到可截图的前台窗口。请切换到目标应用后再试。");
            return target;
        }
        if (mode == ActionId::Repeat) {
            if (CapturePreferences::lastSelection().value(QStringLiteral("region")).toRectF().isEmpty()) {
                error = QStringLiteral("还没有可重复的选区。请先完成一次复制或保存。");
                return {};
            }
            const auto target = resolveRepeatTarget();
            if (!target.screen) error = QStringLiteral("上一次截图的显示器或选区已不可用。");
            return target;
        }
        CaptureTarget target{QApplication::screenAt(QCursor::pos()), {}};
        if (!target.screen) {
            error = QStringLiteral("无法找到鼠标所在的显示器。");
            return {};
        }
        if (mode == ActionId::FullScreen) target.region = QRectF(QPointF(), target.screen->size());
        return target;
    }

    void finishSilentCapture(QScreen& screen, QRectF initialRegion, const QImage& screenImage)
    {
        const QRectF bounds(QPointF(), screen.size());
        const QRect pixels = CoordinateMapper::toImagePixels(initialRegion, bounds, screenImage.size());
        const auto cropped = CoordinateMapper::cropImage(screenImage, pixels, screenImage.rect());
        const auto shadow = CapturePreferences::currentScreenshotShadow();
        const ExportContext context{
            .cornerRadius = preferences_.screenshotCornerRadius,
            .screen = &screen,
            .region = initialRegion,
            .shadowColor = shadow.enabled ? shadow.color : QColor{},
        };
        capturing_ = false;
        if (!ExportService::finishCapture(cropped, preferences_, context)) {
            showCaptureError(QStringLiteral("静默截图导出失败，请检查保存目录权限。"));
        }
    }

    void openRegionOverlay(QScreen& screen, ScreenCapture capture, QRectF initialRegion,
                           std::optional<CaptureTool> nextTool)
    {
        const QPointer<ZiSnapApplication> owner(this);
        auto* overlay = new RegionOverlay(themes_, screen, std::move(capture.image),
            std::move(capture.windows), preferences_, [owner] {
                if (!owner) return;
                owner->overlay_.clear();
                owner->capturing_ = false;
            }, std::move(capture.findElement));
        overlay_ = overlay;
        overlay->enableTools([owner](CaptureTool tool, QImage image, QRectF position) {
            if (owner) owner->openCaptureTool(tool, std::move(image), position);
        }, [owner] {
            if (!owner) return;
            owner->showSettings();
            owner->settings_.selectTranslationSettings();
        });
        if (nextTool) overlay->selectForTool(*nextTool);
        if (!initialRegion.isEmpty()) overlay->selectRegion(initialRegion);
        overlay->show();
#ifdef Q_OS_MACOS
        if (!nextTool) setScreenshotOverlayLevel(*overlay);
#endif
        overlay->raise();
        overlay->activateWindow();
        overlay->setFocus();
    }

    void startCapture(ActionId mode = ActionId::Region, bool fromUi = true)
    {
        if (QApplication::activeModalWidget()) return;
        if (mode == ActionId::Region && overlay_) overlay_->close();
        if (capturing_) return;
        if (mode == ActionId::Recording && showRecordingControls()) return;
        if (mode == ActionId::Demo) {
            showDemo();
            return;
        }
        std::optional<CaptureTool> nextTool;
        if (mode == ActionId::Recording) nextTool = CaptureTool::Record;
        if (mode == ActionId::LongCapture) nextTool = CaptureTool::Long;

        QString targetError;
        const CaptureTarget target = resolveCaptureTarget(mode, targetError);
        const QPointer<QScreen> screen = target.screen;
        if (!screen) {
            showCaptureError(targetError);
            return;
        }

        const bool silentDirect = preferences_.silentCapture && !nextTool
            && (mode == ActionId::FullScreen || mode == ActionId::Repeat || mode == ActionId::FocusedWindow)
            && !target.region.isEmpty();
        capturing_ = true;
        const auto request = ++captureRequest_;
        captureTimeout_.start(12000);
        const bool needsDelay = fromUi || (trayAvailable_ && settings_.isVisible());
        if (trayAvailable_) settings_.hide();
        auto beginCapture = [this, screen, initialRegion = target.region, request, nextTool, silentDirect] {
            if (request != captureRequest_) return;
            if (!screen) {
                captureTimeout_.stop();
                capturing_ = false;
                showCaptureError(QStringLiteral("显示器已断开，请重试。"));
                return;
            }
            auto includedWindows = !silentDirect && !nextTool ? visiblePinnedImages() : QList<QWidget*>{};
            if (!silentDirect && !nextTool && recordingControls_ && recordingControls_->isVisible()) {
                for (auto* top : QApplication::topLevelWidgets()) {
                    if (!top->isVisible()) continue;
                    const auto name = top->objectName();
                    if (top == recordingControls_
                        || name == QLatin1String("captureSelectionFrame")
                        || name == QLatin1String("recordingAnnotationOverlay")) {
                        includedWindows.append(top);
                    }
                }
            }
            captureScreen(*screen, *this, !silentDirect && preferences_.snapToWindows,
                [this, screen, initialRegion, request, nextTool, silentDirect](ScreenCapture capture) {
                    if (request != captureRequest_) return;
                    captureTimeout_.stop();
                    if (capture.image.isNull() || !screen) {
                        capturing_ = false;
                        showCaptureError(capture.error.isEmpty()
                            ? QStringLiteral("显示器已断开，请重试。") : capture.error);
                        return;
                    }
                    if (silentDirect) finishSilentCapture(*screen, initialRegion, capture.image);
                    else openRegionOverlay(*screen, std::move(capture), initialRegion, nextTool);
                }, preferences_.snapToElements, includedWindows);
        };
        // Wait for the tray menu or settings window to close before reading the screen.
        if (needsDelay) QTimer::singleShot(100, this, std::move(beginCapture));
        else beginCapture();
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
        auto* demo = new RegionOverlay(themes_, *screen, std::move(image), {}, preferences_, [owner] {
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
        case CaptureTool::Long: showLongCapture(themes_, position); break;
        case CaptureTool::Record:
            if (!showRecordingControls()) recordingControls_ = showRecordingSession(themes_, position, preferences_.recordFramesPerSecond);
            break;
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
    ThemeManager themes_;
    std::array<std::optional<GlobalShortcut>, globalShortcutCount> shortcuts_;
    ClipboardHistory clipboardHistory_{
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("clipboard"))};
    std::unique_ptr<QObject> clipboardMonitor_;
    SettingsWindow settings_;
    std::optional<ApplicationMenu> applicationMenu_;
};

int checkRuntime(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    if (const auto platformPlugin = deployedPlatformPlugin(); !platformPlugin.isEmpty()) {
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
    }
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
    configureBundlePluginPath();
    if (argc == 2 && std::string_view(argv[1]) == "--check-runtime") return checkRuntime(argc, argv);

    QApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("Zi-Snap"));
    app.setOrganizationDomain(QStringLiteral("zhang1253778.github.io"));
    app.setApplicationName(QStringLiteral("ZiSnap"));
    app.setApplicationVersion(QStringLiteral(ZISNAP_VERSION));
    app.setWindowIcon(snowAirIcon(SnowAirIcon::Logo, 48, QColor("#34c759")));
    ZiSnapApplication controller(app);
    return app.exec();
}
