#include "application.h"
#include "config/app_logger.h"
#include "config/capture_history.h"
#include "text/model_manager.h"
#include "text/offline_translation.h"
#include "text/ppocr_engine.h"
#include "theme/brand_icons.h"

#include <QApplication>
#include <QDesktopServices>
#include <QMenu>
#include <QThreadPool>
#include <QUrl>

ZiSnapApplication::ZiSnapApplication(QApplication& app)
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

void ZiSnapApplication::handleExternalActivation()
{
    if (showRecordingControls()) return;
    handleReopen();
}

void ZiSnapApplication::cleanupBeforeQuit()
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

void ZiSnapApplication::populateMenu(QMenu& menu)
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
    for (int i = 0; i < globalShortcutCount; ++i) {
        settings_.setShortcutAvailable(i, shortcuts_[i]->sequence() == preferences_.shortcuts[i]);
    }
}

void ZiSnapApplication::suspendShortcuts(bool suspended)
{
    for (int i = 0; i < globalShortcutCount; ++i) {
        shortcuts_[i]->setSequence(suspended ? QKeySequence{} : preferences_.shortcuts[i]);
    }
    if (!suspended) refreshShortcutStatus();
}
