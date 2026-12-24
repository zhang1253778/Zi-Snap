#include "settings/settings_page_helpers.h"

#include "history/capture_history_page.h"
#include "settings/toolbar_appearance.h"
#include "text/quick_translation_page.h"
#include "text/translation_service.h"
#include "theme/brand_icons.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabBar>
#include <QVBoxLayout>

#include <array>
#include <utility>

using namespace SettingsUi;

namespace {

struct PageInfo {
    const char* title;
    wchar_t icon;
};

constexpr std::array<PageInfo, 7> pageInfo{{
    {"全局热键", SnowAirIcon::Hotkey}, {"快捷翻译", SnowAirIcon::Quick}, {"系统按键", SnowAirIcon::SystemKeys},
    {"外观设置", SnowAirIcon::Appearance}, {"功能设置", SnowAirIcon::Function}, {"历史记录", SnowAirIcon::Folder},
    {"关于", 0},
}};

} // namespace

QCheckBox* SettingsWindow::preferenceToggle(ThemeManager& themes, const char* name, bool CapturePreferences::* member)
{
    auto* control = new SettingsToggle(themes);
    control->setObjectName(QString::fromLatin1(name));
    refreshPreferences_.append([this, control, member] {
        const QSignalBlocker guard(control);
        control->setChecked(preferences_.*member);
    });
    connect(control, &QCheckBox::toggled, this, [this, member](bool enabled) {
        auto next = preferences_;
        next.*member = enabled;
        apply(next);
    });
    return control;
}

QSpinBox* SettingsWindow::preferenceNumber(const char* name, int CapturePreferences::* member, int minimum, int maximum)
{
    auto* control = new SettingsSpinBox;
    control->setObjectName(QString::fromLatin1(name));
    control->setRange(minimum, maximum);
    control->setSuffix(QStringLiteral(" px"));
    control->setKeyboardTracking(false);
    refreshPreferences_.append([this, control, member] {
        const QSignalBlocker guard(control);
        control->setValue(preferences_.*member);
    });
    connect(control, &QSpinBox::valueChanged, this, [this, member](int value) {
        auto next = preferences_;
        next.*member = value;
        apply(next);
    });
    return control;
}

void SettingsWindow::updateResetButtons()
{
    const int tab = featureTabs_->currentIndex();
    bool atDefaults = preferences_.atDefaults(featureTabInfo[tab].section);
    if (tab == Recognition) {
        const auto saved = TranslationService::loadSettings();
        const TranslationService::Settings defaults;
        atDefaults = atDefaults && saved.provider == defaults.provider && saved.screenshotSource == defaults.screenshotSource
            && saved.target == defaults.target
            && saved.quickSource == defaults.quickSource && saved.quickTarget == defaults.quickTarget
            && saved.thinkingMode == defaults.thinkingMode
            && qFuzzyCompare(saved.temperature + 2.0, defaults.temperature + 2.0)
            && saved.stream == defaults.stream;
    }
    resetFeatures_->setEnabled(atDefaults == false);
    resetToolbar_->setEnabled(!preferences_.atDefaults(appearanceTabs_->currentIndex() == 0
        ? CapturePreferences::Section::Toolbar : CapturePreferences::Section::Appearance));
}

SettingsWindow::SettingsWindow(ThemeManager& themes, ClipboardHistory& clipboardHistory, CapturePreferences preferences, ApplySettings applySettings,
                               std::function<void(ActionId)> runAction, std::function<void(bool)> suspendShortcuts)
    : themes_(themes), preferences_(std::move(preferences)), applySettings_(std::move(applySettings)),
      suspendShortcuts_(std::move(suspendShortcuts))
{
    setObjectName(QStringLiteral("settingsWindow"));
    setWindowTitle(QStringLiteral("Zi-Snap 设置中心"));
    resize(880, 600);
    setMinimumWidth(856);

    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto* sidebar = new QWidget(this);
    sidebar->setFixedWidth(sidebarWidth);
    auto* side = new QVBoxLayout(sidebar);
    side->setContentsMargins(sidebarInset, sidebarInset, sidebarInset, sidebarInset);
    side->setSpacing(0);

    auto* brand = new QHBoxLayout;
    brand->setSpacing(8);
    auto* mark = new QLabel;
    mark->setObjectName(QStringLiteral("brandMark"));
    mark->setAlignment(Qt::AlignCenter);
    mark->setFixedSize(44, 44);
    const auto refreshBrandMark = [this, mark] {
        mark->setPixmap(BrandIcons::appPixmap(40, snowAirIconDprForWindow(devicePixelRatioF())));
    };
    refreshVisualIcons_.append(refreshBrandMark);
    refreshBrandMark();
    brand->addWidget(mark);
    auto* brandText = new QVBoxLayout;
    brandText->setSpacing(1);
    brandText->addWidget(label(QStringLiteral("Zi-Snap"), "brandText"));
    brandText->addWidget(label(QStringLiteral("设置中心"), "secondary"));
    brand->addLayout(brandText, 1);
    side->addLayout(brand);
    side->addSpacing(24);

    auto* navigation = new QVBoxLayout;
    navigation->setSpacing(navigationGap);
    navigation_ = new QButtonGroup(this);
    for (int i = 0; i < int(pageInfo.size()); ++i) {
        auto* item = new QPushButton(sidebar);
        item->setObjectName(QStringLiteral("navigationItem"));
        item->setCheckable(true);
        item->setFixedHeight(navigationHeight);
        const auto name = QString::fromUtf8(pageInfo[i].title);
        item->setAccessibleName(name);
        const wchar_t glyph = pageInfo[i].icon;
        const auto refreshNavIcon = [this, &themes, item, glyph] {
            const qreal dpr = snowAirIconDprForWindow(devicePixelRatioF());
            QPixmap pm(qRound(26 * dpr), qRound(18 * dpr));
            pm.setDevicePixelRatio(dpr);
            pm.fill(Qt::transparent);
            QPainter p(&pm);
            p.setRenderHint(QPainter::TextAntialiasing);
            const QColor col = item->isChecked()
                ? themes.iconColor(ThemeManager::IconRole::Primary)
                : themes.iconColor(ThemeManager::IconRole::Secondary);
            if (glyph == 0) {
                const QPixmap markPm = BrandIcons::monochromeMark(16, col, dpr).pixmap(QSize(16, 16), dpr);
                p.setRenderHint(QPainter::SmoothPixmapTransform);
                p.drawPixmap(QRect(1, 1, 16, 16), markPm);
            } else {
                p.setPen(col);
                p.setFont(snowAirIconFont(17));
                p.drawText(QRect(0, 0, 18, 18), Qt::AlignCenter, QString(QChar(glyph)));
            }
            item->setIcon(QIcon(pm));
        };
        connect(&themes, &ThemeManager::themeChanged, item, refreshNavIcon);
        connect(item, &QPushButton::toggled, item, [refreshNavIcon](bool) { refreshNavIcon(); });
        refreshVisualIcons_.append(refreshNavIcon);
        item->setText(name);
        item->setIconSize(QSize(26, 18));
        navigation->addWidget(item);
        navigation_->addButton(item, i);
        refreshNavIcon();
    }
    side->addLayout(navigation);
    navigation_->button(0)->setChecked(true);
    side->addStretch();
    side->addWidget(label(QStringLiteral("v%1").arg(QApplication::applicationVersion()), "version"));
    outer->addWidget(sidebar);

    auto* contentArea = new QWidget(this);
    auto* contentAreaLayout = new QVBoxLayout(contentArea);
    contentAreaLayout->setContentsMargins(0, 14, 14, 14);
    auto* card = new QFrame(contentArea);
    card->setObjectName(QStringLiteral("settingsCard"));
    auto* content = new QVBoxLayout(card);
    content->setContentsMargins(0, 0, 0, 0);
    content->setSpacing(0);
    pages_ = new QStackedWidget(card);
    content->addWidget(pages_, 1);
    message_ = label({}, "message");
    message_->setWordWrap(true);
    message_->hide();
    content->addWidget(message_);
    contentAreaLayout->addWidget(card);
    outer->addWidget(contentArea, 1);


    buildGlobalShortcuts();

    quickTranslation_ = new QuickTranslationPage(themes, [this] { selectTranslationSettings(); },
        [this](bool enabled) {
            auto next = preferences_;
            next.quickTranslateNewSession = enabled;
            apply(next);
        }, pages_);
    pages_->addWidget(quickTranslation_);

    buildSystemKeys();
    buildAppearance(themes);

    auto* features = new QWidget;
    featuresPage_ = pages_->addWidget(features);
    auto* featureLayout = new QVBoxLayout(features);
    featureLayout->setContentsMargins(contentInset, contentInset, contentInset, contentInset);
    featureLayout->setSpacing(16);
    auto* featureHeader = new QHBoxLayout;
    featureHeader->setSpacing(8);
    featureTabs_ = settingsTabs(QStringLiteral("featureTabs"), QStringLiteral("功能设置页签"));
    for (const auto& tab : featureTabInfo) {
        featureTabs_->addTab(QString::fromUtf8(tab.title));
    }
    featureHeader->addWidget(featureTabs_, 1);
    auto* resetFeatures = new QPushButton(QStringLiteral("恢复默认"));
    resetFeatures_ = resetFeatures;
    resetFeatures->setObjectName(QStringLiteral("resetFeatureTab"));
    resetFeatures->setToolTip(QStringLiteral("仅恢复当前页签的默认设置"));
    resetFeatures->setMinimumHeight(32);
    featureHeader->addWidget(resetFeatures);
    featureLayout->addLayout(featureHeader);
    featurePages_ = new QStackedWidget;
    featurePages_->setObjectName(QStringLiteral("featurePages"));
    featureLayout->addWidget(featurePages_, 1);
    connect(featureTabs_, &QTabBar::currentChanged, this, [this](int tab) {
        featurePages_->setCurrentIndex(tab);
        if (tab == Recognition) refreshOcrEngines();
#ifdef Q_OS_MACOS
        if (tab == Basic || tab == Clipboard) refreshAccessibilityPermission();
#endif
        updateResetButtons();
    });
    connect(resetFeatures, &QPushButton::clicked, this, &SettingsWindow::restoreFeatureDefaults);

    buildBasic(*addScrollPage(*featurePages_, {}), themes);
    buildRecording(*addScrollPage(*featurePages_, {}), themes);

    buildFileOutput(*addScrollPage(*featurePages_, {}), themes);

    auto* recognition = addScrollPage(*featurePages_, {});
    buildOcrSettings(*recognition);
    buildTranslationSettings(*recognition);
    buildOfflineModelStorage(*recognition);
    recognition->addStretch();

    buildClipboard(*addScrollPage(*featurePages_, {}), themes);
    buildOther(*addScrollPage(*featurePages_, {}), themes);
#ifdef Q_OS_MACOS
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive && isVisible()) refreshAccessibilityPermission();
    });
#endif
    buildHistory(themes, clipboardHistory);
    buildAbout();

    connect(navigation_, &QButtonGroup::idToggled, this, [this](int page, bool checked) {
        if (!checked) return;
        endShortcutRecording();
        pages_->setCurrentIndex(page);
        if (page == featuresPage_) featureTabs_->setCurrentIndex(Basic);
    });
    connect(theme_, &QComboBox::currentIndexChanged, this, [this] {
        auto next = preferences_;
        next.theme = static_cast<Qt::ColorScheme>(theme_->currentData().toInt());
        apply(next);
    });
    const auto updateFeatures = [this] {
        auto next = preferences_;
        next.snapToWindows = snap_->isChecked();
        next.snapToElements = snapToElements_->isChecked();
        next.copyAutomatically = copy_->isChecked();
        next.recordHistory = recordHistory_->isChecked();
        next.recordFramesPerSecond = recordFps_->value();
        next.screenshotCornerRadius = screenshotRadius_->value();
        next.whiteboard = whiteboard_->isChecked();
        next.toolbarAlignment = static_cast<CapturePreferences::ToolbarAlignment>(toolbarAlignment_->currentData().toInt());
        apply(next);
    };
    connect(snap_, &QCheckBox::toggled, this, updateFeatures);
    connect(snapToElements_, &QCheckBox::toggled, this, updateFeatures);
    connect(copy_, &QCheckBox::toggled, this, updateFeatures);
    connect(recordHistory_, &QCheckBox::toggled, this, updateFeatures);
    connect(recordFps_, &QSpinBox::valueChanged, this, updateFeatures);
    connect(screenshotRadius_, &QSpinBox::valueChanged, this, updateFeatures);
    connect(whiteboard_, &QCheckBox::toggled, this, updateFeatures);
    connect(toolbarAlignment_, &QComboBox::currentIndexChanged, this, updateFeatures);
    refreshControls();
}

SettingsWindow::~SettingsWindow()
{
    alive_->store(false);
    if (ppOcrCancel_) ppOcrCancel_->store(true);
    if (offlineTranslationCancel_) offlineTranslationCancel_->store(true);
    ppOcrWatcher_.disconnect(this);
    offlineTranslationWatcher_.disconnect(this);
    modelMigrationWatcher_.disconnect(this);
    ocrEngines_.disconnect(this);
    if (ppOcrWatcher_.isRunning()) ppOcrWatcher_.waitForFinished();
    if (offlineTranslationWatcher_.isRunning()) offlineTranslationWatcher_.waitForFinished();
    if (modelMigrationWatcher_.isRunning()) modelMigrationWatcher_.waitForFinished();
    if (ocrEngines_.isRunning()) ocrEngines_.waitForFinished();
    endShortcutRecording();
}

void SettingsWindow::buildHistory(ThemeManager& themes, ClipboardHistory& clipboardHistory)
{
    auto* page = new QWidget(pages_);
    page->setObjectName(QStringLiteral("captureHistoryPage"));
    historyPage_ = pages_->addWidget(page);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(contentInset, contentInset, contentInset, 16);
    layout->setSpacing(12);

    auto* header = new QHBoxLayout;
    header->setSpacing(12);
    historyTabs_ = settingsTabs(QStringLiteral("historyTabs"), QStringLiteral("历史记录分类"));
    historyTabs_->setFixedWidth(288);
    historyTabs_->addTab(QStringLiteral("截图"));
    historyTabs_->addTab(QStringLiteral("剪贴板"));
    historyTabs_->addTab(QStringLiteral("录屏"));
    header->addWidget(historyTabs_);
    header->addStretch();
    layout->addLayout(header);

    auto* dirBar = new QFrame;
    dirBar->setObjectName(QStringLiteral("settingsOption"));
    dirBar->setMinimumHeight(44);
    auto* dirRow = new QHBoxLayout(dirBar);
    dirRow->setContentsMargins(16, 6, 8, 6);
    dirRow->setSpacing(8);
    auto* dirLabel = new QLabel(QStringLiteral("保存目录"), dirBar);
    auto* dirPath = new QLabel(dirBar);
    dirPath->setObjectName(QStringLiteral("historyDirectoryPath"));
    dirPath->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto* changeDir = new QPushButton(QStringLiteral("更改目录"), dirBar);
    changeDir->setObjectName(QStringLiteral("historyChangeDirectory"));
    changeDir->setMinimumHeight(30);
    auto* openDir = new QPushButton(QStringLiteral("打开目录"), dirBar);
    openDir->setObjectName(QStringLiteral("historyOpenDirectory"));
    openDir->setMinimumHeight(30);
    dirRow->addWidget(dirLabel);
    dirRow->addWidget(dirPath, 1);
    dirRow->addWidget(changeDir);
    dirRow->addWidget(openDir);
    layout->addWidget(dirBar);

    historyPages_ = new QStackedWidget;
    using Category = CaptureHistoryPage::Category;
    for (const auto category : {Category::Screenshot, Category::Clipboard, Category::Recording}) {
        historyPages_->addWidget(new CaptureHistoryPage(themes, clipboardHistory, category, historyPages_));
    }
    constexpr auto clipboardTab = int(Category::Clipboard);
    layout->addWidget(historyPages_, 1);

    const auto currentKind = [this] {
        return historyTabs_->currentIndex() == int(Category::Recording)
            ? CaptureOutputKind::Recording : CaptureOutputKind::Screenshot;
    };
    const auto updateDirectoryBar = [this, dirBar, dirLabel, dirPath, currentKind] {
        const bool isClipboard = historyTabs_->currentIndex() == clipboardTab;
        dirBar->setVisible(!isClipboard);
        if (isClipboard) {
            static_cast<CaptureHistoryPage*>(historyPages_->widget(clipboardTab))->reload();
            return;
        }
        const auto kind = currentKind();
        dirLabel->setText(kind == CaptureOutputKind::Recording ? QStringLiteral("录屏保存目录") : QStringLiteral("截图保存目录"));
        const QString resolved = QDir::toNativeSeparators(captureDirectory(kind, preferences_.output(kind)));
        dirPath->setText(resolved);
        dirPath->setToolTip(resolved);
    };
    refreshPreferences_.append(updateDirectoryBar);
    connect(historyTabs_, &QTabBar::currentChanged, this, [this, updateDirectoryBar](int tab) {
        historyPages_->setCurrentIndex(tab);
        updateDirectoryBar();
    });
    connect(changeDir, &QPushButton::clicked, this, [this, currentKind] {
        const auto kind = currentKind();
        const QString current = captureDirectory(kind, preferences_.output(kind));
        const QString title = kind == CaptureOutputKind::Recording
            ? QStringLiteral("选择录屏保存目录") : QStringLiteral("选择截图保存目录");
        const QString selected = QFileDialog::getExistingDirectory(this, title, current);
        if (selected.isEmpty()) return;
        auto next = preferences_;
        next.output(kind).directory = QDir::cleanPath(selected);
        apply(next);
    });
    connect(openDir, &QPushButton::clicked, this, [this, openDir] {
        if (historyPages_->currentIndex() != clipboardTab) {
            static_cast<CaptureHistoryPage*>(historyPages_->currentWidget())->openOutputDirectory(*openDir);
        }
    });
    updateDirectoryBar();
}

void SettingsWindow::selectHistoryPage()
{
    historyTabs_->setCurrentIndex(int(CaptureHistoryPage::Category::Screenshot));
    auto* item = navigation_->button(historyPage_);
    if (item->isChecked()) static_cast<CaptureHistoryPage*>(historyPages_->currentWidget())->reload();
    else item->setChecked(true);
}

void SettingsWindow::selectClipboardHistory()
{
    selectHistoryPage();
    historyTabs_->setCurrentIndex(int(CaptureHistoryPage::Category::Clipboard));
}

void SettingsWindow::selectClipboardSettings()
{
    navigation_->button(featuresPage_)->setChecked(true);
    featureTabs_->setCurrentIndex(Clipboard);
}

void SettingsWindow::selectTranslationPage(const QString& text)
{
    selectTranslationPage();
    quickTranslation_->setInput(text);
}

void SettingsWindow::selectTranslationPage()
{
    navigation_->button(pages_->indexOf(quickTranslation_))->setChecked(true);
    quickTranslation_->focusInput();
}

void SettingsWindow::selectTranslationSettings()
{
    navigation_->button(featuresPage_)->setChecked(true);
    featureTabs_->setCurrentIndex(Recognition);
    static_cast<QScrollArea*>(featurePages_->widget(Recognition))->ensureWidgetVisible(translationSettingsAnchor_, 0, 8);
}

bool SettingsWindow::event(QEvent* event)
{
    const bool handled = QWidget::event(event);
    if (event->type() == QEvent::DevicePixelRatioChange || event->type() == QEvent::ScreenChangeInternal) {
        for (const auto& refresh : refreshVisualIcons_) refresh();
    }
    return handled;
}

void SettingsWindow::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    for (const auto& refresh : refreshVisualIcons_) refresh();
#ifdef Q_OS_MACOS
    refreshAccessibilityPermission();
#endif
    if (pages_->currentIndex() == featuresPage_ && featureTabs_->currentIndex() == Recognition) refreshOcrEngines();
}

void SettingsWindow::showMessage(const QString& error)
{
    message_->setText(error);
    message_->setVisible(!error.isEmpty());
}

bool SettingsWindow::apply(CapturePreferences preferences, Change change, int shortcutRow)
{
    const bool layoutsChanged = preferences_.captureToolbar != preferences.captureToolbar
        || preferences_.toolbarLayouts != preferences.toolbarLayouts;
    const auto result = applySettings_(preferences, change);
    if (result.error.isEmpty()) {
        preferences_ = std::move(preferences);
    }
    refreshControls();
    if (result.error.isEmpty() && layoutsChanged) themes_.notifyToolbarLayoutsChanged();
    const int row = result.shortcutRow < 0 ? shortcutRow : result.shortcutRow;
    if (row >= 0 && !result.error.isEmpty()) {
        showShortcutMessage(row, result.error);
        showMessage();
    } else {
        showMessage(result.error);
    }
    return result.error.isEmpty();
}

void SettingsWindow::refreshControls()
{
    for (int i = 0; i < globalShortcutCount; ++i) updateShortcutRow(i);
    findChild<QPushButton*>(QStringLiteral("resetGlobalShortcuts"))->setEnabled(preferences_.shortcuts != ActionRegistry::defaultShortcuts());
    const QSignalBlocker themeGuard(theme_);
    const QSignalBlocker snapGuard(snap_);
    const QSignalBlocker snapToElementsGuard(snapToElements_);
    const QSignalBlocker copyGuard(copy_);
    const QSignalBlocker historyGuard(recordHistory_);
    const QSignalBlocker fpsGuard(recordFps_);
    const QSignalBlocker radiusGuard(screenshotRadius_);
    const QSignalBlocker whiteboardGuard(whiteboard_);
    const QSignalBlocker alignmentGuard(toolbarAlignment_);
    const QSignalBlocker ocrEngineGuard(ocrEngine_);
    theme_->setCurrentIndex(theme_->findData(int(preferences_.theme)));
    themes_.setToolbarAppearance(preferences_.toolbarAppearance);
    toolbarAppearance_->setItems(preferences_.toolbarLayout(toolbarKind_), toolbarKind_);
    if (resetSystemKeys_) resetSystemKeys_->setEnabled(!preferences_.atDefaults(CapturePreferences::Section::SystemKeys));

    snap_->setChecked(preferences_.snapToWindows);
    snapToElements_->setChecked(preferences_.snapToElements);
    snapToElements_->setEnabled(preferences_.snapToWindows);
    copy_->setChecked(preferences_.copyAutomatically);
    recordHistory_->setChecked(preferences_.recordHistory);
    recordFps_->setValue(preferences_.recordFramesPerSecond);
    screenshotRadius_->setValue(preferences_.screenshotCornerRadius);
    refreshFileOutput();
    for (const auto& refresh : refreshPreferences_) refresh();
    for (auto* tip : findChildren<QPushButton*>(QStringLiteral("settingHelp"))) tip->setVisible(preferences_.featureTips);
    updateResetButtons();
    whiteboard_->setChecked(preferences_.whiteboard);
    toolbarAlignment_->setCurrentIndex(toolbarAlignment_->findData(int(preferences_.toolbarAlignment)));
    ocrEngine_->setCurrentIndex(ocrEngine_->findData(int(preferences_.ocrEngine)));
}
