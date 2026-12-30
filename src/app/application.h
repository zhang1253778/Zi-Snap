#pragma once

#include "application_menu.h"
#include "clipboard_paste.h"
#include "clipboard/clipboard_popup.h"
#include "common/floating_tip.h"
#include "config/clipboard_history.h"
#include "global_shortcut.h"
#include "overlay/region_overlay.h"
#include "platform/screen_capture.h"
#include "settings/settings_window.h"
#include "text/quick_translation_session.h"
#include "theme/theme_manager.h"

#include <QDir>
#include <QStandardPaths>
#include <QTimer>
#include <array>
#include <memory>
#include <optional>

class ZiSnapApplication final : public QObject
{
public:
    explicit ZiSnapApplication(QApplication& app);
    void handleExternalActivation();
    void handlePerfCommand(const QByteArray& payload);

private:
    static bool isRegularAppWindow(const QWidget* widget);
    void cleanupBeforeQuit();
    bool eventFilter(QObject* watched, QEvent* event) override;
    bool hasOpenRegularWindow() const;
    void syncDockIconVisibility();
    void syncRegularWindowChrome();
    void populateMenu(QMenu& menu);
    void runAction(ActionId id, bool fromUi = true);
    void showClipboard();
    void cancelClipboardPaste();
    void pasteClipboardWhenFocused(quint64 request, std::uint64_t sequence, const ClipboardPasteTarget& target,
                                  const QString& path, bool promote, int retries);
    void showClipboardTip(const QString& text);
    SettingsWindow::ApplyResult apply(const CapturePreferences& next, SettingsWindow::Change change);
    bool applyExternalPreferences(const CapturePreferences& next);
    SettingsWindow& ensureSettings();
    void scheduleSettingsRelease();
    void releaseSettingsIfIdle();
    void updateClipboardMonitor();
    void restoreShortcuts(const GlobalShortcutSequences& previous);
    void refreshShortcutStatus();
    void suspendShortcuts(bool suspended);
    void showSettings();
    void presentWindow(QWidget& window);
    void openImageEditor(QImage image = {});
    void handleReopen();
    void requestQuit();
    void presentSettings();
    CaptureTarget resolveRepeatTarget() const;
    CaptureTarget resolveCaptureTarget(ActionId mode, QString& error) const;
    void finishSilentCapture(QScreen& screen, QRectF initialRegion, const QImage& screenImage);
#ifdef Q_OS_MACOS
    QList<QWidget*> visibleRegularWindows() const;
    void beginSuppressRegularActivation(int durationMs = 140);
    void finishOverlayMacFocus();
    void finishFloatingToolMacFocus();
#endif
    void openRegionOverlay(QScreen& screen, ScreenCapture capture, QRectF initialRegion,
                           std::optional<CaptureTool> nextTool);
    void startCapture(ActionId mode = ActionId::Region, bool fromUi = true);
    void showDemo();
    bool showRecordingControls();
    void openCaptureTool(CaptureTool tool, QImage image, QRectF position);
    void showCaptureError(const QString& error);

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
        !qEnvironmentVariable("ZISNAP_TEST_DATA_DIR").trimmed().isEmpty()
            ? QDir(qEnvironmentVariable("ZISNAP_TEST_DATA_DIR").trimmed()).filePath(QStringLiteral("clipboard"))
            : QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("clipboard")),
        preferences_.clipboardEntryLimit, preferences_.clipboardDiskBudgetMiB * 1024LL * 1024};
    std::unique_ptr<QObject> clipboardMonitor_;
    QuickTranslationSession quickTranslationSession_;
    QPointer<SettingsWindow> settings_;
    QTimer settingsReleaseTimer_;
    std::unique_ptr<ClipboardPopup> clipboardPopup_;
    std::unique_ptr<FloatingTip> clipboardTip_;
    ClipboardPasteTarget clipboardTarget_;
    quint64 clipboardPasteRequest_ = 0;
    std::optional<ApplicationMenu> applicationMenu_;
    QTimer dockSyncTimer_;
};
