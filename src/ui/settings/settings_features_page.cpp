#include "settings/settings_page_helpers.h"

#include "capture/capture_media.h"
#include "platform/screen_capture.h"
#include "text/translation_service.h"
#include "theme/theme_manager.h"

using namespace SettingsUi;

#ifdef Q_OS_MACOS
namespace {
const auto accessibilityInstructions = QStringLiteral("请在系统设置的辅助功能中允许 Zi-Snap。");
}
#endif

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
    option(*capture, QStringLiteral("辅助功能权限"), accessibilityPermissionButton());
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
    const auto updateBasic = [this] {
        auto next = preferences_;
        next.snapToWindows = snap_->isChecked();
        next.snapToElements = snapToElements_->isChecked();
        next.whiteboard = whiteboard_->isChecked();
        apply(next);
    };
    connect(snap_, &QCheckBox::toggled, this, updateBasic);
    connect(snapToElements_, &QCheckBox::toggled, this, updateBasic);
    connect(whiteboard_, &QCheckBox::toggled, this, updateBasic);
    refreshPreferences_.append([this] {
        const QSignalBlocker snapGuard(snap_);
        const QSignalBlocker snapToElementsGuard(snapToElements_);
        const QSignalBlocker whiteboardGuard(whiteboard_);
        snap_->setChecked(preferences_.snapToWindows);
        snapToElements_->setChecked(preferences_.snapToElements);
        snapToElements_->setEnabled(preferences_.snapToWindows);
        whiteboard_->setChecked(preferences_.whiteboard);
    });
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
    recordFps_ = new SettingsSpinBox;
    recordFps_->setObjectName(QStringLiteral("recordingFrameRate"));
#ifdef Q_OS_MACOS
    recordFps_->setRange(2, 60);
    recordFps_->setSuffix(QStringLiteral(" 帧/秒"));
    recordFps_->setKeyboardTracking(false);
    option(*video, QStringLiteral("录制帧率"), recordFps_,
           QStringLiteral("MP4 原生流支持 2–60 帧/秒；GIF 自动上限为 15 帧/秒。"));
#else
    recordFps_->setRange(2, 30);
    recordFps_->setSuffix(QStringLiteral(" 帧/秒"));
    recordFps_->setKeyboardTracking(false);
    option(*video, QStringLiteral("录制帧率"), recordFps_,
           QStringLiteral("支持 2–30 帧/秒；定时采集自动上限为 15 帧/秒。"));
#endif
    connect(recordFps_, &QSpinBox::valueChanged, this, [this](int value) {
        auto next = preferences_;
        next.recordFramesPerSecond = value;
        apply(next);
    });
    refreshPreferences_.append([this] {
        const QSignalBlocker fpsGuard(recordFps_);
        recordFps_->setValue(preferences_.recordFramesPerSecond);
    });
#ifdef Q_OS_MACOS
    auto* audio = optionGrid(page, QStringLiteral("音频"));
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
    option(*grid, QStringLiteral("全屏时暂停热键"), preferenceToggle(themes, "pauseHotkeyInFullscreen", &CapturePreferences::pauseHotkeyInFullscreen));
    option(*grid, QStringLiteral("静默截图"), preferenceToggle(themes, "silentCapture", &CapturePreferences::silentCapture));
    toolbarAlignment_ = new SettingsComboBox;
    toolbarAlignment_->setObjectName(QStringLiteral("toolbarAlignment"));
    toolbarAlignment_->addItem(QStringLiteral("左对齐"), int(CapturePreferences::ToolbarAlignment::Left));
    toolbarAlignment_->addItem(QStringLiteral("右对齐"), int(CapturePreferences::ToolbarAlignment::Right));
    toolbarAlignment_->addItem(QStringLiteral("居中"), int(CapturePreferences::ToolbarAlignment::Center));
    option(*grid, QStringLiteral("工具栏对齐"), toolbarAlignment_);
    connect(toolbarAlignment_, &QComboBox::currentIndexChanged, this, [this] {
        auto next = preferences_;
        next.toolbarAlignment = static_cast<CapturePreferences::ToolbarAlignment>(toolbarAlignment_->currentData().toInt());
        apply(next);
    });
    refreshPreferences_.append([this] {
        const QSignalBlocker alignmentGuard(toolbarAlignment_);
        toolbarAlignment_->setCurrentIndex(toolbarAlignment_->findData(int(preferences_.toolbarAlignment)));
    });
    page.addStretch();
}

void SettingsWindow::restoreFeatureDefaults()
{
    auto next = preferences_;
    const int tab = featureTabs_->currentIndex();
    next.reset(featureTabInfo[tab].section);
    if (!apply(next) || tab != Recognition) return;

    TranslationService::Settings translationDefaults;
    const auto saved = TranslationService::loadSettings();
    translationDefaults.endpoint = saved.endpoint;
    translationDefaults.openAiEndpoint = saved.openAiEndpoint;
    translationDefaults.model = saved.model;
    translationDefaults.prompt = saved.prompt;
    if (TranslationService::saveSettings(translationDefaults)) {
        if (restoreTranslationControls_) restoreTranslationControls_();
        updateResetButtons();
    }
    else showMessage(QStringLiteral("无法恢复翻译默认设置。"));
}

#ifdef Q_OS_MACOS
QPushButton* SettingsWindow::accessibilityPermissionButton()
{
    auto* button = new QPushButton;
    button->setObjectName(QStringLiteral("accessibilityPermission"));
    connect(button, &QPushButton::clicked, this, &SettingsWindow::requestAccessibilityPermission);
    accessibilityPermissionButtons_.append(button);
    return button;
}

bool SettingsWindow::refreshAccessibilityPermission()
{
    const bool granted = hasWindowElementAccess();
    const auto text = granted ? QStringLiteral("已开启") : QStringLiteral("请求权限");
    for (auto* button : accessibilityPermissionButtons_) {
        button->setText(text);
        button->setAccessibleDescription(text);
        button->setEnabled(!granted);
    }
    if (granted && message_->text() == accessibilityInstructions) showMessage();
    return granted;
}

void SettingsWindow::requestAccessibilityPermission()
{
    if (!hasWindowElementAccess()) requestWindowElementAccess();
    showMessage(refreshAccessibilityPermission() ? QString{} : accessibilityInstructions);
}
#endif
