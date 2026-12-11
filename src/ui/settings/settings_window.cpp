#include "settings/settings_window.h"

#include "imaging/image_io.h"
#include "editor/image_workspace.h"
#include "overlay/capture_toolbar_widgets.h"
#include "platform/screen_capture.h"
#include "text/model_manager.h"
#include "text/translation_service.h"
#include "text/update_checker.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"
#include "text/text_tools.h"
#include "translation_key.h"
#include "history/capture_history_page.h"
#include "common/popup_menu.h"
#include "common/prop_slider.h"
#include "text/quick_translation_page.h"
#include "settings/settings_controls.h"
#include "settings/toolbar_appearance.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDialog>
#include <QToolButton>
#include <QDesktopServices>
#include <QUrl>
#include <QPainter>
#include <QPlainTextEdit>
#include <QStyle>
#include <QTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStringList>
#include <QStandardPaths>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrentRun>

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
enum FeatureTab { Basic, Recording, Output, Recognition, Other };

QLabel* label(const QString& text, const char* role)
{
    auto* widget = new QLabel(text);
    widget->setObjectName(QString::fromLatin1(role));
    return widget;
}

QVBoxLayout* addScrollPage(QStackedWidget& pages, QMargins margins)
{
    auto* scroll = new QScrollArea(&pages);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(new QWidget);
    auto* layout = new QVBoxLayout(scroll->widget());
    layout->setContentsMargins(margins);
    layout->setSpacing(12);
    pages.addWidget(scroll);
    return layout;
}

QVBoxLayout* addPage(QStackedWidget& pages, const QString& title, const QString& description = {},
                     QPushButton* headerAction = nullptr)
{
    auto* layout = addScrollPage(pages, {contentInset, contentInset, contentInset, contentInset});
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
    return layout;
}

QTabBar* settingsTabs(const QString& name, const QString& accessibleName)
{
    auto* tabs = new SegmentedTabBar(SegmentedTabBar::TrackStyle::Canvas);
    tabs->setObjectName(name);
    tabs->setAccessibleName(accessibleName);
    return tabs;
}

void addRow(QVBoxLayout& page, const QString& name, QWidget* control, int rowHeight = compactRowHeight,
            QLabel* message = nullptr)
{
    auto* row = new QFrame;
    row->setObjectName(QStringLiteral("settingRow"));
    row->setMinimumHeight(rowHeight);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(15, 5, 8, 5);
    auto* title = new QLabel(name);
    title->setWordWrap(true);
    title->setBuddy(control);
    if (message) {
        auto* text = new QVBoxLayout;
        text->setSpacing(3);
        text->addWidget(title);
        text->addWidget(message);
        layout->addLayout(text, 1);
    } else {
        layout->addWidget(title, 1);
    }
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

QFrame* featureField(const QString& name, QWidget* control)
{
    auto* card = new QFrame;
    card->setObjectName(QStringLiteral("featureField"));
    auto* content = new QVBoxLayout(card);
    content->setContentsMargins(12, 9, 12, 10);
    content->setSpacing(6);
    auto* title = label(name, "featureFieldLabel");
    title->setBuddy(control);
    title->setWordWrap(true);
    control->setAccessibleName(name);
    control->setMinimumHeight(32);
    content->addWidget(title);
    content->addWidget(control);
    return card;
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

namespace {

QGridLayout* optionGrid(QVBoxLayout& page, const QString& title = {})
{
    if (!title.isEmpty()) page.addWidget(label(title, "secondary"));
    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(12);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    page.addLayout(grid);
    return grid;
}

void option(QGridLayout& grid, const QString& title, QWidget* control, const QString& help = {})
{
    const int index = grid.count();
    grid.addWidget(settingsOption(title, control, help), index / 2, index % 2);
}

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

template <typename T>
QComboBox* SettingsWindow::preferenceChoice(const char* name, T CapturePreferences::* member, const QStringList& labels)
{
    auto* control = new SettingsComboBox;
    control->setObjectName(QString::fromLatin1(name));
    for (int index = 0; index < labels.size(); ++index) control->addItem(labels.at(index), index);
    refreshPreferences_.append([this, control, member] {
        const QSignalBlocker guard(control);
        control->setCurrentIndex(control->findData(int(preferences_.*member)));
    });
    connect(control, &QComboBox::currentIndexChanged, this, [this, control, member] {
        auto next = preferences_;
        next.*member = T(control->currentData().toInt());
        apply(next);
    });
    return control;
}

void SettingsWindow::buildBasic(QVBoxLayout& page, ThemeManager& themes)
{
    auto* capture = optionGrid(page, QStringLiteral("截图"));
    snap_ = new SettingsToggle(themes);
    snap_->setObjectName(QStringLiteral("snapToWindows"));
    snapToElements_ = new SettingsToggle(themes);
    snapToElements_->setObjectName(QStringLiteral("snapToElements"));
    option(*capture, QStringLiteral("自动框选窗口"), snap_);
    option(*capture, QStringLiteral("识别窗口控件"), snapToElements_, QStringLiteral("开启后可选取窗口内部控件；macOS 需要辅助功能权限。"));
    option(*capture, QStringLiteral("截图完成执行"), preferenceChoice("captureFinishAction", &CapturePreferences::finishAction,
        {QStringLiteral("仅复制图片"), QStringLiteral("保存并复制图片"), QStringLiteral("保存并复制文件")}),
        QStringLiteral("点击完成或双击选区时执行。保存位置和命名沿用文件输出设置。"));
    option(*capture, QStringLiteral("取消截图确认"), preferenceToggle(themes, "cancelConfirmDialog", &CapturePreferences::cancelConfirmDialog),
        QStringLiteral("选区内存在未保存的标注时，取消前先确认，避免误触丢失内容。"));
#ifdef Q_OS_MACOS
    auto* permission = new QPushButton(QStringLiteral("请求权限"));
    option(*capture, QStringLiteral("辅助功能权限"), permission);
    connect(permission, &QPushButton::clicked, this, [this] {
        showMessage(requestWindowElementAccess() ? QStringLiteral("辅助功能权限已开启。")
            : QStringLiteral("请在系统设置的辅助功能中允许 Zi-Snap。"));
    });
#endif
    auto* pin = optionGrid(page, QStringLiteral("贴图"));
    option(*pin, QStringLiteral("自动文本识别"), preferenceToggle(themes, "pinAutoOcr", &CapturePreferences::pinAutoOcr),
        QStringLiteral("贴图创建后可在窗口内直接识别文字。"));
    option(*pin, QStringLiteral("滚动后执行"), preferenceChoice("pinWheelAction", &CapturePreferences::pinWheel,
        {QStringLiteral("光标处缩放"), QStringLiteral("裁切缩放"), QStringLiteral("调整透明度")}));
    option(*pin, QStringLiteral("自动适应屏幕"), preferenceToggle(themes, "pinAutoFit", &CapturePreferences::pinAutoFit));
    option(*pin, QStringLiteral("双击后执行"), preferenceChoice("pinDoubleClick", &CapturePreferences::pinCloseOnDoubleClick,
        {QStringLiteral("切换缩略图"), QStringLiteral("关闭贴图")}));
    auto* demo = optionGrid(page, QStringLiteral("演示画布"));
    whiteboard_ = new SettingsToggle(themes);
    option(*demo, QStringLiteral("白板背景"), whiteboard_);
    option(*demo, QStringLiteral("默认工具"), preferenceChoice("demoDefaultTool", &CapturePreferences::demoDefaultTool,
        {QStringLiteral("渐隐画笔（激光笔）"), QStringLiteral("常规画笔"), QStringLiteral("无")}));
    option(*demo, QStringLiteral("贴边行为"), preferenceChoice("demoEdgeBehavior", &CapturePreferences::demoEdgeBehavior,
        {QStringLiteral("贴边吸附"), QStringLiteral("贴边自动收起"), QStringLiteral("关闭")}));
    page.addStretch();
}

void SettingsWindow::buildRecording(QVBoxLayout& page, ThemeManager& themes)
{
    auto* video = optionGrid(page, QStringLiteral("视频录制"));
    auto* format = new SettingsComboBox;
    format->setObjectName(QStringLiteral("defaultRecordingFormat"));
    for (const auto& entry : supportedRecordingFormats()) format->addItem(entry.label, int(entry.id));
    option(*video, QStringLiteral("默认录制格式"), format);
    refreshPreferences_.append([this, format] {
        const QSignalBlocker guard(format);
        format->setCurrentIndex(format->findData(int(preferences_.recordingFormat)));
    });
    connect(format, &QComboBox::currentIndexChanged, this, [this, format] {
        auto next = preferences_;
        next.recordingFormat = RecordingFormat(format->currentData().toInt());
        apply(next);
    });
    recordFps_ = new QSpinBox;
    recordFps_->setObjectName(QStringLiteral("recordingFrameRate"));
    recordFps_->setRange(2, 12);
    recordFps_->setSuffix(QStringLiteral(" 帧/秒"));
    recordFps_->setKeyboardTracking(false);
    option(*video, QStringLiteral("录制帧率"), recordFps_, QStringLiteral("当前采集器支持 2–12 帧/秒；此设置应用于视频和 GIF。"));
    auto* audio = optionGrid(page, QStringLiteral("音频"));
#ifdef Q_OS_MACOS
    auto* system = preferenceToggle(themes, "defaultSystemAudio", &CapturePreferences::recordSystemAudio);
    auto* microphone = preferenceToggle(themes, "defaultMicrophone", &CapturePreferences::recordMicrophone);
    option(*audio, QStringLiteral("录制系统声音"), system, QStringLiteral("仅 MP4 支持音频。开始录制前可在工具栏临时调整。"));
    option(*audio, QStringLiteral("录制麦克风"), microphone, QStringLiteral("需要 macOS 15 或更新版本，以及麦克风权限。"));
    const auto refresh = [format, system, microphone] {
        const bool mp4 = RecordingFormat(format->currentData().toInt()) == RecordingFormat::Mp4;
        system->setEnabled(mp4);
        microphone->setEnabled(mp4 && microphoneCaptureAvailable());
    };
    refreshPreferences_.append(refresh);
    connect(format, &QComboBox::currentIndexChanged, this, refresh);
#endif
    auto* behavior = optionGrid(page, QStringLiteral("录制交互"));
    option(*behavior, QStringLiteral("默认开启鼠标穿透"), preferenceToggle(themes, "recordDefaultPierce", &CapturePreferences::recordDefaultPierce),
        QStringLiteral("开启录屏标注层时默认透传鼠标点击到底层窗口。"));
    option(*behavior, QStringLiteral("录制时隐藏工具栏"), preferenceToggle(themes, "hideToolbarInRecord", &CapturePreferences::hideToolbarInRecord));
    page.addStretch();
}

void SettingsWindow::buildOther(QVBoxLayout& page, ThemeManager& themes)
{
    auto* grid = optionGrid(page);
    option(*grid, QStringLiteral("功能说明"), preferenceToggle(themes, "featureTips", &CapturePreferences::featureTips));
    option(*grid, QStringLiteral("悬停预览"), preferenceToggle(themes, "historyHoverPreview", &CapturePreferences::historyHoverPreview),
        QStringLiteral("悬停在历史记录或剪贴板卡片上时显示大图或文字预览。"));
    option(*grid, QStringLiteral("快捷键提示"), preferenceToggle(themes, "shortcutTips", &CapturePreferences::shortcutTips));
    option(*grid, QStringLiteral("记忆工具样式"), preferenceToggle(themes, "rememberToolStyle", &CapturePreferences::rememberToolStyle));
    option(*grid, QStringLiteral("全屏时暂停热键"), preferenceToggle(themes, "pauseHotkeyInFullscreen", &CapturePreferences::pauseHotkeyInFullscreen));
    option(*grid, QStringLiteral("静默截图"), preferenceToggle(themes, "silentCapture", &CapturePreferences::silentCapture));
    toolbarAlignment_ = new SettingsComboBox;
    toolbarAlignment_->setObjectName(QStringLiteral("toolbarAlignment"));
    toolbarAlignment_->addItem(QStringLiteral("左对齐"), int(CapturePreferences::ToolbarAlignment::Left));
    toolbarAlignment_->addItem(QStringLiteral("右对齐"), int(CapturePreferences::ToolbarAlignment::Right));
    toolbarAlignment_->addItem(QStringLiteral("居中"), int(CapturePreferences::ToolbarAlignment::Center));
    option(*grid, QStringLiteral("工具栏对齐"), toolbarAlignment_);
    page.addStretch();
}

void SettingsWindow::buildPlugins()
{
    auto* refresh = new QPushButton(QStringLiteral("刷新状态"));
    refresh->setObjectName(QStringLiteral("refreshPluginStatus"));
    auto* page = addPage(*pages_, QStringLiteral("插件集成"), QStringLiteral("本地识别引擎与离线模型组件"), refresh);
    connect(refresh, &QPushButton::clicked, this, &SettingsWindow::refreshOcrEngines);

    auto* summary = label(QStringLiteral("组件目录：%1").arg(ModelManager::directory()), "secondary");
    summary->setObjectName(QStringLiteral("pluginDirectoryLabel"));
    summary->setWordWrap(true);
    page->addWidget(summary);

    const auto card = [page](const QString& title, const QString& description) {
        auto* frame = new QFrame;
        frame->setObjectName(QStringLiteral("pluginCard"));
        auto* layout = new QVBoxLayout(frame);
        layout->setContentsMargins(16, 14, 16, 14);
        layout->setSpacing(8);
        layout->addWidget(label(title, "pluginTitle"));
        auto* detail = label(description, "secondary");
        detail->setWordWrap(true);
        layout->addWidget(detail);
        page->addWidget(frame);
        return layout;
    };

    auto* native = card(QStringLiteral("系统文字识别"), QStringLiteral("使用当前系统提供的离线神经网络识别引擎，无需在应用内下载模型。"));
    auto* nativeStatus = label(QStringLiteral("等待检测"), "pluginStatus");
    nativeStatus->setObjectName(QStringLiteral("nativeOcrStatus"));
    native->addWidget(nativeStatus);
    engineStatuses_.append(nativeStatus);
    auto* test = new QPushButton(QStringLiteral("打开图片识别"));
    test->setObjectName(QStringLiteral("testOcrImage"));
    native->addWidget(test, 0, Qt::AlignRight);
    connect(test, &QPushButton::clicked, this, [this] {
        auto* dialog = new QFileDialog(this, QStringLiteral("选择 OCR 图片"));
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setFileMode(QFileDialog::ExistingFile);
        dialog->setNameFilter(ImageIO::openFilter());
        connect(dialog, &QFileDialog::fileSelected, this, [this](const QString& path) {
            auto image = ImageIO::read(path);
            if (image.isNull()) showMessage(QStringLiteral("无法读取所选图片。"));
            else showTextTools(std::move(image), false);
        });
        dialog->open();
    });

    auto* tesseract = card(QStringLiteral("Tesseract 文字识别模型"), QStringLiteral("自动扫描本机 tessdata 及组件目录中的 .traineddata 语言包。"));
    auto* tesseractStatus = label(QStringLiteral("等待检测"), "pluginStatus");
    tesseractStatus->setObjectName(QStringLiteral("tesseractOcrStatus"));
    tesseractStatus->setWordWrap(true);
    tesseract->addWidget(tesseractStatus);
    engineStatuses_.append(tesseractStatus);
    const auto langs = ModelManager::installedTesseractLanguages();
    auto* langBadge = label(langs.isEmpty() ? QStringLiteral("当前目录尚未检测到额外语言包")
                                            : QStringLiteral("已检测语言包：%1").arg(langs.join(QStringLiteral(" · "))), "secondary");
    langBadge->setObjectName(QStringLiteral("tesseractModelBadges"));
    langBadge->setWordWrap(true);
    tesseract->addWidget(langBadge);

    auto* offline = card(QStringLiteral("翻译与词典服务"), QStringLiteral("支持谷歌与 MyMemory 自动回退、LibreTranslate 和 OpenAI 兼容接口。"));
    auto* configure = new QPushButton(QStringLiteral("配置翻译服务"));
    configure->setObjectName(QStringLiteral("configurePluginTranslation"));
    offline->addWidget(configure, 0, Qt::AlignRight);
    connect(configure, &QPushButton::clicked, this, &SettingsWindow::selectTranslationSettings);

    auto* dirActions = new QHBoxLayout;
    dirActions->setSpacing(8);
    auto* chooseDir = new QPushButton(QStringLiteral("自定义组件目录"));
    chooseDir->setObjectName(QStringLiteral("choosePluginDirectory"));
    chooseDir->setMinimumHeight(32);
    auto* openDir = new QPushButton(QStringLiteral("打开组件目录"));
    openDir->setObjectName(QStringLiteral("openPluginDirectory"));
    openDir->setMinimumHeight(32);
    dirActions->addWidget(chooseDir);
    dirActions->addWidget(openDir);
    dirActions->addStretch();
    page->addLayout(dirActions);

    connect(chooseDir, &QPushButton::clicked, this, [this, summary, langBadge] {
        const QString picked = QFileDialog::getExistingDirectory(this, QStringLiteral("选择模型与组件目录"), ModelManager::directory());
        if (picked.isEmpty()) return;
        QString error;
        if (ModelManager::migrateDirectory(picked, &error)) {
            summary->setText(QStringLiteral("组件目录：%1").arg(ModelManager::directory()));
            const auto nextLangs = ModelManager::installedTesseractLanguages();
            langBadge->setText(nextLangs.isEmpty() ? QStringLiteral("当前目录尚未检测到额外语言包")
                                                   : QStringLiteral("已检测语言包：%1").arg(nextLangs.join(QStringLiteral(" · "))));
            showMessage(QStringLiteral("已更新组件目录。"));
        } else {
            showMessage(error);
        }
    });
    connect(openDir, &QPushButton::clicked, this, [] {
        const QString dir = ModelManager::directory();
        QDir().mkpath(dir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    page->addStretch();
}

void SettingsWindow::buildAbout()
{
    auto* wrapper = new QWidget;
    pages_->addWidget(wrapper);
    auto* page = new QVBoxLayout(wrapper);
    page->setContentsMargins(contentInset, contentInset, contentInset, contentInset);
    page->setSpacing(0);

    page->addSpacing(12);
    auto* logo = label(QString(QChar(SnowAirIcon::Logo)), "brandMark");
    logo->setFont(snowAirIconFont(56));
    logo->setAlignment(Qt::AlignCenter);
    page->addWidget(logo);

    page->addSpacing(4);
    auto* title = label(QStringLiteral("Zi-Snap"), "brandText");
    auto titleFont = title->font();
    titleFont.setPixelSize(46);
    title->setFont(titleFont);
    title->setAlignment(Qt::AlignCenter);
    page->addWidget(title);

    page->addSpacing(14);
    auto* badges = new QHBoxLayout;
    badges->setSpacing(9);
    badges->addStretch();
    const auto addBadge = [&](const QString& text, const char* name) {
        auto* badge = new QLabel(text);
        badge->setObjectName(QString::fromLatin1(name));
        badge->setFixedHeight(22);
        badge->setAlignment(Qt::AlignCenter);
        badges->addWidget(badge);
    };
    addBadge(QStringLiteral("v%1").arg(QApplication::applicationVersion()), "aboutVersionBadge");
#ifdef Q_OS_MACOS
    addBadge(QStringLiteral("macOS · Qt %1").arg(QString::fromLatin1(qVersion())), "aboutPlatformBadge");
#else
    addBadge(QStringLiteral("Desktop · Qt %1").arg(QString::fromLatin1(qVersion())), "aboutPlatformBadge");
#endif
    badges->addStretch();
    page->addLayout(badges);

    page->addSpacing(14);
    auto* slogan = new QLabel(QStringLiteral("轻巧、顺手的跨平台截图 · 标注 · 贴图 · 录屏工具"));
    slogan->setAlignment(Qt::AlignCenter);
    page->addWidget(slogan);

    page->addStretch(1);

    auto* actions = new QHBoxLayout;
    actions->setSpacing(10);
    actions->addStretch();
    auto* checkUpdate = new QPushButton(QStringLiteral("检查更新"));
    checkUpdate->setObjectName(QStringLiteral("aboutCheckUpdate"));
    checkUpdate->setProperty("buttonVariant", QStringLiteral("primary"));
    checkUpdate->setFixedHeight(36);
    checkUpdate->setIconSize(QSize(15, 15));
    const auto bindPrimaryIcon = [this](QPushButton* btn, wchar_t glyph) {
        const auto refresh = [this, btn, glyph] {
            btn->setIcon(snowAirIcon(glyph, 15, themes_.tokens().primaryForeground));
        };
        connect(&themes_, &ThemeManager::themeChanged, btn, refresh);
        refresh();
    };
    bindPrimaryIcon(checkUpdate, SnowAirIcon::Refresh);

    auto* downloadUpdate = new QPushButton(QStringLiteral("前往下载"));
    downloadUpdate->setObjectName(QStringLiteral("aboutDownloadUpdate"));
    downloadUpdate->setProperty("buttonVariant", QStringLiteral("outline"));
    downloadUpdate->setFixedHeight(36);
    downloadUpdate->hide();
    auto downloadUrl = std::make_shared<QUrl>(UpdateChecker::releasesPageUrl());
    connect(downloadUpdate, &QPushButton::clicked, this, [downloadUrl] {
        QDesktopServices::openUrl(*downloadUrl);
    });

    if (!updateChecker_) updateChecker_ = new UpdateChecker(this);
    auto* spinTimer = new QTimer(this);
    spinTimer->setInterval(100);
    auto spinStep = std::make_shared<int>(0);
    connect(spinTimer, &QTimer::timeout, this, [this, checkUpdate, spinStep] {
        *spinStep = (*spinStep + 1) % int(SnowAirIcon::LoadingFrames.size());
        checkUpdate->setIcon(snowAirIcon(SnowAirIcon::LoadingFrames[*spinStep], 15, themes_.tokens().primaryForeground));
    });

    auto* status = label(QStringLiteral("当前版本 v%1").arg(QApplication::applicationVersion()), "secondary");
    status->setObjectName(QStringLiteral("aboutUpdateStatus"));
    status->setAlignment(Qt::AlignCenter);
    status->setWordWrap(true);

    connect(checkUpdate, &QPushButton::clicked, this, [this, checkUpdate, downloadUpdate, status, spinTimer, spinStep, downloadUrl] {
        checkUpdate->setEnabled(false);
        downloadUpdate->hide();
        *spinStep = 0;
        status->setText(QStringLiteral("正在检查更新…"));
        spinTimer->start();
        QPointer<QPushButton> checkGuard(checkUpdate);
        QPointer<QPushButton> downloadGuard(downloadUpdate);
        QPointer<QLabel> statusGuard(status);
        QPointer<QTimer> timerGuard(spinTimer);
        updateChecker_->checkLatest(QApplication::applicationVersion(),
            [this, checkGuard, downloadGuard, statusGuard, timerGuard, downloadUrl](UpdateChecker::ReleaseInfo info) {
                if (timerGuard) timerGuard->stop();
                if (checkGuard) {
                    checkGuard->setEnabled(true);
                    checkGuard->setIcon(snowAirIcon(SnowAirIcon::Refresh, 15, themes_.tokens().primaryForeground));
                }
                if (!statusGuard) return;
                if (!info.error.isEmpty()) {
                    *downloadUrl = UpdateChecker::releasesPageUrl();
                    statusGuard->setText(info.error);
                    if (downloadGuard) {
                        downloadGuard->setText(QStringLiteral("打开发布页"));
                        downloadGuard->show();
                    }
                    return;
                }
                *downloadUrl = QUrl(info.url);
                if (info.hasUpdate) {
                    statusGuard->setText(QStringLiteral("发现新版本 v%1（当前 v%2）")
                                             .arg(info.version, QApplication::applicationVersion()));
                    if (downloadGuard) {
                        downloadGuard->setText(QStringLiteral("前往下载"));
                        downloadGuard->show();
                    }
                } else {
                    statusGuard->setText(QStringLiteral("当前已是最新版本 v%1").arg(QApplication::applicationVersion()));
                }
            });
    });
    actions->addWidget(checkUpdate);
    actions->addWidget(downloadUpdate);

    struct LinkEntry { QString label; QString url; wchar_t icon; };
    for (const auto& entry : {LinkEntry{QStringLiteral("问题反馈"), QStringLiteral("https://github.com/zhang1253778/Zi-Snap/issues"), SnowAirIcon::Bubble},
                              LinkEntry{QStringLiteral("项目主页"), QStringLiteral("https://github.com/zhang1253778/Zi-Snap"), SnowAirIcon::Github}}) {
        auto* button = new QPushButton(entry.label);
        button->setProperty("buttonVariant", QStringLiteral("outline"));
        button->setFixedHeight(36);
        button->setIconSize(QSize(15, 15));
        themes_.bindIcon(button, entry.icon, 15, ThemeManager::IconRole::Primary);
        connect(button, &QPushButton::clicked, this, [url = entry.url] { QDesktopServices::openUrl(QUrl(url)); });
        actions->addWidget(button);
    }
    actions->addStretch();
    page->addLayout(actions);

    page->addSpacing(14);
    page->addWidget(status);
    page->addSpacing(18);

    auto* divider = new QFrame;
    divider->setObjectName(QStringLiteral("captureToolbarDivider"));
    divider->setFixedHeight(1);
    page->addWidget(divider);
    page->addSpacing(12);

    auto* footer = new QHBoxLayout;
    footer->setSpacing(8);
    auto* openConfig = new QPushButton(QStringLiteral("打开配置目录"));
    openConfig->setObjectName(QStringLiteral("aboutOpenConfigDir"));
    openConfig->setProperty("buttonVariant", QStringLiteral("ghost"));
    openConfig->setIconSize(QSize(14, 14));
    themes_.bindIcon(openConfig, SnowAirIcon::Folder, 14, ThemeManager::IconRole::Secondary);
    connect(openConfig, &QPushButton::clicked, this, [] {
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        QDir().mkpath(dir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    footer->addWidget(openConfig);

    auto* origRepo = new QPushButton(QStringLiteral("SnowAir 原项目"));
    origRepo->setProperty("buttonVariant", QStringLiteral("ghost"));
    connect(origRepo, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/CM-idea/SnowAir")));
    });
    footer->addWidget(origRepo);
    footer->addStretch();

    auto* credits = label(QStringLiteral("基于 SnowAir 设计语言 · Apache 2.0"), "version");
    footer->addWidget(credits);
    page->addLayout(footer);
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

    auto* resetHotkey = new QPushButton(QStringLiteral("恢复默认"));
    resetHotkey->setObjectName(QStringLiteral("resetGlobalShortcuts"));
    auto* hotkeys = addPage(*pages_, QStringLiteral("全局热键"),
                            QStringLiteral("点击录制热键，Esc 取消，退格或 Delete 清空。"), resetHotkey);
    hotkeys->addWidget(label(QStringLiteral("截图"), "secondary"));
    auto hotkeyGroup = ActionInfo::MenuGroup::Capture;
    for (const auto& action : ActionRegistry::actions()) {
        if (!action.supportsGlobalShortcut()) continue;
        if (hotkeyGroup != action.menuGroup) {
            hotkeys->addWidget(label(QStringLiteral("工具"), "secondary"));
            hotkeyGroup = action.menuGroup;
        }
        const int index = int(action.id);
        const auto& name = action.name;
        auto* control = new QWidget;
        auto* buttons = new QHBoxLayout(control);
        buttons->setContentsMargins(0, 0, 0, 0);
        buttons->setSpacing(4);
        auto* record = new QPushButton;
        record->setObjectName(QStringLiteral("shortcutRecord"));
        record->setAccessibleName(name);
        record->setFocusPolicy(Qt::StrongFocus);
        record->setFixedHeight(32);
        auto* editor = new QKeySequenceEdit;
        editor->setObjectName(QStringLiteral("shortcutEditor"));
        editor->setAccessibleName(name);
        editor->setMaximumSequenceLength(1);
        editor->setFixedHeight(32);
        editor->findChild<QLineEdit*>()->setAlignment(Qt::AlignCenter);
        auto* field = new QStackedWidget;
        field->addWidget(record);
        field->addWidget(editor);

        auto* clear = new QPushButton(QStringLiteral("×"));
        clear->setObjectName(QStringLiteral("shortcutClear"));
        clear->setAccessibleName(QStringLiteral("清空%1热键").arg(name));
        clear->setToolTip(clear->accessibleName());
        clear->setFixedSize(28, 32);
        buttons->addWidget(field, 1);
        buttons->addWidget(clear);
        control->setFocusProxy(record);

        auto* message = label({}, "shortcutMessage");
        message->setWordWrap(true);
        message->setTextFormat(Qt::PlainText);
        message->hide();
        shortcutRows_[index] = {field, record, editor, clear, message};
        addRow(*hotkeys, name, control, hotkeyRowHeight, message);
        connect(record, &QPushButton::clicked, this, [this, index] { beginShortcutRecording(index); });
        connect(editor, &QKeySequenceEdit::editingFinished, this, [this, index, editor] {
            if (recordingRow_ != index) return;
            const auto sequence = editor->keySequence();
            endShortcutRecording();
            if (!sequence.isEmpty()) applyShortcut(index, sequence);
        });
        connect(clear, &QPushButton::clicked, this, [this, index] {
            endShortcutRecording();
            applyShortcut(index, {});
        });
    }
    hotkeys->addStretch();

    quickTranslation_ = new QuickTranslationPage(themes, [this] { selectTranslationSettings(); }, pages_);
    pages_->addWidget(quickTranslation_);

    resetSystemKeys_ = new QPushButton(QStringLiteral("恢复默认"));
    resetSystemKeys_->setObjectName(QStringLiteral("resetSystemKeys"));
    auto* keys = addPage(*pages_, QStringLiteral("系统按键"),
                         QStringLiteral("仅在截图窗口内生效。点击按键框即可自定义改绑，立即保存生效。"), resetSystemKeys_);
    auto* keyGrid = optionGrid(*keys, QStringLiteral("截图与标注"));
    const auto& overlayInfos = ActionRegistry::overlayShortcuts();
    for (int idx = 0; idx < int(OverlayShortcut::Count); ++idx) {
        auto* edit = new QKeySequenceEdit;
        edit->setObjectName(QStringLiteral("systemKey_%1").arg(idx));
        edit->setMaximumSequenceLength(1);
        edit->setClearButtonEnabled(true);
        edit->setKeySequence(preferences_.overlayShortcuts[idx]);
        option(*keyGrid, overlayInfos[idx].name, edit);
        refreshPreferences_.append([this, edit, idx] {
            const QSignalBlocker guard(edit);
            edit->setKeySequence(preferences_.overlayShortcuts[idx]);
        });
        connect(edit, &QKeySequenceEdit::editingFinished, this, [this, edit, idx, overlayInfos] {
            const QKeySequence seq = edit->keySequence();
            if (seq == preferences_.overlayShortcuts[idx]) return;
            if (!seq.isEmpty()) {
                for (int other = 0; other < int(OverlayShortcut::Count); ++other) {
                    if (other != idx && preferences_.overlayShortcuts[other] == seq) {
                        showMessage(QStringLiteral("按键已被「%1」占用。").arg(overlayInfos[other].name));
                        const QSignalBlocker guard(edit);
                        edit->setKeySequence(preferences_.overlayShortcuts[idx]);
                        return;
                    }
                }
            }
            auto next = preferences_;
            next.overlayShortcuts[idx] = seq;
            apply(next);
        });
    }
    connect(resetSystemKeys_, &QPushButton::clicked, this, [this] {
        auto next = preferences_;
        next.reset(CapturePreferences::Section::SystemKeys);
        apply(next);
    });
    keys->addStretch();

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
    buildPlugins();
    buildAbout();

    connect(navigation_, &QButtonGroup::idToggled, this, [this](int page, bool checked) {
        if (!checked) return;
        endShortcutRecording();
        pages_->setCurrentIndex(page);
        if (page == featuresPage_) featureTabs_->setCurrentIndex(Basic);
        if (page == 6) refreshOcrEngines();
    });
    connect(resetHotkey, &QPushButton::clicked, this, [this] {
        endShortcutRecording();
        auto next = preferences_;
        next.shortcuts = ActionRegistry::defaultShortcuts();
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

namespace {
class PinAppearancePreview final : public QWidget
{
public:
    explicit PinAppearancePreview(std::function<CapturePreferences()> preferences)
        : preferences_(std::move(preferences))
    {
        setObjectName(QStringLiteral("pinAppearancePreview"));
        setMinimumHeight(120);
        setAccessibleName(QStringLiteral("贴图边框预览"));
    }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPixmap sample(240, 96);
        sample.fill(palette().color(QPalette::Base));
        QPainter content(&sample);
        content.setPen(palette().color(QPalette::Text));
        content.drawText(sample.rect(), Qt::AlignCenter, QStringLiteral("Zi-Snap\n贴图边框预览"));
        content.end();
        QPainter painter(this);
        paintPinnedImage(painter, QRectF((width() - 240) / 2.0, 12, 240, 96), sample, preferences_());
    }
private:
    std::function<CapturePreferences()> preferences_;
};
}

void SettingsWindow::buildAppearance(ThemeManager& themes)
{
    auto* page = new QWidget;
    pages_->addWidget(page);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(contentInset, contentInset, contentInset, contentInset);
    layout->setSpacing(16);
    auto* header = new QHBoxLayout;
    header->setSpacing(8);
    appearanceTabs_ = settingsTabs(QStringLiteral("appearanceTabs"), QStringLiteral("外观设置页签"));
    appearanceTabs_->addTab(QStringLiteral("工具栏外观"));
    appearanceTabs_->addTab(QStringLiteral("软件外观"));
    auto* segmentedAppearance = static_cast<SegmentedTabBar*>(appearanceTabs_);
    segmentedAppearance->setTabDropdown(0, true);
    header->addWidget(appearanceTabs_, 1);
    resetToolbar_ = new QPushButton(QStringLiteral("恢复默认"));
    resetToolbar_->setObjectName(QStringLiteral("resetToolbarLayout"));
    resetToolbar_->setToolTip(QStringLiteral("仅恢复当前外观页签的默认设置"));
    resetToolbar_->setMinimumHeight(32);
    header->addWidget(resetToolbar_);
    auto* initialPropsBtn = new QPushButton(QStringLiteral("初始属性"));
    initialPropsBtn->setObjectName(QStringLiteral("toolbarInitialProps"));
    initialPropsBtn->setCheckable(true);
    initialPropsBtn->setMinimumHeight(32);
    header->addWidget(initialPropsBtn);
    auto* preview = new QPushButton(QStringLiteral("预览效果"));
    preview->setObjectName(QStringLiteral("previewToolbarAppearance"));
    preview->setMinimumHeight(32);
    header->addWidget(preview);
    layout->addLayout(header);
    auto* content = new QStackedWidget;
    layout->addWidget(content, 1);
    auto* toolbarPage = addScrollPage(*content, {});
    toolbarAppearance_ = new ToolbarAppearance(themes, [this](CaptureToolbar::Layout items) {
        auto next = preferences_;
        next.toolbarLayout(toolbarKind_) = std::move(items);
        if (toolbarKind_ == CaptureToolbar::Kind::Screenshot) {
            next.toolbarLayouts[0] = next.captureToolbar;
        }
        apply(next);
    });
    toolbarPage->addWidget(toolbarAppearance_);

    // Initial tool properties panel (toggled by 「初始属性」 button)
    auto* initialPanel = new QFrame;
    initialPanel->setObjectName(QStringLiteral("initialPropsPanel"));
    auto* initialLayout = new QVBoxLayout(initialPanel);
    initialLayout->setContentsMargins(0, 4, 0, 4);
    initialLayout->setSpacing(8);
    auto* initGrid = optionGrid(*initialLayout, QStringLiteral("工具初始形态与默认粗细"));
    const auto addInitChoice = [&](const char* name, const QString& title, const QStringList& opts,
                                   auto getter, auto setter) {
        auto* combo = new SettingsComboBox;
        combo->setObjectName(QString::fromLatin1(name));
        combo->addItems(opts);
        option(*initGrid, title, combo);
        refreshPreferences_.append([this, combo, getter] {
            const QSignalBlocker guard(combo);
            combo->setCurrentIndex(getter(preferences_.initialTools));
        });
        connect(combo, &QComboBox::currentIndexChanged, this, [this, setter](int idx) {
            auto next = preferences_;
            setter(next.initialTools, idx);
            apply(next);
        });
    };
    addInitChoice("initRectShape", QStringLiteral("矩形默认形态"),
                  {QStringLiteral("矩形"), QStringLiteral("椭圆"), QStringLiteral("多边形"), QStringLiteral("星形")},
                  [](const auto& d) { return int(d.rectShape); },
                  [](auto& d, int v) { d.rectShape = AnnotationShape(v); });
    addInitChoice("initArrowForm", QStringLiteral("箭头默认形态"),
                  {QStringLiteral("常规箭头"), QStringLiteral("大箭头"), QStringLiteral("趣味箭头"), QStringLiteral("双向箭头"), QStringLiteral("标注箭头")},
                  [](const auto& d) { return int(d.arrowForm); },
                  [](auto& d, int v) { d.arrowForm = ArrowForm(v); });
    addInitChoice("initPenForm", QStringLiteral("画笔默认形态"),
                  {QStringLiteral("常规画笔"), QStringLiteral("荧光笔"), QStringLiteral("软笔")},
                  [](const auto& d) { return int(d.penForm); },
                  [](auto& d, int v) { d.penForm = PenForm(v); });
    addInitChoice("initNumberForm", QStringLiteral("序号默认形态"),
                  {QStringLiteral("数字序号"), QStringLiteral("字母序号"), QStringLiteral("表情序号")},
                  [](const auto& d) { return int(d.numberForm); },
                  [](auto& d, int v) { d.numberForm = NumberForm(v); });

    const auto addInitSlider = [&](const char* name, const QString& title, int minV, int maxV,
                                   int CapturePreferences::InitialToolDefaults::* field) {
        auto* slider = new PropSlider(minV, maxV, preferences_.initialTools.*field, nullptr, true);
        slider->setObjectName(QString::fromLatin1(name));
        slider->setUseToolbarTheme(false);
        option(*initGrid, title, slider);
        refreshPreferences_.append([this, slider, field] {
            const QSignalBlocker guard(slider);
            slider->setValue(preferences_.initialTools.*field);
        });
        connect(slider, &PropSlider::valueChanged, this, [this, field](int v) {
            auto next = preferences_;
            next.initialTools.*field = v;
            apply(next);
        });
    };
    addInitSlider("initLineWidth", QStringLiteral("默认线宽"), 1, 32, &CapturePreferences::InitialToolDefaults::lineWidth);
    addInitSlider("initTextSize", QStringLiteral("默认字号"), 10, 96, &CapturePreferences::InitialToolDefaults::textSize);
    addInitSlider("initNumberSize", QStringLiteral("默认序号大小"), 14, 96, &CapturePreferences::InitialToolDefaults::numberSize);
    addInitSlider("initMosaicSize", QStringLiteral("默认马赛克块大小"), 4, 48, &CapturePreferences::InitialToolDefaults::mosaicSize);
    initialPanel->hide();
    toolbarPage->addWidget(initialPanel);
    connect(initialPropsBtn, &QPushButton::toggled, this, [this, initialPanel](bool shown) {
        initialPanel->setVisible(shown);
        toolbarAppearance_->setVisible(!shown);
    });

    connect(segmentedAppearance, &SegmentedTabBar::dropdownRequested, this, [this, segmentedAppearance](int) {
        QList<PopupMenu::Item> items;
        for (int k = 0; k < int(CaptureToolbar::Kind::Count); ++k) {
            const auto kind = CaptureToolbar::Kind(k);
            items.append({
                .text = CaptureToolbar::kindName(kind),
                .checkable = true,
                .checked = (toolbarKind_ == kind),
                .action = [this, kind, segmentedAppearance] {
                    toolbarKind_ = kind;
                    segmentedAppearance->setTabText(0, CaptureToolbar::kindName(kind));
                    toolbarAppearance_->setItems(preferences_.toolbarLayout(toolbarKind_));
                },
            });
        }
        const QPoint below = segmentedAppearance->mapToGlobal(segmentedAppearance->tabRect(0).bottomLeft() + QPoint(0, 4));
        PopupMenu::popup(std::move(items), below, this);
    });

    auto* size = new SettingsComboBox;
    size->setObjectName(QStringLiteral("toolbarSize"));
    size->addItems({QStringLiteral("小"), QStringLiteral("中"), QStringLiteral("大")});
    toolbarPage->addWidget(settingsOption(QStringLiteral("工具栏尺寸"), size));
    connect(size, &QComboBox::currentIndexChanged, this, [this](int index) {
        auto next = preferences_;
        next.toolbarAppearance.size = index;
        apply(next);
    });
    refreshPreferences_.append([this, size] {
        const QSignalBlocker guard(size);
        size->setCurrentIndex(preferences_.toolbarAppearance.size);
    });

    auto* themeCard = new QFrame;
    themeCard->setObjectName(QStringLiteral("settingsOption"));
    auto* themeCardLayout = new QVBoxLayout(themeCard);
    themeCardLayout->setContentsMargins(16, 14, 16, 14);
    themeCardLayout->setSpacing(10);
    themeCardLayout->addWidget(new QLabel(QStringLiteral("工具栏主题"), themeCard));
    auto* choices = new QGridLayout;
    choices->setSpacing(8);
    themeCardLayout->addLayout(choices);
    toolbarPage->addWidget(themeCard);

    const QStringList names{QStringLiteral("跟随软件"), QStringLiteral("浅色"), QStringLiteral("深色"), QStringLiteral("自定义")};
    for (int index = 0; index < names.size(); ++index) {
        auto* button = new QPushButton(names.at(index));
        button->setObjectName(QStringLiteral("toolbarThemeChoice"));
        button->setProperty("themeIndex", index);
        button->setCheckable(true);
        button->setMinimumHeight(40);
        choices->addWidget(button, index / 2, index % 2);
        connect(button, &QPushButton::clicked, this, [this, index] {
            auto next = preferences_;
            next.toolbarAppearance.theme = CaptureToolbar::Theme(index);
            apply(next);
        });
        refreshPreferences_.append([this, button, index] {
            const bool checked = int(preferences_.toolbarAppearance.theme) == index;
            button->setChecked(checked);
            const auto& style = preferences_.toolbarAppearance;
            const bool dark = index == 2 || (index == 0 && themes_.effectiveScheme() == Qt::ColorScheme::Dark);
            const QColor bg = index == 3 ? style.background : QColor(dark ? "#1e1e1f" : "#ffffff");
            const QColor hov = index == 3
                ? (bg.lightness() < 128 ? bg.lighter(145) : bg.darker(108))
                : QColor(dark ? "#333333" : "#e5e5e5");
            const QColor fg = index == 3 ? style.foreground : QColor(dark ? "#e0e0e5" : "#515151");
            const QColor acc = index == 3 ? style.accent : QColor("#34c759");
            const QList<QColor> colors{bg, hov, fg, acc, QColor("#34c759")};
            const qreal dpr = snowAirIconDpr();
            constexpr int w = 112;
            constexpr int h = 20;
            QPixmap swatches(qRound(w * dpr), qRound(h * dpr));
            swatches.setDevicePixelRatio(dpr);
            swatches.fill(Qt::transparent);
            QPainter painter(&swatches);
            painter.setRenderHint(QPainter::Antialiasing);
            for (int i = 0; i < colors.size(); ++i) {
                painter.setPen(QPen(QColor(128, 128, 128, 70), 1.0));
                painter.setBrush(colors[i]);
                painter.drawEllipse(QRectF(i * 18 + 1, 3, 14, 14));
            }
            // SnowAir circular radio indicator next to swatches
            const QRectF ring(94, 2, 16, 16);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(checked ? QColor("#34c759") : themes_.tokens().faint, checked ? 2.0 : 1.2));
            painter.drawEllipse(ring);
            if (checked) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor("#34c759"));
                painter.drawEllipse(QRectF(99, 7, 6, 6));
            }
            button->setIcon(QIcon(swatches));
            button->setIconSize(QSize(w, h));
        });
    }
    auto* custom = new QWidget;
    custom->setObjectName(QStringLiteral("customToolbarColors"));
    auto* colorsLayout = new QVBoxLayout(custom);
    colorsLayout->setContentsMargins(0, 0, 0, 0);
    auto* colors = optionGrid(*colorsLayout);
    const auto color = [this, colors](const QString& name, const char* id, QColor CaptureToolbar::Appearance::* member) {
        auto* button = new SettingsColorButton(name);
        button->setObjectName(QString::fromLatin1(id));
        option(*colors, name, button);
        refreshPreferences_.append([this, button, member] { button->setColor(preferences_.toolbarAppearance.*member); });
        connect(button, &SettingsColorButton::colorChanged, this, [this, member](QColor value) {
            auto next = preferences_;
            next.toolbarAppearance.*member = value;
            apply(next);
        });
    };
    color(QStringLiteral("背景颜色"), "toolbarBackground", &CaptureToolbar::Appearance::background);
    color(QStringLiteral("图标颜色"), "toolbarForeground", &CaptureToolbar::Appearance::foreground);
    color(QStringLiteral("强调颜色"), "toolbarAccent", &CaptureToolbar::Appearance::accent);
    toolbarPage->addWidget(custom);
    refreshPreferences_.append([this, custom] { custom->setVisible(preferences_.toolbarAppearance.theme == CaptureToolbar::Theme::Custom); });
    toolbarPage->addStretch();

    auto* software = addScrollPage(*content, {});
    auto* general = optionGrid(*software, QStringLiteral("软件外观"));
    theme_ = new SettingsComboBox;
    theme_->setObjectName(QStringLiteral("appearanceTheme"));
    theme_->addItem(QStringLiteral("跟随系统"), int(Qt::ColorScheme::Unknown));
    theme_->addItem(QStringLiteral("浅色"), int(Qt::ColorScheme::Light));
    theme_->addItem(QStringLiteral("深色"), int(Qt::ColorScheme::Dark));
    option(*general, QStringLiteral("主题"), theme_);
    auto* pin = optionGrid(*software, QStringLiteral("贴图边框"));
    option(*pin, QStringLiteral("显示边框"), preferenceToggle(themes, "pinBorder", &CapturePreferences::pinBorder));
    auto* pinColor = new SettingsColorButton(QStringLiteral("贴图边框颜色"));
    pinColor->setObjectName(QStringLiteral("pinBorderColor"));
    option(*pin, QStringLiteral("边框颜色"), pinColor);
    auto* width = preferenceNumber("pinBorderWidth", &CapturePreferences::pinBorderWidth, 0, 12);
    auto* radius = preferenceNumber("pinBorderRadius", &CapturePreferences::pinBorderRadius, 0, 32);
    option(*pin, QStringLiteral("边框宽度"), width);
    option(*pin, QStringLiteral("圆角半径"), radius);
    connect(pinColor, &SettingsColorButton::colorChanged, this, [this](QColor value) {
        auto next = preferences_;
        next.pinBorderColor = value;
        apply(next);
    });
    auto* pinPreview = new PinAppearancePreview([this] { return preferences_; });
    software->addWidget(pinPreview);
    refreshPreferences_.append([this, pinColor, width, radius, pinPreview] {
        pinColor->setColor(preferences_.pinBorderColor);
        for (auto* widget : QList<QWidget*>{pinColor, width, radius}) widget->setEnabled(preferences_.pinBorder);
        pinPreview->update();
    });
    software->addStretch();
    connect(appearanceTabs_, &QTabBar::currentChanged, this, [this, content, preview, initialPropsBtn](int index) {
        content->setCurrentIndex(index);
        preview->setVisible(index == 0);
        initialPropsBtn->setVisible(index == 0);
        updateResetButtons();
    });
    connect(resetToolbar_, &QPushButton::clicked, this, [this] {
        auto next = preferences_;
        next.reset(appearanceTabs_->currentIndex() == 0 ? CapturePreferences::Section::Toolbar : CapturePreferences::Section::Appearance);
        apply(next);
    });
    connect(preview, &QPushButton::clicked, toolbarAppearance_, &ToolbarAppearance::showPreview);
}

void SettingsWindow::buildOcrSettings(QVBoxLayout& page)
{
    page.addWidget(label(QStringLiteral("识别"), "secondary"));
    ocrStatus_ = label({}, "keyValue");
    ocrEngine_ = new SettingsComboBox;
    ocrEngine_->setObjectName(QStringLiteral("ocrEngine"));
    ocrEngine_->setEnabled(false);
    auto* options = new QGridLayout;
    options->setHorizontalSpacing(10);
    options->setColumnStretch(0, 1);
    options->setColumnStretch(1, 1);
    options->addWidget(featureField(QStringLiteral("首选 OCR 引擎"), ocrEngine_), 0, 0);
    ocrStatus_->setWordWrap(true);
    options->addWidget(featureField(QStringLiteral("OCR 后端"), ocrStatus_), 0, 1);
    page.addLayout(options);
    page.addSpacing(5);
    auto* display = optionGrid(page);
    option(*display, QStringLiteral("识别结果模式"), preferenceChoice("ocrResultMode", &CapturePreferences::ocrReflow,
        {QStringLiteral("原位显示"), QStringLiteral("文本重排")}));
    connect(&ocrEngines_, &QFutureWatcher<QList<OcrEngineStatus>>::finished, this, [this] {
        const QSignalBlocker guard(ocrEngine_);
        ocrEngine_->clear();
        ocrEngine_->addItem(OcrService::engineName(OcrEngine::Automatic), int(OcrEngine::Automatic));
        QStringList statuses;
        QStringList unavailable;
        engineStatuses_.front()->setText(QStringLiteral("当前系统未提供原生识别引擎"));
        for (const auto& status : ocrEngines_.result()) {
            const auto name = OcrService::engineName(status.engine);
            auto* pluginStatus = engineStatuses_.at(status.engine == OcrEngine::Tesseract ? 1 : 0);
            pluginStatus->setText(status.available ? name + QStringLiteral(" · 可用") : status.reason);
            pluginStatus->setToolTip(status.reason);
            ocrEngine_->addItem(name, int(status.engine));
            statuses.append(QStringLiteral("%1 %2").arg(name, status.available ? QStringLiteral("可用") : QStringLiteral("不可用")));
            if (!status.available) unavailable.append(status.reason);
        }
        const int preference = int(preferences_.ocrEngine);
        if (ocrEngine_->findData(preference) < 0) ocrEngine_->addItem(OcrService::engineName(preferences_.ocrEngine), preference);
        ocrEngine_->setCurrentIndex(ocrEngine_->findData(preference));
        ocrEngine_->setEnabled(true);
        ocrStatus_->setText(statuses.join(QStringLiteral(" · ")));
        ocrStatus_->setToolTip(unavailable.join(u'\n'));
    });
    connect(ocrEngine_, &QComboBox::currentIndexChanged, this, [this] {
        auto next = preferences_;
        next.ocrEngine = OcrEngine(ocrEngine_->currentData().toInt());
        apply(next);
    });
}

void SettingsWindow::buildTranslationSettings(QVBoxLayout& features)
{
    using Provider = TranslationService::Provider;
    const auto saved = TranslationService::loadSettings();
    translationSettingsAnchor_ = label(QStringLiteral("翻译"), "secondary");
    features.addWidget(translationSettingsAnchor_);

    auto* provider = new SettingsComboBox;
    provider->setObjectName(QStringLiteral("translationProvider"));
    for (const auto& entry : TranslationService::providers()) provider->addItem(entry.name, int(entry.provider));
    const auto languageBox = [](const char* name, const auto& languages) {
        auto* box = new SettingsComboBox;
        box->setObjectName(QString::fromLatin1(name));
        for (const auto& entry : languages) box->addItem(entry.name, entry.code);
        return box;
    };
    auto* target = languageBox("translationDefaultLanguage", TranslationService::targetLanguages());
    auto* source = languageBox("screenshotTranslationSource", TranslationService::sourceLanguages());
    auto* options = new QGridLayout;
    options->setSpacing(10);
    options->setColumnStretch(0, 1);
    options->setColumnStretch(1, 1);
    options->addWidget(featureField(QStringLiteral("翻译服务"), provider), 0, 0, 1, 2);
    options->addWidget(featureField(QStringLiteral("截图原文语言"), source), 1, 0);
    options->addWidget(featureField(QStringLiteral("截图目标语言"), target), 1, 1);
    features.addLayout(options);

    struct CustomControls {
        QWidget* panel;
        QGridLayout* fields;
        QLineEdit* endpoint;
        QLineEdit* key;
    };
    const auto customControls = [&](const char* name, const char* endpointName, const char* keyName, const QString& example) {
        auto* panel = new QWidget;
        panel->setObjectName(QString::fromLatin1(name));
        auto* fields = new QGridLayout(panel);
        fields->setContentsMargins(0, 0, 0, 0);
        fields->setSpacing(10);
        fields->setColumnStretch(0, 1);
        fields->setColumnStretch(1, 1);
        auto* endpoint = new QLineEdit;
        endpoint->setObjectName(QString::fromLatin1(endpointName));
        endpoint->setPlaceholderText(example);
        fields->addWidget(featureField(QStringLiteral("服务接口"), endpoint), 0, 0);
        auto* key = new QLineEdit;
        key->setObjectName(QString::fromLatin1(keyName));
        key->setEchoMode(QLineEdit::Password);
        key->setPlaceholderText(QStringLiteral("服务需要时输入"));
        fields->addWidget(featureField(QStringLiteral("API 密钥"), key), 0, 1);
        features.addWidget(panel);
        connect(endpoint, &QLineEdit::textEdited, key, [key] {
            key->clear();
            key->setModified(false);
        });
        connect(endpoint, &QLineEdit::editingFinished, key, [endpoint, key] {
            if (!key->isModified()) key->setText(loadTranslationKey(endpoint->text().trimmed()));
        });
        return CustomControls{panel, fields, endpoint, key};
    };
    const auto libre = customControls("customTranslationOptions", "translationEndpoint", "translationApiKey",
                                      QStringLiteral("https://服务地址/translate"));
    const auto openAi = customControls("openAiTranslationOptions", "openAiTranslationEndpoint", "openAiTranslationApiKey",
                                       QStringLiteral("https://api.openai.com/v1/chat/completions"));
    auto* model = new QLineEdit;
    model->setObjectName(QStringLiteral("openAiTranslationModel"));
    openAi.fields->addWidget(featureField(QStringLiteral("模型 ID"), model), 1, 0, 1, 2);
    auto* prompt = new QPlainTextEdit;
    prompt->setObjectName(QStringLiteral("openAiTranslationPrompt"));
    prompt->setPlaceholderText(QStringLiteral("例如：保留产品名，workspace 统一译为「工作区」。"));
    prompt->setFixedHeight(72);
    openAi.fields->addWidget(featureField(QStringLiteral("翻译偏好（可选）"), prompt), 2, 0, 1, 2);

    auto* behavior = optionGrid(features);
    option(*behavior, QStringLiteral("打开时新建会话"), preferenceToggle(themes_, "quickTranslateNewSession", &CapturePreferences::quickTranslateNewSession));
    option(*behavior, QStringLiteral("词典模式"), preferenceToggle(themes_, "dictionaryMode", &CapturePreferences::dictionaryMode),
        QStringLiteral("开启后在 OCR 或截图翻译结果中选中单词时弹出轻量词典释义气泡。"));
    auto* footer = new QHBoxLayout;
    auto* status = label({}, "secondary");
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    footer->addWidget(status, 1);
    auto* test = new QPushButton(QStringLiteral("测试翻译"));
    test->setObjectName(QStringLiteral("testOpenAiTranslation"));
    footer->addWidget(test);
    auto* save = new QPushButton(QStringLiteral("保存翻译设置"));
    save->setObjectName(QStringLiteral("saveTranslationSettings"));
    save->setMinimumHeight(32);
    footer->addWidget(save);
    features.addLayout(footer);
    features.addSpacing(10);

    const auto selected = [provider] { return Provider(provider->currentData().toInt()); };
    const auto updateCustom = [this, libre, openAi, selected, test] {
        const auto choice = selected();
        libre.panel->setVisible(choice == Provider::LibreTranslate);
        openAi.panel->setVisible(choice == Provider::OpenAI);
        test->setVisible(choice == Provider::OpenAI);
        if (choice == Provider::Online || featureTabs_->currentIndex() != Recognition) return;
        const auto& controls = choice == Provider::OpenAI ? openAi : libre;
        const auto address = controls.endpoint->text().trimmed();
        if (!address.isEmpty() && !controls.key->isModified()) controls.key->setText(loadTranslationKey(address));
    };
    connect(featureTabs_, &QTabBar::currentChanged, this, updateCustom);

    const auto readSettings = [selected, libre, openAi, model, prompt, target, source] {
        auto settings = TranslationService::loadSettings();
        settings.provider = selected();
        settings.target = target->currentData().toString();
        settings.screenshotSource = source->currentData().toString();
        if (settings.provider == Provider::LibreTranslate) settings.endpoint = libre.endpoint->text().trimmed();
        if (settings.provider == Provider::OpenAI) {
            settings.openAiEndpoint = openAi.endpoint->text().trimmed();
            settings.model = model->text().trimmed();
            settings.prompt = prompt->toPlainText().trimmed();
        }
        return settings;
    };
    connect(save, &QPushButton::clicked, this, [this, readSettings, libre, openAi, status] {
        const auto settings = readSettings();
        const auto error = TranslationService::configurationError(settings);
        if (!error.isEmpty()) {
            status->setText(error);
            return;
        }
        const auto& controls = settings.provider == Provider::OpenAI ? openAi : libre;
        if (settings.provider != Provider::Online && controls.key->isModified()
            && !saveTranslationKey(settings.activeEndpoint(), controls.key->text().trimmed())) {
            status->setText(QStringLiteral("无法将 API 密钥保存到系统凭据库。"));
            return;
        }
        const bool saved = TranslationService::saveSettings(settings);
        if (saved) {
            if (settings.provider != Provider::Online) controls.key->setModified(false);
            updateResetButtons();
        }
        status->setText(saved ? QStringLiteral("翻译设置已保存。") : QStringLiteral("无法保存翻译设置。"));
    });
    connect(test, &QPushButton::clicked, this, [this, test, readSettings, openAi, status] {
        auto settings = readSettings();
        const auto error = TranslationService::configurationError(settings);
        if (!error.isEmpty()) {
            status->setText(error);
            return;
        }
        settings.quickSource = QStringLiteral("en");
        settings.quickTarget = QStringLiteral("zh");
        const auto key = openAi.key->isModified() ? openAi.key->text().trimmed() : loadTranslationKey(settings.activeEndpoint());
        test->setEnabled(false);
        status->setText(QStringLiteral("正在测试翻译…"));
        auto* service = new TranslationService;
        service->setParent(this);
        service->requestQuick(settings, QStringLiteral("Hello, world!"), key, [service, test, status](const QString& text, const QString& error) {
            service->deleteLater();
            test->setEnabled(true);
            status->setText(error.isEmpty() ? QStringLiteral("测试译文：%1").arg(text) : error);
        });
    });
    connect(provider, &QComboBox::currentIndexChanged, this, [this, selected, updateCustom, status] {
        auto settings = TranslationService::loadSettings();
        settings.provider = selected();
        if (!TranslationService::saveSettings(settings)) showMessage(QStringLiteral("无法保存翻译服务设置。"));
        updateCustom();
        status->clear();
        updateResetButtons();
    });
    restoreTranslationControls_ = [provider, libre, openAi, model, prompt, target, source, status, updateCustom] {
        const auto settings = TranslationService::loadSettings();
        const QSignalBlocker guard(provider);
        provider->setCurrentIndex(provider->findData(int(settings.provider)));
        libre.endpoint->setText(settings.endpoint);
        libre.key->clear();
        openAi.endpoint->setText(settings.openAiEndpoint);
        openAi.key->clear();
        model->setText(settings.model);
        prompt->setPlainText(settings.prompt);
        target->setCurrentIndex(target->findData(settings.target));
        source->setCurrentIndex(source->findData(settings.screenshotSource));
        updateCustom();
        status->clear();
    };
    restoreTranslationControls_();
}

void SettingsWindow::buildFileOutput(QVBoxLayout& page, ThemeManager& themes)
{
    page.addWidget(label(QStringLiteral("历史记录"), "secondary"));
    auto* retention = new QGridLayout;
    retention->setHorizontalSpacing(10);
    page.addLayout(retention);
    auto* expiry = label(QStringLiteral("每类最多保留 100 条。到期时移除历史条目，已保存文件仍留在原目录。"), "secondary");
    expiry->setWordWrap(true);
    page.addWidget(expiry);

    for (const auto kind : CaptureOutput::kinds) {
        const int index = int(kind);
        const bool screenshot = kind == CaptureOutputKind::Screenshot;
        const auto key = screenshot ? QStringLiteral("screenshotOutput") : QStringLiteral("recordingOutput");
        auto& fields = outputControls_[index];
        fields.retention = new SettingsComboBox;
        fields.retention->setObjectName(key + QStringLiteral("Retention"));
        for (const int days : CaptureOutput::retentionOptions) {
            fields.retention->addItem(days < 0 ? QStringLiteral("永久") : QStringLiteral("%1 天").arg(days), days);
        }
        retention->addWidget(featureField(screenshot ? QStringLiteral("截图历史保留") : QStringLiteral("录屏历史保留"),
                                          fields.retention), 0, index);
        retention->setColumnStretch(index, 1);
        connect(fields.retention, &QComboBox::currentIndexChanged, this, [this, kind, choice = fields.retention] {
            auto next = preferences_;
            next.output(kind).retentionDays = choice->currentData().toInt();
            apply(next);
        });

        page.addWidget(label(screenshot ? QStringLiteral("截图输出") : QStringLiteral("录屏输出"), "secondary"));
        auto* group = new QHBoxLayout;
        group->setSpacing(10);
        page.addLayout(group);
        auto* directory = new QWidget;
        auto* folderRow = new QHBoxLayout(directory);
        folderRow->setContentsMargins(0, 0, 0, 0);
        folderRow->setSpacing(6);
        fields.directory = new QLineEdit(directory);
        fields.directory->setObjectName(key + QStringLiteral("Directory"));
        fields.directory->setAccessibleName(screenshot ? QStringLiteral("截图保存目录") : QStringLiteral("录屏保存目录"));
        fields.directory->setMinimumHeight(32);
        folderRow->addWidget(fields.directory, 1);
        auto* browse = new QPushButton(QStringLiteral("选择…"), directory);
        browse->setAccessibleName(screenshot ? QStringLiteral("选择截图目录") : QStringLiteral("选择录屏目录"));
        browse->setMinimumHeight(32);
        folderRow->addWidget(browse);
        group->addWidget(featureField(QStringLiteral("保存目录"), directory), 1);

        fields.name = new QLineEdit;
        fields.name->setObjectName(key + QStringLiteral("Template"));
        fields.name->setPlaceholderText(CaptureOutput::defaultNameTemplate(kind));
        fields.name->setToolTip(QStringLiteral("用 {{YYYY-MM-DD_HH-mm-ss}} 插入日期和时间，扩展名由保存格式决定。"));
        auto* nameCard = featureField(QStringLiteral("命名模板"), fields.name);
        fields.preview = label({}, "secondary");
        fields.preview->setTextFormat(Qt::PlainText);
        fields.preview->setWordWrap(true);
        nameCard->layout()->addWidget(fields.preview);
        group->addWidget(nameCard, 1);

        const auto saveDirectory = [this, kind](QString value) {
            value = QDir::fromNativeSeparators(value.trimmed());
            if (!value.isEmpty()) {
                if (!QDir::isAbsolutePath(value) || !QFileInfo(value).isDir()) {
                    showMessage(QStringLiteral("请选择一个已存在的保存目录。"));
                    return;
                }
                value = QDir::cleanPath(value);
            }
            if (preferences_.output(kind).directory == value) return;
            auto next = preferences_;
            next.output(kind).directory = value;
            apply(next);
        };
        connect(fields.directory, &QLineEdit::editingFinished, this, [saveDirectory, edit = fields.directory] {
            saveDirectory(edit->text());
        });
        connect(browse, &QPushButton::clicked, this, [this, kind, saveDirectory] {
            auto* dialog = new QFileDialog(this, QStringLiteral("选择保存目录"), captureDirectory(kind, preferences_.output(kind)));
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->setFileMode(QFileDialog::Directory);
            dialog->setOption(QFileDialog::ShowDirsOnly);
            connect(dialog, &QFileDialog::fileSelected, this, saveDirectory);
            dialog->open();
        });
        connect(fields.name, &QLineEdit::editingFinished, this, [this, kind, edit = fields.name] {
            const auto value = edit->text().trimmed();
            if (preferences_.output(kind).nameTemplate == value) return;
            auto next = preferences_;
            next.output(kind).nameTemplate = value;
            apply(next);
        });
        const auto previewName = [kind, preview = fields.preview](const QString& text) {
            const auto suffix = kind == CaptureOutputKind::Screenshot ? QStringLiteral("png") : QString{};
            preview->setText(QStringLiteral("示例  %1").arg(CaptureOutput::fileName(kind, text, suffix)));
        };
        previewName(fields.name->text());
        connect(fields.name, &QLineEdit::textChanged, fields.preview, previewName);
    }

    page.addWidget(label(QStringLiteral("截图选项"), "secondary"));
    copy_ = new SettingsToggle(themes);
    recordHistory_ = new SettingsToggle(themes);
    addRow(page, QStringLiteral("保存成功后同时复制图片"), copy_);
    addRow(page, QStringLiteral("记录已保存的截图"), recordHistory_);
    screenshotRadius_ = new QSpinBox;
    screenshotRadius_->setRange(0, 32);
    screenshotRadius_->setSuffix(QStringLiteral(" px"));
    addRow(page, QStringLiteral("截图导出圆角"), screenshotRadius_);
    page.addStretch();
}

void SettingsWindow::refreshFileOutput()
{
    for (const auto kind : CaptureOutput::kinds) {
        const auto& fields = outputControls_[int(kind)];
        const auto& output = preferences_.output(kind);
        const QSignalBlocker guard(fields.retention);
        fields.retention->setCurrentIndex(fields.retention->findData(output.retentionDays));
        fields.directory->setPlaceholderText(captureDirectory(kind, {}));
        fields.directory->setText(output.directory);
        fields.directory->setToolTip(captureDirectory(kind, output));
        fields.name->setText(output.nameTemplate);
    }
}

void SettingsWindow::restoreFeatureDefaults()
{
    auto next = preferences_;
    const int tab = featureTabs_->currentIndex();
    next.reset(static_cast<CapturePreferences::Section>(tab));
    if (!apply(next) || tab != Recognition) return;

    TranslationService::Settings translationDefaults;
    const auto saved = TranslationService::loadSettings();
    translationDefaults.endpoint = saved.endpoint;
    translationDefaults.openAiEndpoint = saved.openAiEndpoint;
    translationDefaults.model = saved.model;
    translationDefaults.prompt = saved.prompt;
    if (TranslationService::saveSettings(translationDefaults)) {
        restoreTranslationControls_();
        updateResetButtons();
    }
    else showMessage(QStringLiteral("无法恢复翻译默认设置。"));
}

void SettingsWindow::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (pages_->currentIndex() == 6 || (pages_->currentIndex() == featuresPage_ && featureTabs_->currentIndex() == Recognition)) refreshOcrEngines();
}

void SettingsWindow::refreshOcrEngines()
{
    if (ocrEngines_.isRunning()) return;
    ocrStatus_->setText(QStringLiteral("正在检测…"));
    ocrEngines_.setFuture(QtConcurrent::run([] { return OcrService(nativeOcrBackend()).engines(); }));
}

void SettingsWindow::beginShortcutRecording(int row)
{
    endShortcutRecording();

    const auto& control = shortcutRows_[row];
    control.editor->clear();
    control.editor->findChild<QLineEdit*>()->setPlaceholderText(QStringLiteral("按下快捷键"));
    recordingRow_ = row;
    suspendShortcuts_(true);
    showShortcutMessage(row, {});
    control.field->setCurrentWidget(control.editor);
    control.editor->setFocus();
    qApp->installEventFilter(this);
}

void SettingsWindow::endShortcutRecording()
{
    if (recordingRow_ < 0) return;
    const int row = std::exchange(recordingRow_, -1);
    qApp->removeEventFilter(this);
    const auto& control = shortcutRows_[row];
    control.field->setCurrentWidget(control.record);
    suspendShortcuts_(false);
}

bool SettingsWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (recordingRow_ < 0) return false;
    const auto type = event->type();
    const int row = recordingRow_;
    const auto* editor = shortcutRows_[row].editor;
    const auto* widget = qobject_cast<QWidget*>(watched);
    const bool inEditor = widget && (widget == editor || editor->isAncestorOf(widget));
    if (type == QEvent::MouseButtonPress && widget) {
        endShortcutRecording();
        return inEditor;
    }
    if ((watched == this && (type == QEvent::WindowDeactivate || type == QEvent::Hide)) ||
        (type == QEvent::FocusOut && inEditor)) {
        endShortcutRecording();
        return false;
    }
    if (!inEditor || type != QEvent::KeyPress) return false;

    const auto& key = *static_cast<QKeyEvent*>(event);
    if (key.key() == Qt::Key_Escape) {
        endShortcutRecording();
        return true;
    }
    if ((key.key() == Qt::Key_Backspace || key.key() == Qt::Key_Delete) && !key.modifiers()) {
        endShortcutRecording();
        applyShortcut(row, {});
        return true;
    }
    return false;
}

void SettingsWindow::applyShortcut(int row, const QKeySequence& sequence)
{
    if (preferences_.shortcuts[row] == sequence) return;
    if (!sequence.isEmpty()) {
        for (const auto& action : ActionRegistry::actions()) {
            if (!action.supportsGlobalShortcut() || int(action.id) == row || preferences_.shortcuts[int(action.id)] != sequence) continue;
            showShortcutMessage(row, QStringLiteral("热键已分配给「%1」。").arg(action.name));
            return;
        }
    }
    auto next = preferences_;
    next.shortcuts[row] = sequence;
    apply(next, Change::Shortcut, row);
}

void SettingsWindow::updateShortcutRow(int row)
{
    const auto& sequence = preferences_.shortcuts[row];
    auto& control = shortcutRows_[row];
    control.record->setText(sequence.isEmpty() ? QStringLiteral("点击设置") : sequence.toString(QKeySequence::NativeText));
    control.clear->setVisible(!sequence.isEmpty());
}

void SettingsWindow::setShortcutAvailable(int row, bool available)
{
    showShortcutMessage(row, available ? QString{} : QStringLiteral("此热键当前未启用，请重新设置。"));
}

void SettingsWindow::showShortcutMessage(int row, const QString& message)
{
    auto* label = shortcutRows_[row].message;
    label->setText(message);
    label->setVisible(!message.isEmpty());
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
