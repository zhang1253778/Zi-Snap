#pragma once

#include "config/capture_preferences.h"
#include "text/ocr_service.h"

#include <QFutureWatcher>
#include <QWidget>

#include <atomic>
#include <functional>
#include <memory>
#include <utility>

class QCheckBox;
class QButtonGroup;
class QComboBox;
class QKeySequenceEdit;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTabBar;
class QVBoxLayout;
class QGridLayout;
class ClipboardHistory;
class QuickTranslationPage;
struct QuickTranslationSession;
class ThemeManager;
class ToolbarAppearance;
class UpdateChecker;

class SettingsWindow final : public QWidget
{
public:
    enum class Change { Preferences, Shortcut };
    struct ApplyResult {
        QString error;
        int shortcutRow = -1;
    };
    using ApplySettings = std::function<ApplyResult(const CapturePreferences&, Change)>;

    SettingsWindow(ThemeManager& themes, ClipboardHistory& clipboardHistory, CapturePreferences preferences, ApplySettings applySettings,
                   std::function<void(ActionId)> runAction, std::function<void(bool)> suspendShortcuts,
                   QuickTranslationSession* quickTranslationSession = nullptr);
    ~SettingsWindow() override;
    void setShortcutAvailable(int row, bool available);
    void selectHistoryPage();
    void selectClipboardHistory();
    void selectClipboardSettings();
    void selectTranslationPage(const QString& text);
    void selectTranslationPage();
    void selectTranslationSettings();
    bool apply(CapturePreferences preferences, Change change = Change::Preferences, int shortcutRow = -1);
    void syncPreferences(const CapturePreferences& preferences);
    bool hasActiveTasks() const;

protected:
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    struct ShortcutRow {
        QStackedWidget* field;
        QPushButton* record;
        QKeySequenceEdit* editor;
        QPushButton* clear;
        QLabel* message;
    };
    struct OutputControls {
        QLineEdit* directory;
        QLineEdit* name;
        QLabel* preview;
        QComboBox* retention;
    };

    void beginShortcutRecording(int row);
    void endShortcutRecording();
    void applyShortcut(int row, const QKeySequence& sequence);
    void updateShortcutRow(int row);
    void showShortcutMessage(int row, const QString& message);
    void showMessage(const QString& error = {});
    void refreshControls();
    void refreshOcrEngines();
#ifdef Q_OS_MACOS
    QPushButton* accessibilityPermissionButton();
    bool refreshAccessibilityPermission();
    void requestAccessibilityPermission();
#endif
    void buildGlobalShortcuts();
    void buildClipboard(QVBoxLayout& page, ThemeManager& themes);
    void buildSystemKeys(QWidget* page);
    void buildAppearance(QWidget* page);
    void buildFeatures(QWidget* page);
    void ensureFeatureTabBuilt(int tab);
    void syncFeatureHelpVisibility();
    QFrame* buildInitialToolPropsPanel(QPushButton& toggleButton);
    void buildToolbarThemeSection(QVBoxLayout& toolbarPage);
    void buildSoftwareAppearanceTab(QVBoxLayout& software, ThemeManager& themes);
    void buildFileOutput(QVBoxLayout& page, ThemeManager& themes);
    void buildHistory(QWidget* page, ClipboardHistory& clipboardHistory);
    void refreshFileOutput();
    void buildOcrSettings(QVBoxLayout& page);
    void buildTranslationSettings(QVBoxLayout& features);
    void buildOfflineModelStorage(QVBoxLayout& page);
    void restoreFeatureDefaults();
    void buildBasic(QVBoxLayout& page, ThemeManager& themes);
    void buildRecording(QVBoxLayout& page, ThemeManager& themes);
    void buildOther(QVBoxLayout& page, ThemeManager& themes);
    void buildAbout(QWidget* page);
    void updateResetButtons();
    QCheckBox* preferenceToggle(ThemeManager& themes, const char* name, bool CapturePreferences::* member);
    QSpinBox* preferenceNumber(const char* name, int CapturePreferences::* member, int minimum, int maximum);
    template <typename T>
    QComboBox* preferenceChoice(const char* name, T CapturePreferences::* member, const QStringList& labels);

    ThemeManager& themes_;
    CapturePreferences preferences_;
    ApplySettings applySettings_;
    std::function<void(bool)> suspendShortcuts_;
    QStackedWidget* pages_;
    QButtonGroup* navigation_;
    std::array<ShortcutRow, globalShortcutCount> shortcutRows_;
    int recordingRow_ = -1;
    QCheckBox* snap_ = nullptr;
    QCheckBox* snapToElements_ = nullptr;
    QCheckBox* copy_ = nullptr;
    QCheckBox* recordHistory_ = nullptr;
    QSpinBox* recordFps_ = nullptr;
    QSpinBox* screenshotRadius_ = nullptr;
    std::array<OutputControls, int(CaptureOutputKind::Count)> outputControls_{};
    QCheckBox* whiteboard_ = nullptr;
    QComboBox* toolbarAlignment_ = nullptr;
    ToolbarAppearance* toolbarAppearance_ = nullptr;
    CaptureToolbar::Kind toolbarKind_ = CaptureToolbar::Kind::Screenshot;
    QPushButton* resetToolbar_ = nullptr;
    QPushButton* resetFeatures_ = nullptr;
    QPushButton* resetSystemKeys_ = nullptr;
    QTabBar* appearanceTabs_ = nullptr;
    QList<std::function<void()>> refreshPreferences_;
    QList<std::function<void()>> refreshVisualIcons_;
#ifdef Q_OS_MACOS
    QList<QPushButton*> accessibilityPermissionButtons_;
#endif
    QComboBox* theme_ = nullptr;
    QLabel* message_ = nullptr;
    int historyPage_ = 0;
    QTabBar* historyTabs_ = nullptr;
    int globalShortcutsPage_ = 0;
    QStackedWidget* historyPages_ = nullptr;
    int featuresPage_ = 0;
    QTabBar* featureTabs_ = nullptr;
    QStackedWidget* featurePages_ = nullptr;
    std::array<bool, 6> featureTabBuilt_{};
    int translationPage_ = 0;
    QuickTranslationSession* quickTranslationSession_ = nullptr;
    QuickTranslationPage* quickTranslation_ = nullptr;
    QLabel* translationSettingsAnchor_ = nullptr;
    std::function<void()> restoreTranslationControls_;
    std::function<void()> refreshOfflineModelCards_;
    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<bool>> ppOcrCancel_;
    std::shared_ptr<std::atomic<bool>> offlineTranslationCancel_;
    QFutureWatcher<std::pair<bool, QString>> ppOcrWatcher_;
    QFutureWatcher<std::pair<bool, QString>> offlineTranslationWatcher_;
    QFutureWatcher<std::pair<bool, QString>> modelMigrationWatcher_;
    QComboBox* ocrEngine_ = nullptr;
    QLabel* ocrStatus_ = nullptr;
    QFutureWatcher<QList<OcrEngineStatus>> ocrEngines_;
    UpdateChecker* updateChecker_ = nullptr;
};
