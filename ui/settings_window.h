#pragma once

#include "config/capture_preferences.h"
#include "text/ocr_service.h"

#include <QFutureWatcher>
#include <QWidget>

#include <functional>

class QCheckBox;
class QButtonGroup;
class QComboBox;
class QKeySequenceEdit;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class ThemeManager;

class SettingsWindow final : public QWidget
{
public:
    enum class Change { Preferences, Shortcut };
    struct ApplyResult {
        QString error;
        int shortcutRow = -1;
    };
    using ApplySettings = std::function<ApplyResult(const CapturePreferences&, Change)>;

    SettingsWindow(ThemeManager& themes, CapturePreferences preferences, ApplySettings applySettings,
                   std::function<void(ActionId)> runAction, std::function<void(bool)> suspendShortcuts);
    void setShortcutAvailable(int row, bool available);
    void selectHistoryPage();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    struct ShortcutRow {
        QStackedWidget* field;
        QPushButton* record;
        QKeySequenceEdit* editor;
        QPushButton* clear;
        QLabel* message;
    };

    void beginShortcutRecording(int row);
    void endShortcutRecording();
    void applyShortcut(int row, const QKeySequence& sequence);
    void updateShortcutRow(int row);
    void showShortcutMessage(int row, const QString& message);
    void apply(CapturePreferences preferences, Change change = Change::Preferences, int shortcutRow = -1);
    void showMessage(const QString& error = {});
    void refreshControls();
    void refreshHistory();
    void refreshOcrEngines();
    void openSavedCapture(bool directory);

    CapturePreferences preferences_;
    ApplySettings applySettings_;
    std::function<void(bool)> suspendShortcuts_;
    QStackedWidget* pages_;
    QButtonGroup* navigation_;
    std::array<ShortcutRow, globalShortcutCount> shortcutRows_;
    int recordingRow_ = -1;
    QCheckBox* snap_;
    QCheckBox* snapToElements_;
    QCheckBox* copy_;
    QCheckBox* recordHistory_;
    QSpinBox* recordFps_;
    QSpinBox* screenshotRadius_;
    QCheckBox* whiteboard_;
    QComboBox* toolbarAlignment_;
    QComboBox* theme_;
    QLabel* message_;
    QLineEdit* historyFilter_;
    QListWidget* historyList_;
    QLabel* historyStatus_;
    int historyPage_ = 0;
    int pluginsPage_ = 0;
    QComboBox* ocrEngine_;
    QLabel* ocrStatus_;
    QFutureWatcher<QList<OcrEngineStatus>> ocrEngines_;
};
