#pragma once

#include "capture_preferences.h"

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

class SettingsWindow final : public QWidget
{
public:
    enum class Change { Preferences, Shortcut };
    using ApplySettings = std::function<QString(const CapturePreferences&, Change)>;

    SettingsWindow(CapturePreferences preferences, ApplySettings applySettings,
                   std::function<void(CaptureMode)> startCapture);
    void setShortcutUnavailable(bool unavailable);
    void selectHistoryPage();

protected:
    void showEvent(QShowEvent* event) override;

private:
    void apply(CapturePreferences preferences, Change change = Change::Preferences);
    void showMessage(const QString& error = {});
    void refreshControls();
    void refreshTheme();
    void refreshHistory();
    void openSavedCapture(bool directory);

    CapturePreferences preferences_;
    ApplySettings applySettings_;
    QStackedWidget* pages_;
    QButtonGroup* navigation_;
    std::array<QKeySequenceEdit*, captureModeCount> shortcutEdits_;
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
    bool shortcutUnavailable_ = false;
};
