#include "application.h"
#include "config/app_logger.h"
#include "config/capture_history.h"
#include "config/perf_trace.h"
#include "text/model_manager.h"
#include "text/offline_translation.h"
#include "text/ppocr_engine.h"
#include "theme/brand_icons.h"

#include <QApplication>
#include <QDesktopServices>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPixmapCache>
#include <QThreadPool>
#include <QToolButton>
#include <QUrl>

ZiSnapApplication::ZiSnapApplication(QApplication& app)
    : themes_(app, preferences_.theme)
{
    PerfTrace::Scope ctorScope("startup.controller_body_us");
    QPixmapCache::setCacheLimit(2048);
    {
        PerfTrace::Scope scope("startup.prune_captures_us");
        for (const auto kind : CaptureOutput::kinds) pruneSavedCaptures(kind, preferences_.output(kind).retentionDays);
    }
    {
        PerfTrace::Scope scope("startup.clipboard_monitor_us");
        updateClipboardMonitor();
    }
    settingsReleaseTimer_.setSingleShot(true);
    settingsReleaseTimer_.setInterval(20'000);
    connect(&settingsReleaseTimer_, &QTimer::timeout, this, &ZiSnapApplication::releaseSettingsIfIdle);
    {
        PerfTrace::Scope scope("startup.menu_bar_us");
        ApplicationMenu::TrayIcons trayIcons{
#ifdef Q_OS_MACOS
            {},
            {},
            {},
            {},
            BrandIcons::trayMacTemplateIcon(),
            [] { return std::pair{BrandIcons::trayLightAccentIcon(), BrandIcons::trayDarkAccentIcon()}; },
#else
            BrandIcons::trayLightIcon(),
            BrandIcons::trayDarkIcon(),
            BrandIcons::trayLightAccentIcon(),
            BrandIcons::trayDarkAccentIcon(),
            {},
            {},
#endif
        };
        applicationMenu_.emplace(std::move(trayIcons), [this](QMenu& menu) { populateMenu(menu); }, [this](ApplicationMenu::Activation action) {
            using Activation = ApplicationMenu::Activation;
            if (action != Activation::Capture && showRecordingControls()) return;
            if (action == Activation::Reopen) handleReopen();
            else {
                PerfTrace::stashTrigger(PerfTrace::TriggerSource::TrayMenu);
                startCapture(ActionId::Region, true);
            }
        });
    }
    trayAvailable_ = applicationMenu_->isAvailable();
    QApplication::setQuitOnLastWindowClosed(!trayAvailable_);
    dockSyncTimer_.setSingleShot(true);
    dockSyncTimer_.setInterval(0);
    connect(&dockSyncTimer_, &QTimer::timeout, this, &ZiSnapApplication::syncDockIconVisibility);
    connect(&themes_, &ThemeManager::themeChanged, this, &ZiSnapApplication::syncRegularWindowChrome);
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

    {
        PerfTrace::Scope scope("startup.shortcuts_us");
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
    }

    if (applicationMenu_->showSettingsAtStartup()) QTimer::singleShot(0, this, &ZiSnapApplication::showSettings);
    else if (trayAvailable_) dockSyncTimer_.start();
#ifdef Q_OS_MACOS
    QTimer::singleShot(100, this, [] { prewarmScreenCaptureMetadata(); });
#endif
    QTimer::singleShot(1500, this, [] {
        QThreadPool::globalInstance()->start([] {
            const int cleaned = ModelManager::cleanupStaleTempFiles();
            if (cleaned > 0) qCInfo(logConfig) << "Cleaned up stale model temp artifacts:" << cleaned;
        });
    });
}

void ZiSnapApplication::handleExternalActivation()
{
    if (showRecordingControls()) return;
    handleReopen();
}

void ZiSnapApplication::handlePerfCommand(const QByteArray& payload)
{
    if (!PerfTrace::enabled() || qEnvironmentVariable("ZISNAP_TEST_DATA_DIR").trimmed().isEmpty()) return;
    const QByteArray cmd = payload.trimmed();
    if (cmd == "perf:close_settings") {
        if (settings_) settings_->close();
    } else if (cmd == "perf:capture_region") {
        PerfTrace::stashTrigger(PerfTrace::TriggerSource::PerfCommand);
        if (preferences_.pauseHotkeyInFullscreen && isForegroundAppFullscreen()) return;
        runAction(ActionId::Region, false);
    } else if (cmd == "perf:capture_from_ui") {
        PerfTrace::stashTrigger(PerfTrace::TriggerSource::PerfCommand);
        runAction(ActionId::Region, true);
    } else if (cmd == "perf:cancel_overlay") {
        if (overlay_) overlay_->close();
    } else if (cmd.startsWith("perf:drag_select:")) {
        if (!overlay_) return;
        const auto parts = cmd.mid(17).split(',');
        if (parts.size() == 4) {
            const QPointF p1(parts[0].toDouble(), parts[1].toDouble());
            const QPointF p2(parts[2].toDouble(), parts[3].toDouble());
            QMouseEvent press(QEvent::MouseButtonPress, p1, overlay_->mapToGlobal(p1),
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(overlay_, &press);
            const QPointF mid = (p1 + p2) * 0.5;
            QMouseEvent move(QEvent::MouseMove, mid, overlay_->mapToGlobal(mid),
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(overlay_, &move);
            QMouseEvent release(QEvent::MouseButtonRelease, p2, overlay_->mapToGlobal(p2),
                                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(overlay_, &release);
        }
    } else if (cmd == "perf:copy_overlay") {
        if (!overlay_) return;
        for (auto* btn : overlay_->findChildren<QToolButton*>()) {
            if (btn->property("toolbarItem").toInt() == int(CaptureToolbar::Item::Copy)) {
                PerfTrace::record("T7.first_tool_action", PerfTrace::activeCaptureRequest(), 0, "copy");
                btn->click();
                break;
            }
        }
    } else if (cmd.startsWith("perf:click_tool:")) {
        if (!overlay_) return;
        const int targetItem = cmd.mid(16).toInt();
        for (auto* btn : overlay_->findChildren<QToolButton*>()) {
            if (btn->property("toolbarItem").toInt() == targetItem) {
                PerfTrace::record("T7.first_tool_action", PerfTrace::activeCaptureRequest(), targetItem, "tool");
                btn->click();
                break;
            }
        }
    } else if (cmd.startsWith("perf:set_finish_action:")) {
        const auto parts = cmd.mid(23).split('|');
        auto next = preferences_;
        next.finishAction = static_cast<CapturePreferences::FinishAction>(parts.value(0).toInt());
        if (parts.size() >= 2 && !parts[1].isEmpty()) {
            next.output(CaptureOutputKind::Screenshot).directory = QString::fromUtf8(parts[1]);
        }
        applyExternalPreferences(next);
    } else if (cmd == "perf:open_settings") {
        PerfTrace::Scope scope("ui.open_settings_us");
        showSettings();
    } else if (cmd == "perf:open_clipboard") {
        PerfTrace::Scope scope("ui.open_clipboard_us");
        showClipboard();
    } else if (cmd == "perf:open_history") {
        PerfTrace::Scope scope("ui.open_history_us");
        runAction(ActionId::History, true);
    } else if (cmd == "perf:quit") {
        requestQuit();
    }
}

void ZiSnapApplication::cleanupBeforeQuit()
{
    if (cleanedUp_) return;
    cleanedUp_ = true;
    ++captureRequest_;
    capturing_ = false;
    captureTimeout_.stop();
    dockSyncTimer_.stop();
    settingsReleaseTimer_.stop();
    for (int i = 0; i < globalShortcutCount; ++i) {
        if (shortcuts_[i]) shortcuts_[i]->setSequence({});
    }
    clipboardMonitor_.reset();
    ++clipboardPasteRequest_;
    clipboardTip_.reset();
    clipboardTarget_ = {};
    clipboardPopup_.reset();
    if (overlay_) overlay_->close();
    if (settings_) {
        delete settings_.data();
        settings_.clear();
    }
    quickTranslationSession_.clear();
    QList<QPointer<QWidget>> toolWindows;
    for (auto* top : QApplication::topLevelWidgets()) {
        if (!top) continue;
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

void ZiSnapApplication::populateMenu(QMenu& menu)
{
    auto group = ActionRegistry::actions().front().menuGroup;
    for (const auto& action : ActionRegistry::actions()) {
        if (action.menuGroup != group) menu.addSeparator();
        group = action.menuGroup;
        auto* item = menu.addAction(action.name, this, [this, id = action.id] {
            PerfTrace::stashTrigger(PerfTrace::TriggerSource::TrayMenu);
            runAction(id, true);
        });
        if (action.supportsGlobalShortcut()) {
            const auto& seq = preferences_.shortcuts[int(action.id)];
            if (!seq.isEmpty()) {
                item->setShortcut(seq);
                item->setShortcutVisibleInContextMenu(true);
            }
        }
    }
}

void ZiSnapApplication::runAction(ActionId id, bool fromUi)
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
        ensureSettings().selectTranslationPage();
        presentSettings();
        break;
    case ActionId::Clipboard: showClipboard(); break;
    case ActionId::History:
        showSettings();
        ensureSettings().selectHistoryPage();
        break;
    case ActionId::OpenDirectory:
        QDesktopServices::openUrl(QUrl::fromLocalFile(screenshotDirectory()));
        break;
    case ActionId::Settings: showSettings(); break;
    case ActionId::Quit: requestQuit(); break;
    case ActionId::Count: Q_UNREACHABLE();
    }
}

SettingsWindow::ApplyResult ZiSnapApplication::apply(const CapturePreferences& next, SettingsWindow::Change change)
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

void ZiSnapApplication::restoreShortcuts(const GlobalShortcutSequences& previous)
{
    for (int i = 0; i < globalShortcutCount; ++i) {
        if (shortcuts_[i]->sequence() != previous[i]) shortcuts_[i]->setSequence({});
    }
    for (int i = 0; i < globalShortcutCount; ++i) shortcuts_[i]->setSequence(previous[i]);
    refreshShortcutStatus();
}

void ZiSnapApplication::refreshShortcutStatus()
{
    if (!settings_) return;
    for (int i = 0; i < globalShortcutCount; ++i) {
        settings_->setShortcutAvailable(i, shortcuts_[i]->sequence() == preferences_.shortcuts[i]);
    }
}

SettingsWindow& ZiSnapApplication::ensureSettings()
{
    settingsReleaseTimer_.stop();
    if (!settings_) {
        settings_ = new SettingsWindow(
            themes_, clipboardHistory_, preferences_,
            [this](const CapturePreferences& next, SettingsWindow::Change change) { return apply(next, change); },
            [this](ActionId action) {
                PerfTrace::stashTrigger(PerfTrace::TriggerSource::SettingsUi);
                runAction(action, true);
            },
            [this](bool suspended) { suspendShortcuts(suspended); },
            &quickTranslationSession_);
        refreshShortcutStatus();
    }
    return *settings_;
}

bool ZiSnapApplication::applyExternalPreferences(const CapturePreferences& next)
{
    const bool layoutsChanged = preferences_.captureToolbar != next.captureToolbar
        || preferences_.toolbarLayouts != next.toolbarLayouts;
    const auto result = apply(next, SettingsWindow::Change::Preferences);
    if (!result.error.isEmpty()) return false;
    if (layoutsChanged) themes_.notifyToolbarLayoutsChanged();
    if (settings_) settings_->syncPreferences(preferences_);
    return true;
}

void ZiSnapApplication::scheduleSettingsRelease()
{
    if (QCoreApplication::closingDown() || !settings_ || settings_->isVisible() || settings_->isMinimized()) return;
    settingsReleaseTimer_.start();
}

void ZiSnapApplication::releaseSettingsIfIdle()
{
    if (QCoreApplication::closingDown() || !settings_) return;
    if (settings_->isVisible() || settings_->isMinimized()) return;
    if (settings_->hasActiveTasks()) {
        settingsReleaseTimer_.start();
        return;
    }
    delete settings_.data();
    settings_.clear();
    if (!overlay_ && !hasOpenRegularWindow()) {
        QPixmapCache::clear();
        BrandIcons::releaseCaches();
        flushClosedNativeWindows();
    }
    PerfTrace::record("lifecycle.settings_released");
}

void ZiSnapApplication::suspendShortcuts(bool suspended)
{
    for (int i = 0; i < globalShortcutCount; ++i) {
        shortcuts_[i]->setSequence(suspended ? QKeySequence{} : preferences_.shortcuts[i]);
    }
    if (!suspended) refreshShortcutStatus();
}
