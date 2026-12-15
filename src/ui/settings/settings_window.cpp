#include "settings/settings_page_helpers.h"

#include "history/capture_history_page.h"
#include "settings/toolbar_appearance.h"
#include "text/quick_translation_page.h"
#include "text/translation_service.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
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

constexpr std::array<PageInfo, 8> pageInfo{{
    {"全局热键", SnowAirIcon::Hotkey}, {"快捷翻译", SnowAirIcon::Quick}, {"系统按键", SnowAirIcon::SystemKeys},
    {"外观设置", SnowAirIcon::Appearance}, {"功能设置", SnowAirIcon::Function}, {"历史记录", SnowAirIcon::Folder},
    {"插件集成", SnowAirIcon::Plugin}, {"关于", SnowAirIcon::Logo},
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
    auto* control = new QSpinBox;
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
    bool atDefaults = preferences_.atDefaults(static_cast<CapturePreferences::Section>(featureTabs_->currentIndex()));
    if (featureTabs_->currentIndex() == Recognition) {
        const auto saved = TranslationService::loadSettings();
        const TranslationService::Settings defaults;
        atDefaults = atDefaults && saved.provider == defaults.provider && saved.screenshotSource == defaults.screenshotSource
            && saved.target == defaults.target
            && saved.quickSource == defaults.quickSource && saved.quickTarget == defaults.quickTarget;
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
    auto* mark = label(QString(QChar(SnowAirIcon::Logo)), "brandMark");
    mark->setFont(snowAirIconFont(40));
    mark->setAlignment(Qt::AlignCenter);
    mark->setFixedSize(44, 44);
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
        const auto refreshNavIcon = [&themes, item, glyph] {
            const qreal dpr = snowAirIconDpr();
            QPixmap pm(qRound(26 * dpr), qRound(18 * dpr));
            pm.setDevicePixelRatio(dpr);
            pm.fill(Qt::transparent);
            QPainter p(&pm);
            p.setRenderHint(QPainter::TextAntialiasing);
            const QColor col = item->isChecked()
                ? themes.iconColor(ThemeManager::IconRole::Primary)
                : themes.iconColor(ThemeManager::IconRole::Secondary);
            p.setPen(col);
            p.setFont(snowAirIconFont(17));
            p.drawText(QRect(0, 0, 18, 18), Qt::AlignCenter, QString(QChar(glyph)));
            item->setIcon(QIcon(pm));
        };
        connect(&themes, &ThemeManager::themeChanged, item, refreshNavIcon);
        connect(item, &QPushButton::toggled, item, [refreshNavIcon](bool) { refreshNavIcon(); });
        item->setText(name);
        item->setIconSize(QSize(26, 18));
        navigation->addWidget(item);
        navigation_->addButton(item, i);
        refreshNavIcon();
    }
    side->addLayout(navigation);
    navigation_->button(0)->setChecked(true);
    side->addStretch();
    side->addWidget(label(QStringLiteral("V%1").arg(QApplication::applicationVersion()), "version"));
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

    quickTranslation_ = new QuickTranslationPage(themes, [this] { selectTranslationSettings(); }, pages_);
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
    for (const auto* title : {"基本功能", "视频录制", "文件输出", "识别模型", "其他功能"}) {
        featureTabs_->addTab(QString::fromUtf8(title));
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
        updateResetButtons();
    });
    connect(resetFeatures, &QPushButton::clicked, this, &SettingsWindow::restoreFeatureDefaults);

    buildBasic(*addScrollPage(*featurePages_, {}), themes);
    buildRecording(*addScrollPage(*featurePages_, {}), themes);

    buildFileOutput(*addScrollPage(*featurePages_, {}), themes);

    auto* recognition = addScrollPage(*featurePages_, {});
    buildOcrSettings(*recognition);
    buildTranslationSettings(*recognition);
    recognition->addStretch();

    buildOther(*addScrollPage(*featurePages_, {}), themes);
    buildHistory(themes, clipboardHistory);
    pluginsPage_ = pages_->count();
    buildPlugins();
    buildAbout();

    connect(navigation_, &QButtonGroup::idToggled, this, [this](int page, bool checked) {
        if (!checked) return;
        endShortcutRecording();
        pages_->setCurrentIndex(page);
        if (page == featuresPage_) featureTabs_->setCurrentIndex(Basic);
        if (page == pluginsPage_) refreshOcrEngines();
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
    historyTabs_->setMaximumWidth(390);
    historyTabs_->addTab(QStringLiteral("全部"));
    historyTabs_->addTab(QStringLiteral("截图"));
    historyTabs_->addTab(QStringLiteral("录屏"));
    historyTabs_->addTab(QStringLiteral("其他"));
    historyTabs_->addTab(QStringLiteral("剪贴板"));
    header->addWidget(historyTabs_, 1);
    header->addStretch();
    auto* directory = new QPushButton(QStringLiteral("打开输出目录"));
    directory->setMinimumHeight(32);
    header->addWidget(directory);
    auto* clipboardToggle = preferenceToggle(themes, "clipboardHistoryEnabled", &CapturePreferences::clipboardHistoryEnabled);
    auto* clipboardOption = settingsOption(QStringLiteral("记录剪贴板"), clipboardToggle,
        QStringLiteral("开启后，新复制的内容会保存在本机。关闭后暂停记录，已有历史仍可查看或清空。"));
    clipboardOption->hide();
    header->addWidget(clipboardOption);
    layout->addLayout(header);

    historyPages_ = new QStackedWidget;
    using Category = CaptureHistoryPage::Category;
    for (const auto category : {Category::All, Category::Screenshot, Category::Recording, Category::Other, Category::Clipboard}) {
        historyPages_->addWidget(new CaptureHistoryPage(themes, clipboardHistory, category, historyPages_));
    }
    constexpr auto clipboardTab = int(Category::Clipboard);
    layout->addWidget(historyPages_, 1);
    connect(historyTabs_, &QTabBar::currentChanged, this, [this, directory, clipboardOption, clipboardTab](int tab) {
        historyPages_->setCurrentIndex(tab);
        directory->setVisible(tab != clipboardTab);
        clipboardOption->setVisible(tab == clipboardTab);
        if (tab == int(Category::Screenshot)) directory->setText(QStringLiteral("打开截图目录"));
        else if (tab == int(Category::Recording)) directory->setText(QStringLiteral("打开录屏目录"));
        else directory->setText(QStringLiteral("打开输出目录"));
    });
    connect(directory, &QPushButton::clicked, this, [this, directory, clipboardTab] {
        if (historyPages_->currentIndex() != clipboardTab) {
            static_cast<CaptureHistoryPage*>(historyPages_->currentWidget())->openOutputDirectory(*directory);
        }
    });
}

void SettingsWindow::selectHistoryPage()
{
    historyTabs_->setCurrentIndex(int(CaptureHistoryPage::Category::All));
    auto* item = navigation_->button(historyPage_);
    if (item->isChecked()) static_cast<CaptureHistoryPage*>(historyPages_->currentWidget())->reload();
    else item->setChecked(true);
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

void SettingsWindow::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (pages_->currentIndex() == pluginsPage_ || (pages_->currentIndex() == featuresPage_ && featureTabs_->currentIndex() == Recognition)) refreshOcrEngines();
}

void SettingsWindow::showMessage(const QString& error)
{
    message_->setText(error);
    message_->setVisible(!error.isEmpty());
}

bool SettingsWindow::apply(CapturePreferences preferences, Change change, int shortcutRow)
{
    const auto result = applySettings_(preferences, change);
    if (result.error.isEmpty()) {
        preferences_ = std::move(preferences);
    }
    refreshControls();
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
    toolbarAppearance_->setItems(preferences_.toolbarLayout(toolbarKind_));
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
