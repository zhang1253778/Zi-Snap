#include "application_menu.h"
#include "clipboard_monitor.h"
#include "clipboard_paste.h"
#include "clipboard/clipboard_popup.h"
#include "common/floating_tip.h"
#include "config/app_logger.h"
#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "config/clipboard_history.h"
#include "config/single_instance_guard.h"
#include "capture/capture_session.h"
#include "global_shortcut.h"
#include "editor/image_workspace.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "capture/long_capture.h"
#include "overlay/region_overlay.h"
#include "platform/screen_capture.h"
#include "settings/settings_window.h"
#include "text/model_manager.h"
#include "text/offline_translation.h"
#include "text/ppocr_engine.h"
#include "theme/brand_icons.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QBuffer>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QImage>
#include <QMenu>
#include <QMessageBox>
#include <QPluginLoader>
#include <QPointer>
#include <QScreen>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

#include <array>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace {

bool isRegularAppWindow(const QWidget* widget)
{
    if (!widget || !widget->isWindow()) return false;
    if (widget->testAttribute(Qt::WA_DontShowOnScreen)) return false;
    const auto type = widget->windowType();
    if (type != Qt::Window && type != Qt::Widget) return false;
    return !widget->windowFlags().testFlag(Qt::FramelessWindowHint);
}

#ifdef Q_OS_MACOS
bool isFloatingToolWindow(const QWidget* widget)
{
    if (!widget || !widget->isWindow()) return false;
    const auto name = widget->objectName();
    return name == QLatin1String("pinnedImage")
        || name == QLatin1String("longCaptureControls")
        || name == QLatin1String("recordingControls");
}
#endif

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
        ApplicationMenu::TrayIcons trayIcons{
            BrandIcons::trayLightIcon(),
            BrandIcons::trayDarkIcon(),
            BrandIcons::trayLightAccentIcon(),
            BrandIcons::trayDarkAccentIcon(),
            BrandIcons::trayMacTemplateIcon(),
        };
        applicationMenu_.emplace(std::move(trayIcons), [this](QMenu& menu) { populateMenu(menu); }, [this](ApplicationMenu::Activation action) {
            using Activation = ApplicationMenu::Activation;
            if (action != Activation::Capture && showRecordingControls()) return;
            if (action == Activation::Reopen) handleReopen();
            else startCapture(ActionId::Region, true);
        });
        trayAvailable_ = applicationMenu_->isAvailable();
        QApplication::setQuitOnLastWindowClosed(!trayAvailable_);
        dockSyncTimer_.setSingleShot(true);
        dockSyncTimer_.setInterval(0);
        connect(&dockSyncTimer_, &QTimer::timeout, this, &ZiSnapApplication::syncDockIconVisibility);
        app.installEventFilter(this);
        connect(&app, &QCoreApplication::aboutToQuit, this, &ZiSnapApplication::cleanupBeforeQuit);
#ifdef Q_OS_MACOS
        installExternalAppFocusTracker();
#endif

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
        else if (trayAvailable_) dockSyncTimer_.start();
        QTimer::singleShot(1500, this, [] {
            QThreadPool::globalInstance()->start([] {
                const int cleaned = ModelManager::cleanupStaleTempFiles();
                if (cleaned > 0) qCInfo(logConfig) << "Cleaned up stale model temp artifacts:" << cleaned;
            });
        });
    }

    void handleExternalActivation()
    {
        if (showRecordingControls()) return;
        handleReopen();
    }

    void cleanupBeforeQuit()
    {
        if (cleanedUp_) return;
        cleanedUp_ = true;
        ++captureRequest_;
        capturing_ = false;
        captureTimeout_.stop();
        dockSyncTimer_.stop();
        for (int i = 0; i < globalShortcutCount; ++i) {
            if (shortcuts_[i]) shortcuts_[i]->setSequence({});
        }
        clipboardMonitor_.reset();
        ++clipboardPasteRequest_;
        clipboardTip_.reset();
        clipboardTarget_ = {};
        clipboardPopup_.reset();
        if (overlay_) overlay_->close();
        QList<QPointer<QWidget>> toolWindows;
        for (auto* top : QApplication::topLevelWidgets()) {
            if (!top || top == &settings_) continue;
            if (top->testAttribute(Qt::WA_DeleteOnClose)) toolWindows.append(top);
        }
        for (const auto& win : toolWindows) {
            if (!win) continue;
            if (win == recordingControls_) {
                // Force immediate teardown if quit bypassed interactive confirmation.
                delete win.data();
            } else {
                win->close();
            }
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QThreadPool::globalInstance()->waitForDone(5000);
        PpOcrEngine::release();
        OfflineTranslation::release();
        qCInfo(logApp) << "Zi-Snap shutdown cleanup completed";
        AppLogger::uninstall();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (QCoreApplication::closingDown()) return false;
        const auto type = event->type();
        if (type == QEvent::MouseButtonPress) {
            if (auto* widget = qobject_cast<QWidget*>(watched); widget && isRegularAppWindow(widget->window())) cancelClipboardPaste();
            return false;
        }
#ifdef Q_OS_MACOS
        if (type == QEvent::ApplicationDeactivate) {
            regularWindowOwnsFocus_ = false;
            return false;
        }
#endif
        if (type != QEvent::Show && type != QEvent::Hide && type != QEvent::Close && type != QEvent::WindowActivate) {
            return false;
        }
        auto* widget = qobject_cast<QWidget*>(watched);
        if (!widget) return false;
#ifdef Q_OS_MACOS
        if ((overlay_ || !regularWindowOwnsFocus_) && widget->isWindow() && widget->windowType() == Qt::Dialog
            && (type == QEvent::Show || type == QEvent::Hide)) {
            QTimer::singleShot(0, this, [this] {
                if (overlay_) orderWindowsBelowRememberedApp(visibleRegularWindows());
                else if (!regularWindowOwnsFocus_) orderWindowsBackOnMac(visibleRegularWindows());
            });
            return false;
        }
        if (isFloatingToolWindow(widget)) {
            if (type == QEvent::WindowActivate && !regularWindowOwnsFocus_) {
                orderWindowsBackOnMac(visibleRegularWindows());
            } else if (type == QEvent::Close && !regularWindowOwnsFocus_) {
                finishFloatingToolMacFocus();
            }
            return false;
        }
#endif
        if (!isRegularAppWindow(widget)) return false;
        if (type == QEvent::WindowActivate) {
#ifdef Q_OS_MACOS
            if (suppressRegularActivation_ == 0 && !overlay_) {
                regularWindowOwnsFocus_ = true;
                clearRememberedForegroundApp();
            }
#endif
            return false;
        }
        if (type == QEvent::Show) {
#ifdef Q_OS_MACOS
            regularWindowOwnsFocus_ = true;
            clearRememberedForegroundApp();
#endif
            dockSyncTimer_.stop();
            if (trayAvailable_ && applicationMenu_) {
                const bool wasHidden = !dockIconVisible_;
                dockIconVisible_ = true;
                if (wasHidden) applicationMenu_->setDockIconVisible(true);
                if (!presentingWindow_) applicationMenu_->bringWindowToFront(*widget);
            }
        } else if (trayAvailable_) {
            dockSyncTimer_.start();
        }
        return false;
    }

private:
    bool hasOpenRegularWindow() const
    {
        for (const auto* top : QApplication::topLevelWidgets()) {
            if (isRegularAppWindow(top) && !top->isHidden()) return true;
        }
        return false;
    }

    void syncDockIconVisibility()
    {
        if (QCoreApplication::closingDown() || !applicationMenu_ || !trayAvailable_) return;
        const bool visible = hasOpenRegularWindow();
        if (visible == dockIconVisible_) return;
        dockIconVisible_ = visible;
        applicationMenu_->setDockIconVisible(visible);
    }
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
        case ActionId::ImageEditor: openImageEditor(); break;
        case ActionId::QuickTranslate:
            settings_.selectTranslationPage();
            presentSettings();
            break;
        case ActionId::Clipboard: showClipboard(); break;
        case ActionId::History:
            showSettings();
            settings_.selectHistoryPage();
            break;
        case ActionId::OpenDirectory:
            QDesktopServices::openUrl(QUrl::fromLocalFile(screenshotDirectory()));
            break;
        case ActionId::Settings: showSettings(); break;
        case ActionId::Quit: requestQuit(); break;
        case ActionId::Count: Q_UNREACHABLE();
        }
    }

    void showClipboard()
    {
        cancelClipboardPaste();
        if (clipboardPopup_ && clipboardPopup_->isVisible()) {
            clipboardPopup_->dismiss();
            return;
        }
        clipboardTarget_ = foregroundClipboardPasteTarget();
        if (!clipboardPopup_) {
            clipboardPopup_ = std::make_unique<ClipboardPopup>(clipboardHistory_, ClipboardPopup::Actions{
                .finished = [this](ClipboardPopup::CloseAction action, QString path) {
                    using CloseAction = ClipboardPopup::CloseAction;
                    auto target = std::exchange(clipboardTarget_, {});
                    if (action == CloseAction::ReleaseTarget) return;
                    const auto request = ++clipboardPasteRequest_;
                    const auto sequence = clipboardSequenceNumber();
                    if (target.restore) {
#ifdef Q_OS_MACOS
                        orderWindowsBackOnMac(visibleRegularWindows());
#endif
                        const auto restore = [this, request, focus = target.restore] {
                            if (request == clipboardPasteRequest_) focus();
                        };
                        QTimer::singleShot(0, this, restore);
#ifdef Q_OS_MACOS
                        QTimer::singleShot(60, this, restore);
#endif
                    }
                    if (action != CloseAction::Paste) return;
                    const bool promote = preferences_.clipboardMovePastedToTop;
                    QTimer::singleShot(40, this, [this, request, sequence, target = std::move(target),
                                                 path = std::move(path), promote] {
                        pasteClipboardWhenFocused(request, sequence, target, path, promote, 10);
                    });
                },
                .settings = [this] { settings_.selectClipboardSettings(); presentSettings(); },
                .history = [this] { settings_.selectClipboardHistory(); presentSettings(); },
                .translate = [this](const QString& text) { presentSettings(); settings_.selectTranslationPage(text); },
                .edit = [this](QImage image) { openImageEditor(std::move(image)); },
                .applyPreferences = [this](const CapturePreferences& next) { return settings_.apply(next); },
#ifdef Q_OS_MACOS
                .prepareFocusHandoff = [this] {
                    if (!clipboardTarget_.restore) return;
                    beginSuppressRegularActivation(650);
                    regularWindowOwnsFocus_ = false;
                    orderWindowsBackOnMac(visibleRegularWindows());
                    clipboardTarget_.restore();
                },
#endif
                .discardPasteTarget = [this] { clipboardTarget_ = {}; },
            });
        }
        clipboardPopup_->openAt(QCursor::pos());
    }

    void cancelClipboardPaste()
    {
        ++clipboardPasteRequest_;
        if (clipboardTip_) clipboardTip_->hideFor();
    }

    void pasteClipboardWhenFocused(quint64 request, std::uint64_t sequence, const ClipboardPasteTarget& target,
                                  const QString& path, bool promote, int retries)
    {
        if (request != clipboardPasteRequest_) return;
        if (clipboardSequenceNumber() != sequence) {
            showClipboardTip(QStringLiteral("剪贴板已变更，已取消自动粘贴"));
            return;
        }
        using Result = ClipboardPasteResult;
        const auto result = target.paste ? target.paste() : Result::NoTargetWindow;
        if (result == Result::Sent) {
            if (promote) clipboardHistory_.promotePastedEntry(path);
        } else if (result == Result::WaitingForFocus && retries > 0) {
            if (target.restore) target.restore();
            QTimer::singleShot(45, this, [this, request, sequence, target, path, promote, retries] {
                pasteClipboardWhenFocused(request, sequence, target, path, promote, retries - 1);
            });
        } else {
            QString message;
            switch (result) {
            case Result::AccessDenied:
                message = QStringLiteral("已复制。自动粘贴需要为 ZiSnap 开启辅助功能权限");
                break;
            case Result::NoTargetWindow:
                message = QStringLiteral("已复制。请先将光标放在目标应用的输入框，再呼出剪贴板");
                break;
            case Result::TargetChanged:
                message = QStringLiteral("已复制。原应用已切换，请手动粘贴");
                break;
            case Result::WaitingForFocus:
                message = QStringLiteral("已复制。未能恢复原窗口焦点，请手动粘贴");
                break;
            case Result::Unavailable:
                message = QStringLiteral("已复制。系统未能发送粘贴指令，请手动粘贴");
                break;
            case Result::Sent: Q_UNREACHABLE();
            }
            qCInfo(logApp).noquote() << "Quick clipboard paste:" << message;
            showClipboardTip(message);
        }
    }

    void showClipboardTip(const QString& text)
    {
        if (!clipboardTip_) {
            clipboardTip_ = std::make_unique<FloatingTip>(nullptr, FloatingTip::Placement::PassiveWindow);
            clipboardTip_->setDelayMs(0);
        }
        clipboardTip_->showAt(clipboardPopup_.get(), QCursor::pos(), text);
        QTimer::singleShot(2800, this, [this, request = clipboardPasteRequest_] {
            if (request == clipboardPasteRequest_) clipboardTip_->hideFor();
        });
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
        clipboardHistory_.setLimits(preferences_.clipboardEntryLimit, preferences_.clipboardDiskBudgetMiB * 1024LL * 1024);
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
#ifdef Q_OS_MACOS
        clearRememberedForegroundApp();
#endif
        if (overlay_) {
            overlay_->close();
        } else if (capturing_) {
            ++captureRequest_;
            captureTimeout_.stop();
            capturing_ = false;
        }
        presentSettings();
    }

    void presentWindow(QWidget& window)
    {
        cancelClipboardPaste();
#ifdef Q_OS_MACOS
        regularWindowOwnsFocus_ = true;
        clearRememberedForegroundApp();
#endif
        dockSyncTimer_.stop();
        const bool previous = presentingWindow_;
        presentingWindow_ = true;
        if (trayAvailable_ && applicationMenu_) {
            dockIconVisible_ = true;
            applicationMenu_->setDockIconVisible(true);
            applicationMenu_->bringWindowToFront(window);
        } else {
            if (window.isMinimized()) window.showNormal();
            else if (!window.isVisible()) window.show();
            window.raise();
            window.activateWindow();
        }
        presentingWindow_ = previous;
    }

    void openImageEditor(QImage image = {})
    {
#ifdef Q_OS_MACOS
        clearRememberedForegroundApp();
#endif
        const bool previous = presentingWindow_;
        presentingWindow_ = true;
        auto* editor = showImageEditor(std::move(image));
        presentingWindow_ = previous;
        if (editor) presentWindow(*editor);
    }

    void handleReopen()
    {
#ifdef Q_OS_MACOS
        regularWindowOwnsFocus_ = true;
        clearRememberedForegroundApp();
#endif
        QList<QWidget*> visibleWindows;
        QWidget* minimizedWindow = nullptr;
        for (auto* top : QApplication::topLevelWidgets()) {
            if (!isRegularAppWindow(top) || top->isHidden()) continue;
            if (top->isMinimized()) {
                if (!minimizedWindow) minimizedWindow = top;
            } else {
                visibleWindows.append(top);
            }
        }
        if (visibleWindows.size() == 1) {
            presentWindow(*visibleWindows.first());
            return;
        }
        if (visibleWindows.size() > 1) {
            if (auto* active = QApplication::activeWindow(); visibleWindows.contains(active)) {
                presentWindow(*active);
            } else if (trayAvailable_ && applicationMenu_) {
                dockSyncTimer_.stop();
                dockIconVisible_ = true;
                applicationMenu_->setDockIconVisible(true);
                applicationMenu_->activateApplication();
            }
            return;
        }
        if (minimizedWindow) {
            presentWindow(*minimizedWindow);
            return;
        }
        showSettings();
    }

    void requestQuit()
    {
        if (recordingControls_) {
            showRecordingControls();
            if (!recordingControls_->close()) return;
        }
        if (overlay_) overlay_->close();
        QList<QPointer<QWidget>> closing;
        for (auto* top : QApplication::topLevelWidgets()) {
            if (!top || top == &settings_ || !top->isVisible()) continue;
            closing.append(top);
        }
        for (const auto& win : closing) {
            if (win && !win->close()) return;
        }
        QApplication::quit();
    }

    void presentSettings()
    {
        presentWindow(settings_);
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
        const QColor exportShadow = preferences_.screenshotExportShadow
            ? (shadow.enabled ? shadow.color : QColor(0, 0, 0, 72))
            : QColor{};
        const ExportContext context{
            .cornerRadius = preferences_.screenshotCornerRadius,
            .screen = &screen,
            .region = initialRegion,
            .shadowColor = exportShadow,
        };
        capturing_ = false;
        if (!ExportService::finishCapture(cropped, preferences_, context)) {
            showCaptureError(QStringLiteral("静默截图导出失败，请检查保存目录权限。"));
        }
    }

#ifdef Q_OS_MACOS
    QList<QWidget*> visibleRegularWindows() const
    {
        QList<QWidget*> regularWindows;
        for (auto* top : QApplication::topLevelWidgets()) {
            if (isRegularAppWindow(top) && top->isVisible() && !top->isMinimized()) {
                regularWindows.append(top);
            }
        }
        return regularWindows;
    }

    void beginSuppressRegularActivation(int durationMs = 140)
    {
        ++suppressRegularActivation_;
        QTimer::singleShot(durationMs, this, [this] {
            if (suppressRegularActivation_ > 0) --suppressRegularActivation_;
        });
    }

    void finishOverlayMacFocus()
    {
        if (replacingOverlay_) return;
        beginSuppressRegularActivation();
        orderWindowsBelowRememberedApp(visibleRegularWindows());
        QTimer::singleShot(0, this, [this] {
            restoreForegroundAppAfterCapture(visibleRegularWindows());
        });
    }

    void finishFloatingToolMacFocus()
    {
        beginSuppressRegularActivation();
        orderWindowsBackOnMac(visibleRegularWindows());
        QTimer::singleShot(0, this, [this] {
            if (!regularWindowOwnsFocus_ && !overlay_) {
                restoreLastExternalAppOnMac(visibleRegularWindows());
            }
        });
    }
#endif

    void openRegionOverlay(QScreen& screen, ScreenCapture capture, QRectF initialRegion,
                           std::optional<CaptureTool> nextTool)
    {
        const QPointer<ZiSnapApplication> owner(this);
        auto* overlay = new RegionOverlay(themes_, screen, std::move(capture.image),
            std::move(capture.windows), preferences_, [owner] {
                if (!owner) return;
                owner->overlay_.clear();
                owner->capturing_ = false;
#ifdef Q_OS_MACOS
                owner->finishOverlayMacFocus();
#endif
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
#ifdef Q_OS_MACOS
        orderWindowsBelowRememberedApp(visibleRegularWindows());
#endif
    }

    void startCapture(ActionId mode = ActionId::Region, bool fromUi = true)
    {
        if (QApplication::activeModalWidget()) return;
        const bool hadOverlay = bool(overlay_);
        if (mode == ActionId::Region && overlay_) {
            replacingOverlay_ = true;
            overlay_->close();
            replacingOverlay_ = false;
        }
        if (capturing_) return;
        if (mode == ActionId::Recording && showRecordingControls()) return;
#ifdef Q_OS_MACOS
        if (!hadOverlay) rememberForegroundAppBeforeCapture();
#endif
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
        const bool needsDelay = fromUi;
        auto beginCapture = [this, screen, initialRegion = target.region, request, nextTool, silentDirect] {
            if (request != captureRequest_) return;
            if (!screen) {
                captureTimeout_.stop();
                capturing_ = false;
                showCaptureError(QStringLiteral("显示器已断开，请重试。"));
                return;
            }
            auto includedWindows = !silentDirect && !nextTool ? visiblePinnedImages() : QList<QWidget*>{};
            const bool includeRecording = !silentDirect && !nextTool && recordingControls_ && recordingControls_->isVisible();
            for (auto* top : QApplication::topLevelWidgets()) {
                if (!top->isVisible() || top->isMinimized()) continue;
                if (isRegularAppWindow(top)) {
                    includedWindows.append(top);
                    continue;
                }
                if (includeRecording) {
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
                    if (silentDirect) {
#ifdef Q_OS_MACOS
                        clearRememberedForegroundApp();
#endif
                        finishSilentCapture(*screen, initialRegion, capture.image);
                    }
                    else openRegionOverlay(*screen, std::move(capture), initialRegion, nextTool);
                }, preferences_.snapToElements, includedWindows);
        };
        // Wait for the tray menu to close before reading the screen.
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
        const QPointer<ZiSnapApplication> owner(this);
        auto* demo = new RegionOverlay(themes_, *screen, std::move(image), {}, preferences_, [owner] {
            if (owner) {
                owner->overlay_.clear();
                owner->capturing_ = false;
#ifdef Q_OS_MACOS
                owner->finishOverlayMacFocus();
#endif
            }
        }, {}, true);
        overlay_ = demo;
        demo->show();
        demo->raise();
        demo->activateWindow();
#ifdef Q_OS_MACOS
        orderWindowsBelowRememberedApp(visibleRegularWindows());
#endif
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
            if (!showRecordingControls()) {
                recordingControls_ = showRecordingSession(themes_, position, preferences_.recordFramesPerSecond);
                if (recordingControls_) {
                    if (applicationMenu_) applicationMenu_->setActive(true);
                    connect(recordingControls_, &QObject::destroyed, this, [this] {
                        if (!cleanedUp_ && applicationMenu_) applicationMenu_->setActive(false);
                    });
                }
            }
            break;
        case CaptureTool::Editor:
            openImageEditor(std::move(image));
            break;
        }
    }

    void showCaptureError(const QString& error)
    {
#ifdef Q_OS_MACOS
        clearRememberedForegroundApp();
#endif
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
    bool dockIconVisible_ = true;
    bool presentingWindow_ = false;
    bool cleanedUp_ = false;
#ifdef Q_OS_MACOS
    bool regularWindowOwnsFocus_ = false;
    int suppressRegularActivation_ = 0;
#endif
    bool capturing_ = false;
    bool replacingOverlay_ = false;
    quint64 captureRequest_ = 0;
    QTimer captureTimeout_;
    QPointer<RegionOverlay> overlay_;
    QPointer<QWidget> recordingControls_;
    CapturePreferences preferences_ = CapturePreferences::load();
    ThemeManager themes_;
    std::array<std::optional<GlobalShortcut>, globalShortcutCount> shortcuts_;
    ClipboardHistory clipboardHistory_{
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("clipboard")),
        preferences_.clipboardEntryLimit, preferences_.clipboardDiskBudgetMiB * 1024LL * 1024};
    std::unique_ptr<QObject> clipboardMonitor_;
    SettingsWindow settings_;
    std::unique_ptr<ClipboardPopup> clipboardPopup_;
    std::unique_ptr<FloatingTip> clipboardTip_;
    ClipboardPasteTarget clipboardTarget_;
    quint64 clipboardPasteRequest_ = 0;
    std::optional<ApplicationMenu> applicationMenu_;
    QTimer dockSyncTimer_;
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
    app.setWindowIcon(BrandIcons::appIcon());
    AppLogger::install();
    qCInfo(logApp) << "Zi-Snap starting version" << ZISNAP_VERSION;

    SingleInstanceGuard instanceGuard(QStringLiteral("io.github.zhang1253778.zisnap"));
    if (!instanceGuard.tryAcquire()) {
        qCInfo(logApp) << "Secondary instance forwarded activation to primary and exiting";
        AppLogger::uninstall();
        return EXIT_SUCCESS;
    }

    ZiSnapApplication controller(app);
    QObject::connect(&instanceGuard, &SingleInstanceGuard::activationRequested, &controller,
                     [&controller](const QByteArray&) { controller.handleExternalActivation(); });
    return app.exec();
}
