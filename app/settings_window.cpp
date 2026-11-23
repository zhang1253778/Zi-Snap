#include "settings_window.h"

#include "capture_history.h"
#include "screen_capture.h"
#include "snowair_icons.h"
#include "text_tools.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QImageReader>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyleHints>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <array>
#include <utility>

namespace {

constexpr int sidebarWidth = 200;
constexpr int sidebarInset = 18;
constexpr int navigationHeight = 36;
constexpr int navigationGap = 4;
constexpr int contentInset = 20;
constexpr int compactRowHeight = 44;
constexpr int hotkeyRowHeight = 50;

QLabel* label(const QString& text, const char* role)
{
    auto* widget = new QLabel(text);
    widget->setObjectName(QString::fromLatin1(role));
    return widget;
}

QVBoxLayout* addPage(QStackedWidget& pages, const QString& title, const QString& description = {},
                     QPushButton* headerAction = nullptr)
{
    auto* scroll = new QScrollArea(&pages);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(new QWidget);
    auto* layout = new QVBoxLayout(scroll->widget());
    layout->setContentsMargins(contentInset, contentInset, contentInset, contentInset);
    layout->setSpacing(12);

    auto* header = new QHBoxLayout;
    header->addWidget(label(title, "pageTitle"));
    header->addStretch();
    if (headerAction) {
        headerAction->setMinimumHeight(32);
        header->addWidget(headerAction);
    }
    layout->addLayout(header);
    if (!description.isEmpty()) {
        layout->addWidget(label(description, "secondary"));
    }
    layout->addSpacing(12);
    pages.addWidget(scroll);
    return layout;
}

void addRow(QVBoxLayout& page, const QString& name, QWidget* control, int rowHeight = compactRowHeight)
{
    auto* row = new QFrame;
    row->setObjectName(QStringLiteral("settingRow"));
    row->setMinimumHeight(rowHeight);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(15, 5, 8, 5);
    auto* title = new QLabel(name);
    title->setWordWrap(true);
    title->setBuddy(control);
    layout->addWidget(title);
    layout->addStretch();
    control->setAccessibleName(name);
    if (qobject_cast<QCheckBox*>(control)) {
        layout->addSpacing(8);
    } else {
        control->setFixedWidth(160);
        control->setMinimumHeight(32);
    }
    layout->addWidget(control);
    page.addWidget(row);
}

struct PageInfo {
    const char* title;
    wchar_t icon;
};

constexpr std::array<PageInfo, 8> pageInfo{{
    {"全局热键", L'\ue64d'}, {"快捷翻译", L'\ue64e'}, {"系统按键", L'\ue66f'},
    {"外观设置", L'\ue64b'}, {"功能设置", L'\ue64c'}, {"历史记录", L'\ue61c'},
    {"插件集成", L'\ue649'}, {"关于", L'\ue636'},
}};

} // namespace

SettingsWindow::SettingsWindow(CapturePreferences preferences, ApplySettings applySettings,
                               std::function<void(CaptureMode)> startCapture)
    : preferences_(std::move(preferences)), applySettings_(std::move(applySettings))
{
    setObjectName(QStringLiteral("settingsWindow"));
    setWindowTitle(QStringLiteral("Zi-Snap 设置中心"));
    resize(856, 556);
    setMinimumWidth(640);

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
    auto* mark = label(QString(QChar(0xe636)), "brandMark");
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
        item->setProperty("glyph", int(pageInfo[i].icon));
        item->setText(name);
        item->setIconSize(QSize(18, 18));
        navigation->addWidget(item);
        navigation_->addButton(item, i);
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

    auto* resetHotkey = new QPushButton(QStringLiteral("恢复默认"));
    auto* hotkeys = addPage(*pages_, QStringLiteral("全局热键"),
                            QStringLiteral("管理系统级快捷键"), resetHotkey);
    hotkeys->addWidget(label(QStringLiteral("截图"), "secondary"));
    const auto addShortcut = [this, hotkeys](CaptureMode mode, const QString& name) {
        const int index = int(mode);
        auto* editor = new QKeySequenceEdit;
        shortcutEdits_[index] = editor;
        editor->setMaximumSequenceLength(1);
        editor->setClearButtonEnabled(true);
        if (auto* input = editor->findChild<QLineEdit*>()) {
            input->setAlignment(Qt::AlignCenter);
            input->setPlaceholderText(QStringLiteral("点击设置"));
        }
        addRow(*hotkeys, name, editor, hotkeyRowHeight);
        connect(editor, &QKeySequenceEdit::editingFinished, this, [this, index, editor] {
            auto next = preferences_;
            next.shortcuts[index] = editor->keySequence();
            if (next.shortcuts != preferences_.shortcuts) apply(next, Change::Shortcut);
        });
    };
    addShortcut(CaptureMode::Region, QStringLiteral("区域截图"));
    addShortcut(CaptureMode::Recording, QStringLiteral("屏幕录制"));
    addShortcut(CaptureMode::Demo, QStringLiteral("演示画布"));
    addShortcut(CaptureMode::FullScreen, QStringLiteral("截取全屏"));
    addShortcut(CaptureMode::Repeat, QStringLiteral("重复截图"));
    addShortcut(CaptureMode::FocusedWindow, QStringLiteral("截取焦点窗口"));
    hotkeys->addStretch();

    auto* translate = addPage(*pages_, QStringLiteral("快捷翻译"));
    auto* openTranslation = new QPushButton(QStringLiteral("打开翻译窗口"));
    addRow(*translate, QStringLiteral("文字翻译"), openTranslation);
    connect(openTranslation, &QPushButton::clicked, this, [] { showTextTools(); });
    translate->addStretch();

    auto* keys = addPage(*pages_, QStringLiteral("系统按键"), QStringLiteral("截图工具内可用的快捷键"));
    addRow(*keys, QStringLiteral("取消截图"), label(QStringLiteral("Esc"), "keyValue"));
    addRow(*keys, QStringLiteral("复制选区"), label(QStringLiteral("Return"), "keyValue"));
    addRow(*keys, QStringLiteral("撤销标注"), label(QKeySequence(QKeySequence::Undo).toString(QKeySequence::NativeText), "keyValue"));
    addRow(*keys, QStringLiteral("保存选区"), label(QKeySequence(QKeySequence::Save).toString(QKeySequence::NativeText), "keyValue"));
    keys->addStretch();

    auto* appearance = addPage(*pages_, QStringLiteral("外观设置"));
    theme_ = new QComboBox;
    theme_->addItem(QStringLiteral("跟随系统"), int(Qt::ColorScheme::Unknown));
    theme_->addItem(QStringLiteral("浅色"), int(Qt::ColorScheme::Light));
    theme_->addItem(QStringLiteral("深色"), int(Qt::ColorScheme::Dark));
    addRow(*appearance, QStringLiteral("主题"), theme_);
    appearance->addStretch();

    auto* resetFeatures = new QPushButton(QStringLiteral("恢复默认"));
    auto* features = addPage(*pages_, QStringLiteral("功能设置"), {}, resetFeatures);
    features->addWidget(label(QStringLiteral("截图"), "secondary"));
    snap_ = new QCheckBox;
    snapToElements_ = new QCheckBox;
    copy_ = new QCheckBox;
    addRow(*features, QStringLiteral("悬停时自动框选窗口"), snap_);
    addRow(*features, QStringLiteral("识别窗口内部控件"), snapToElements_);
#ifdef Q_OS_MACOS
    auto* elementAccess = new QPushButton(QStringLiteral("请求权限"));
    addRow(*features, QStringLiteral("控件识别所需的辅助功能权限"), elementAccess);
    connect(elementAccess, &QPushButton::clicked, this, [this] {
        showMessage(requestWindowElementAccess()
            ? QStringLiteral("辅助功能权限已开启。")
            : QStringLiteral("请在系统设置的辅助功能中允许 Zi-Snap。未授权时仍可框选整个窗口。"));
    });
#endif
    addRow(*features, QStringLiteral("保存成功后同时复制图片"), copy_);
    recordHistory_ = new QCheckBox;
    addRow(*features, QStringLiteral("记录已保存的截图"), recordHistory_);
    features->addWidget(label(QStringLiteral("其他功能"), "secondary"));
    using ToolbarAlignment = CapturePreferences::ToolbarAlignment;
    toolbarAlignment_ = new QComboBox;
    toolbarAlignment_->addItem(QStringLiteral("左对齐"), int(ToolbarAlignment::Left));
    toolbarAlignment_->addItem(QStringLiteral("右对齐"), int(ToolbarAlignment::Right));
    toolbarAlignment_->addItem(QStringLiteral("居中"), int(ToolbarAlignment::Center));
    addRow(*features, QStringLiteral("工具栏对齐"), toolbarAlignment_);
    auto* tryCapture = new QPushButton(QStringLiteral("开始截图"));
    connect(tryCapture, &QPushButton::clicked, this, [startCapture = std::move(startCapture)] {
        startCapture(CaptureMode::Region);
    });
    addRow(*features, QStringLiteral("区域截图"), tryCapture);
    features->addWidget(label(QStringLiteral("文件输出"), "secondary"));
    screenshotRadius_ = new QSpinBox;
    screenshotRadius_->setRange(0, 32);
    screenshotRadius_->setSuffix(QStringLiteral(" px"));
    addRow(*features, QStringLiteral("截图导出圆角"), screenshotRadius_);
    features->addWidget(label(QStringLiteral("视频录制与演示"), "secondary"));
    recordFps_ = new QSpinBox;
    recordFps_->setRange(2, 12);
    recordFps_->setSuffix(QStringLiteral(" 帧/秒"));
    whiteboard_ = new QCheckBox;
    addRow(*features, QStringLiteral("AVI 录制帧率"), recordFps_);
    addRow(*features, QStringLiteral("演示画布使用白板背景"), whiteboard_);
    features->addStretch();

    auto* history = addPage(*pages_, QStringLiteral("历史记录"));
    historyPage_ = pages_->count() - 1;
    historyFilter_ = new QLineEdit;
    historyFilter_->setObjectName(QStringLiteral("historyFilter"));
    historyFilter_->setPlaceholderText(QStringLiteral("按文件名搜索"));
    historyFilter_->setAccessibleName(QStringLiteral("搜索截图历史"));
    history->addWidget(historyFilter_);
    historyList_ = new QListWidget;
    historyList_->setObjectName(QStringLiteral("captureHistory"));
    historyList_->setAccessibleName(QStringLiteral("已保存截图"));
    historyList_->setAlternatingRowColors(true);
    history->addWidget(historyList_, 1);
    historyStatus_ = label({}, "secondary");
    historyStatus_->setWordWrap(true);
    history->addWidget(historyStatus_);
    auto* historyActions = new QHBoxLayout;
    auto* openImage = new QPushButton(QStringLiteral("打开图片"));
    auto* openDirectory = new QPushButton(QStringLiteral("打开所在目录"));
    historyActions->addWidget(openImage);
    historyActions->addWidget(openDirectory);
    historyActions->addStretch();
    history->addLayout(historyActions);
    openImage->setEnabled(false);
    openDirectory->setEnabled(false);
    connect(historyFilter_, &QLineEdit::textChanged, this, &SettingsWindow::refreshHistory);
    connect(historyList_, &QListWidget::currentItemChanged, this, [openImage, openDirectory](QListWidgetItem* item) {
        openImage->setEnabled(item != nullptr);
        openDirectory->setEnabled(item != nullptr);
    });
    connect(historyList_, &QListWidget::itemActivated, this, [this] { openSavedCapture(false); });
    connect(openImage, &QPushButton::clicked, this, [this] { openSavedCapture(false); });
    connect(openDirectory, &QPushButton::clicked, this, [this] { openSavedCapture(true); });
    auto* plugins = addPage(*pages_, QStringLiteral("插件集成"));
#ifdef Q_OS_MACOS
    addRow(*plugins, QStringLiteral("OCR 后端"), label(QStringLiteral("系统 Vision / Tesseract"), "keyValue"));
#elif defined(Q_OS_WIN) && __has_include(<winrt/Windows.Media.Ocr.h>)
    addRow(*plugins, QStringLiteral("OCR 后端"), label(QStringLiteral("系统 OCR / Tesseract"), "keyValue"));
#else
    addRow(*plugins, QStringLiteral("OCR 后端"), label(QStringLiteral("本机 Tesseract"), "keyValue"));
#endif
    auto* imageOcr = new QPushButton(QStringLiteral("打开图片"));
    addRow(*plugins, QStringLiteral("图片文字识别"), imageOcr);
    connect(imageOcr, &QPushButton::clicked, this, [this] {
        auto* dialog = new QFileDialog(this, QStringLiteral("选择 OCR 图片"));
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setFileMode(QFileDialog::ExistingFile);
        dialog->setNameFilter(QStringLiteral("图片 (*.png *.jpg *.jpeg *.webp *.bmp)"));
        connect(dialog, &QFileDialog::fileSelected, this, [this](const QString& path) {
            QImageReader reader(path);
            reader.setAutoTransform(true);
            auto image = reader.read();
            if (image.isNull()) showMessage(QStringLiteral("无法读取所选图片。"));
            else showTextTools(std::move(image), false);
        });
        dialog->open();
    });
    plugins->addStretch();
    auto* about = addPage(*pages_, QStringLiteral("关于"));
    about->addWidget(label(QStringLiteral("Zi-Snap %1").arg(QApplication::applicationVersion()), "brandText"));
    about->addWidget(label(QStringLiteral("界面设计参考 SnowAir Lite。"), "secondary"));
    about->addStretch();

    connect(navigation_, &QButtonGroup::idToggled, this, [this](int page, bool checked) {
        if (!checked) return;
        pages_->setCurrentIndex(page);
        if (page == historyPage_) refreshHistory();
    });
    connect(resetHotkey, &QPushButton::clicked, this, [this] {
        auto next = preferences_;
        next.shortcuts = CapturePreferences{}.shortcuts;
        apply(next, Change::Shortcut);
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
        next.toolbarAlignment = static_cast<ToolbarAlignment>(toolbarAlignment_->currentData().toInt());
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
    connect(resetFeatures, &QPushButton::clicked, this, [this] {
        auto next = preferences_;
        const CapturePreferences defaults;
        next.snapToWindows = defaults.snapToWindows;
        next.snapToElements = defaults.snapToElements;
        next.copyAutomatically = defaults.copyAutomatically;
        next.recordHistory = defaults.recordHistory;
        next.recordFramesPerSecond = defaults.recordFramesPerSecond;
        next.screenshotCornerRadius = defaults.screenshotCornerRadius;
        next.whiteboard = defaults.whiteboard;
        next.toolbarAlignment = defaults.toolbarAlignment;
        apply(next);
    });
    connect(QApplication::styleHints(), &QStyleHints::colorSchemeChanged,
            this, &SettingsWindow::refreshTheme);
    refreshControls();
    refreshTheme();
}

void SettingsWindow::selectHistoryPage()
{
    auto* item = navigation_->button(historyPage_);
    if (item->isChecked()) refreshHistory();
    else item->setChecked(true);
}

void SettingsWindow::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (pages_->currentIndex() == historyPage_) refreshHistory();
}

void SettingsWindow::refreshHistory()
{
    const auto filter = historyFilter_->text().trimmed();
    historyList_->clear();
    for (const auto& record : savedCaptures()) {
        const auto name = QFileInfo(record.path).fileName();
        if (!name.contains(filter, Qt::CaseInsensitive)) continue;
        const auto description = QStringLiteral("%1   ·   %2 × %3   ·   %4")
            .arg(name).arg(record.size.width()).arg(record.size.height())
            .arg(record.savedAt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")));
        auto* item = new QListWidgetItem(description, historyList_);
        item->setData(Qt::UserRole, record.path);
        item->setToolTip(record.path);
    }
    historyStatus_->setText(historyList_->count() > 0 ? QString{}
        : filter.isEmpty() ? QStringLiteral("还没有已保存的截图。") : QStringLiteral("未找到匹配的文件。"));
}

void SettingsWindow::openSavedCapture(bool directory)
{
    const auto* item = historyList_->currentItem();
    if (!item) return;
    const QFileInfo file(item->data(Qt::UserRole).toString());
    const QString target = directory ? file.absolutePath() : file.absoluteFilePath();
    if (!QFileInfo::exists(target)) {
        historyStatus_->setText(QStringLiteral("文件或目录已移动或删除。"));
        return;
    }
    if (!directory && file.suffix().compare(QStringLiteral("png"), Qt::CaseInsensitive) != 0) {
        historyStatus_->setText(QStringLiteral("请在所在目录中查看此截图。"));
        return;
    }
    historyStatus_->setText(QDesktopServices::openUrl(QUrl::fromLocalFile(target)) ? QString{}
        : QStringLiteral("系统无法打开此文件或目录。"));
}

void SettingsWindow::setShortcutUnavailable(bool unavailable)
{
    shortcutUnavailable_ = unavailable;
    showMessage();
}

void SettingsWindow::showMessage(const QString& error)
{
    const QString message = error.isEmpty() && shortcutUnavailable_
        ? QStringLiteral("部分已保存的全局热键当前未启用。请检查截图热键设置。") : error;
    message_->setText(message);
    message_->setVisible(!message.isEmpty());
}

void SettingsWindow::apply(CapturePreferences preferences, Change change)
{
    const QString error = applySettings_(preferences, change);
    if (error.isEmpty()) {
        preferences_ = std::move(preferences);
    }
    refreshControls();
    refreshTheme();
    showMessage(error);
}

void SettingsWindow::refreshControls()
{
    for (int i = 0; i < captureModeCount; ++i) {
        const QSignalBlocker shortcutGuard(shortcutEdits_[i]);
        shortcutEdits_[i]->setKeySequence(preferences_.shortcuts[i]);
    }
    const QSignalBlocker themeGuard(theme_);
    const QSignalBlocker snapGuard(snap_);
    const QSignalBlocker snapToElementsGuard(snapToElements_);
    const QSignalBlocker copyGuard(copy_);
    const QSignalBlocker historyGuard(recordHistory_);
    const QSignalBlocker fpsGuard(recordFps_);
    const QSignalBlocker radiusGuard(screenshotRadius_);
    const QSignalBlocker whiteboardGuard(whiteboard_);
    const QSignalBlocker alignmentGuard(toolbarAlignment_);
    theme_->setCurrentIndex(theme_->findData(int(preferences_.theme)));
    snap_->setChecked(preferences_.snapToWindows);
    snapToElements_->setChecked(preferences_.snapToElements);
    snapToElements_->setEnabled(preferences_.snapToWindows);
    copy_->setChecked(preferences_.copyAutomatically);
    recordHistory_->setChecked(preferences_.recordHistory);
    recordFps_->setValue(preferences_.recordFramesPerSecond);
    screenshotRadius_->setValue(preferences_.screenshotCornerRadius);
    whiteboard_->setChecked(preferences_.whiteboard);
    toolbarAlignment_->setCurrentIndex(toolbarAlignment_->findData(int(preferences_.toolbarAlignment)));
}

void SettingsWindow::refreshTheme()
{
    const auto scheme = preferences_.theme == Qt::ColorScheme::Unknown
        ? QApplication::styleHints()->colorScheme() : preferences_.theme;
    const bool dark = scheme == Qt::ColorScheme::Dark;
    const QString foreground = dark ? QStringLiteral("#fafafa") : QStringLiteral("#18181b");
    const QString secondary = dark ? QStringLiteral("#a1a1aa") : QStringLiteral("#52525b");
    const QString card = dark ? QStringLiteral("#171717") : QStringLiteral("#ffffff");
    const QString border = dark ? QStringLiteral("#404040") : QStringLiteral("#e4e4e7");
    const QString selected = dark ? QStringLiteral("#424242") : QStringLiteral("#e5e5e5");
    const QString canvas = dark ? QStringLiteral("#262626") : QStringLiteral("#f3f3f3");
    setStyleSheet(QStringLiteral(R"QSS(
        QWidget#settingsWindow { background: %1; }
        QFrame#settingsCard { background: %2; border-radius: 16px; }
        QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; }
        QFrame#settingRow { border: 1px solid %3; border-radius: 14px; background: %2; }
        QListWidget#captureHistory {
            color: %4; background: %2; alternate-background-color: %1;
            selection-color: %4; selection-background-color: %6;
            border: 1px solid %3; border-radius: 8px;
        }
        QLabel, QPushButton, QComboBox, QCheckBox, QLineEdit { color: %4; font-size: 13px; }
        QLabel#secondary, QLabel#version { color: %5; font-size: 12px; }
        QLabel#version { font-size: 11px; }
        QLabel#brandMark { color: #34c759; }
        QLabel#brandText { font-size: 16px; }
        QLabel#pageTitle { font-size: 18px; }
        QLabel#keyValue { color: %5; }
        QLabel#message { color: #c45e20; padding: 6px 20px 12px; }
        QPushButton, QComboBox, QKeySequenceEdit QLineEdit, QLineEdit#historyFilter {
            border: 1px solid %3; border-radius: 8px; padding: 0 10px; background: %2;
        }
        QComboBox, QKeySequenceEdit QLineEdit, QLineEdit#historyFilter { min-height: 30px; }
        QKeySequenceEdit QLineEdit { color: %4; }
        QPushButton:hover, QComboBox:hover { background: %6; }
        QPushButton:disabled { color: %5; background: %2; }
        QPushButton#navigationItem {
            border: 0; border-radius: 10px; text-align: left; background: transparent; color: %5;
        }
        QPushButton#navigationItem:hover, QPushButton#navigationItem:checked { background: %6; color: %4; }
    )QSS").arg(canvas, card, border, foreground, secondary, selected));
    for (auto* item : findChildren<QPushButton*>(QStringLiteral("navigationItem"))) {
        item->setIcon(snowAirIcon(wchar_t(item->property("glyph").toInt()), 18, QColor(secondary)));
    }
}
