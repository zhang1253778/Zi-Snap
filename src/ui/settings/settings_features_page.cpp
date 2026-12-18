#include "settings/settings_page_helpers.h"

#include "capture/capture_media.h"
#include "common/prop_slider.h"
#include "config/capture_history.h"
#include "config/capture_output.h"
#include "imaging/image_io.h"
#include "platform/ocr_backend.h"
#include "platform/screen_capture.h"
#include "text/model_manager.h"
#include "text/offline_translation.h"
#include "text/ppocr_engine.h"
#include "text/text_tools.h"
#include "text/translation_service.h"
#include "theme/theme_manager.h"
#include "translation_key.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyle>
#include <QTabBar>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>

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
    page.addStretch();
}

void SettingsWindow::buildOcrSettings(QVBoxLayout& page)
{
    auto* header = new QHBoxLayout;
    header->setSpacing(8);
    header->addWidget(label(QStringLiteral("识别"), "secondary"));
    header->addStretch();
    auto* testOcr = new QPushButton(QStringLiteral("打开图片识别"));
    testOcr->setObjectName(QStringLiteral("testOcrImage"));
    testOcr->setProperty("buttonVariant", QStringLiteral("ghost"));
    testOcr->setMinimumHeight(26);
    header->addWidget(testOcr);
    auto* refresh = new QPushButton(QStringLiteral("刷新状态"));
    refresh->setObjectName(QStringLiteral("refreshPluginStatus"));
    refresh->setProperty("buttonVariant", QStringLiteral("ghost"));
    refresh->setMinimumHeight(26);
    header->addWidget(refresh);
    page.addLayout(header);
    connect(refresh, &QPushButton::clicked, this, &SettingsWindow::refreshOcrEngines);
    connect(testOcr, &QPushButton::clicked, this, [this] {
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
        for (const auto& status : ocrEngines_.result()) {
            const auto name = OcrService::engineName(status.engine);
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

    page.addSpacing(8);
    auto* ppCard = new QFrame;
    ppCard->setObjectName(QStringLiteral("settingsOption"));
    auto* ppLayout = new QVBoxLayout(ppCard);
    ppLayout->setContentsMargins(16, 14, 16, 14);
    ppLayout->setSpacing(8);

    auto* ppTop = new QHBoxLayout;
    ppTop->setSpacing(10);
    ppTop->addWidget(label(QStringLiteral("离线文字识别"), "featureFieldLabel"));
    auto* ppVariant = new SettingsComboBox;
    ppVariant->setObjectName(QStringLiteral("ppOcrVariant"));
    ppVariant->setMinimumWidth(116);
    for (const auto& info : PpOcrEngine::variants()) {
        ppVariant->addItem(info.name, int(info.variant));
    }
    ppTop->addWidget(ppVariant);
    auto* ppStatus = label({}, "secondary");
    ppStatus->setObjectName(QStringLiteral("ppOcrInstallStatus"));
    ppTop->addWidget(ppStatus);
    ppTop->addStretch();
    auto* ppAction = new QPushButton(QStringLiteral("下载"));
    ppAction->setObjectName(QStringLiteral("ppOcrActionButton"));
    ppAction->setMinimumHeight(30);
    ppAction->setMinimumWidth(72);
    ppTop->addWidget(ppAction);
    ppLayout->addLayout(ppTop);

    auto* ppDesc = label(
        QStringLiteral("采用 PP-OCRv6 离线文字识别方案，轻量约 7MB，速度最快；标准约 31MB，支持更多语言、识别更准。下载后可在上方「首选 OCR 引擎」选择使用。"),
        "secondary");
    ppDesc->setWordWrap(true);
    ppLayout->addWidget(ppDesc);

    auto* ppProgressRow = new QWidget;
    auto* ppProgressLayout = new QVBoxLayout(ppProgressRow);
    ppProgressLayout->setContentsMargins(0, 2, 0, 0);
    ppProgressLayout->setSpacing(4);
    auto* ppBar = new QProgressBar;
    ppBar->setObjectName(QStringLiteral("ppOcrProgressBar"));
    ppBar->setRange(0, 100);
    ppBar->setTextVisible(false);
    ppBar->setFixedHeight(6);
    auto* ppStage = label({}, "secondary");
    ppStage->setObjectName(QStringLiteral("ppOcrProgressText"));
    ppProgressLayout->addWidget(ppBar);
    ppProgressLayout->addWidget(ppStage);
    ppProgressRow->hide();
    ppLayout->addWidget(ppProgressRow);
    page.addWidget(ppCard);
    page.addSpacing(8);

    const auto ppBusy = std::make_shared<bool>(false);
    const auto refreshPpCard = [ppVariant, ppStatus, ppAction, ppProgressRow, ppBusy] {
        const auto variant = PpOcrEngine::clampVariant(ppVariant->currentData().toInt());
        const auto& info = PpOcrEngine::variants().at(int(variant));
        const bool supported = PpOcrEngine::isPlatformSupported();
        const bool installed = PpOcrEngine::isInstalled(variant);
        const bool busy = *ppBusy;

        ppVariant->setEnabled(!busy);
        ppProgressRow->setVisible(busy);
        if (!supported) {
            ppStatus->setText(QStringLiteral("当前架构暂不支持"));
            ppStatus->setProperty("statusTone", QStringLiteral("error"));
            ppAction->setText(QStringLiteral("不可用"));
            ppAction->setProperty("buttonVariant", QStringLiteral("outline"));
            ppAction->setEnabled(false);
        } else if (busy) {
            ppStatus->setText(QStringLiteral("正在下载…"));
            ppStatus->setProperty("statusTone", QString{});
            ppAction->setText(QStringLiteral("取消"));
            ppAction->setProperty("buttonVariant", QStringLiteral("outline"));
            ppAction->setEnabled(true);
        } else if (installed) {
            ppStatus->setText(QStringLiteral("已安装 · %1").arg(info.sizeHint));
            ppStatus->setProperty("statusTone", QStringLiteral("ok"));
            ppAction->setText(QStringLiteral("卸载"));
            ppAction->setProperty("buttonVariant", QStringLiteral("outline"));
            ppAction->setEnabled(true);
        } else {
            ppStatus->setText(QStringLiteral("%1 · 未下载").arg(info.sizeHint));
            ppStatus->setProperty("statusTone", QString{});
            ppAction->setText(QStringLiteral("下载"));
            ppAction->setProperty("buttonVariant", QStringLiteral("primary"));
            ppAction->setEnabled(true);
        }
        ppStatus->style()->unpolish(ppStatus);
        ppStatus->style()->polish(ppStatus);
        ppAction->style()->unpolish(ppAction);
        ppAction->style()->polish(ppAction);
    };

    refreshPreferences_.append([this, ppVariant, refreshPpCard] {
        const QSignalBlocker guard(ppVariant);
        ppVariant->setCurrentIndex(qMax(0, ppVariant->findData(preferences_.ppOcrVariant)));
        refreshPpCard();
    });
    connect(ppVariant, &QComboBox::currentIndexChanged, this, [this, ppVariant, refreshPpCard] {
        auto next = preferences_;
        next.ppOcrVariant = ppVariant->currentData().toInt();
        apply(next);
        refreshPpCard();
    });
    connect(ppAction, &QPushButton::clicked, this, [this, ppVariant, ppBar, ppStage, ppBusy, refreshPpCard] {
        if (*ppBusy) {
            if (ppOcrCancel_) ppOcrCancel_->store(true);
            return;
        }
        const auto variant = PpOcrEngine::clampVariant(ppVariant->currentData().toInt());
        if (PpOcrEngine::isInstalled(variant)) {
            const bool removed = PpOcrEngine::uninstall(variant);
            refreshPpCard();
            refreshOcrEngines();
            showMessage(removed
                ? QStringLiteral("已卸载 PP-OCRv6（%1）模型。").arg(PpOcrEngine::variantLabel(variant))
                : QStringLiteral("卸载 PP-OCRv6（%1）模型失败，请检查文件权限或稍后重试。")
                      .arg(PpOcrEngine::variantLabel(variant)));
            return;
        }
        *ppBusy = true;
        ppOcrCancel_ = std::make_shared<std::atomic<bool>>(false);
        const auto cancel = ppOcrCancel_;
        const auto alive = alive_;
        const QPointer<QProgressBar> barGuard(ppBar);
        const QPointer<QLabel> stageGuard(ppStage);
        ppBar->setValue(0);
        ppStage->setText(QStringLiteral("准备下载 PP-OCRv6…"));
        refreshPpCard();

        ppOcrWatcher_.disconnect(this);
        connect(&ppOcrWatcher_, &QFutureWatcher<std::pair<bool, QString>>::finished, this,
            [this, variant, ppBusy, refreshPpCard] {
                const auto [ok, error] = ppOcrWatcher_.result();
                *ppBusy = false;
                refreshPpCard();
                refreshOcrEngines();
                if (ok) {
                    showMessage(QStringLiteral("PP-OCRv6（%1）已安装，可在上方「首选 OCR 引擎」切换使用。")
                                    .arg(PpOcrEngine::variantLabel(variant)));
                } else if (!error.isEmpty()) {
                    showMessage(error);
                }
            });
        ppOcrWatcher_.setFuture(QtConcurrent::run([variant, cancel, alive, barGuard, stageGuard] {
            QString error;
            const bool ok = PpOcrEngine::installSync(
                variant,
                *cancel,
                [cancel, alive, barGuard, stageGuard](const PpOcrDownloadProgress& progress) {
                    if (cancel->load() || !alive->load()) return;
                    auto* app = QCoreApplication::instance();
                    if (!app) return;
                    const int pct = qBound(0, qRound(progress.fraction * 100.0), 100);
                    const QString text = progress.stage;
                    QMetaObject::invokeMethod(app, [barGuard, stageGuard, pct, text] {
                        if (barGuard) barGuard->setValue(pct);
                        if (stageGuard) stageGuard->setText(text);
                    }, Qt::QueuedConnection);
                },
                &error);
            return std::pair{ok, error};
        }));
    });
    const auto prevRefresh = refreshOfflineModelCards_;
    refreshOfflineModelCards_ = [prevRefresh, refreshPpCard] {
        if (prevRefresh) prevRefresh();
        refreshPpCard();
    };
    refreshPpCard();
}

void SettingsWindow::buildTranslationSettings(QVBoxLayout& features)
{
    using Provider = TranslationService::Provider;
    translationSettingsAnchor_ = label(QStringLiteral("翻译"), "secondary");
    features.addWidget(translationSettingsAnchor_);

    auto* card = new QFrame;
    card->setObjectName(QStringLiteral("translationConfigCard"));
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(18, 16, 18, 16);
    cardLayout->setSpacing(14);

    const auto formField = [](const QString& title, QWidget* field) {
        auto* box = new QWidget;
        auto* column = new QVBoxLayout(box);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(6);
        auto* caption = new QLabel(title, box);
        caption->setObjectName(QStringLiteral("translationFieldLabel"));
        caption->setBuddy(field);
        field->setAccessibleName(title);
        column->addWidget(caption);
        column->addWidget(field);
        return box;
    };

    auto* provider = new SettingsComboBox;
    provider->setObjectName(QStringLiteral("translationProvider"));
    provider->setMinimumHeight(34);
    for (const auto& entry : TranslationService::providers()) provider->addItem(entry.name, int(entry.provider));
    const auto languageBox = [](const char* name, const auto& languages) {
        auto* box = new SettingsComboBox;
        box->setObjectName(QString::fromLatin1(name));
        box->setMinimumHeight(34);
        for (const auto& entry : languages) box->addItem(entry.name, entry.code);
        return box;
    };
    auto* target = languageBox("translationDefaultLanguage", TranslationService::targetLanguages());
    auto* source = languageBox("screenshotTranslationSource", TranslationService::sourceLanguages());

    auto* baseGrid = new QGridLayout;
    baseGrid->setContentsMargins(0, 0, 0, 0);
    baseGrid->setHorizontalSpacing(12);
    baseGrid->setVerticalSpacing(12);
    baseGrid->setColumnStretch(0, 1);
    baseGrid->setColumnStretch(1, 1);
    baseGrid->addWidget(formField(QStringLiteral("翻译服务"), provider), 0, 0, 1, 2);
    baseGrid->addWidget(formField(QStringLiteral("截图原文语言"), source), 1, 0);
    baseGrid->addWidget(formField(QStringLiteral("截图目标语言"), target), 1, 1);
    cardLayout->addLayout(baseGrid);

    auto* providerDivider = new QFrame(card);
    providerDivider->setObjectName(QStringLiteral("settingsDivider"));
    providerDivider->setFixedHeight(1);
    cardLayout->addWidget(providerDivider);

    struct CustomControls {
        QWidget* panel;
        QGridLayout* fields;
        QLineEdit* endpoint;
        QLineEdit* key;
    };
    const auto customControls = [&](const char* name, const char* endpointName, const char* keyName,
                                    const QString& example, bool fullWidthEndpoint) {
        auto* panel = new QWidget(card);
        panel->setObjectName(QString::fromLatin1(name));
        auto* fields = new QGridLayout(panel);
        fields->setContentsMargins(0, 0, 0, 0);
        fields->setHorizontalSpacing(12);
        fields->setVerticalSpacing(12);
        fields->setColumnStretch(0, 1);
        fields->setColumnStretch(1, 1);
        auto* endpoint = new QLineEdit(panel);
        endpoint->setObjectName(QString::fromLatin1(endpointName));
        endpoint->setMinimumHeight(34);
        endpoint->setPlaceholderText(example);
        auto* key = new QLineEdit(panel);
        key->setObjectName(QString::fromLatin1(keyName));
        key->setMinimumHeight(34);
        key->setEchoMode(QLineEdit::Password);
        key->setPlaceholderText(QStringLiteral("服务需要时输入"));
        if (fullWidthEndpoint) {
            fields->addWidget(formField(QStringLiteral("服务接口"), endpoint), 0, 0, 1, 2);
            fields->addWidget(formField(QStringLiteral("API 密钥"), key), 1, 1);
        } else {
            fields->addWidget(formField(QStringLiteral("服务接口"), endpoint), 0, 0);
            fields->addWidget(formField(QStringLiteral("API 密钥"), key), 0, 1);
        }
        cardLayout->addWidget(panel);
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
                                      QStringLiteral("https://服务地址/translate"), false);
    const auto openAi = customControls("openAiTranslationOptions", "openAiTranslationEndpoint", "openAiTranslationApiKey",
                                       QStringLiteral("https://api.openai.com/v1（自动补全 /chat/completions）"), true);
    auto* model = new QLineEdit(openAi.panel);
    model->setObjectName(QStringLiteral("openAiTranslationModel"));
    model->setMinimumHeight(34);
    model->setPlaceholderText(QStringLiteral("例如：gpt-4o-mini / qwen-plus"));
    openAi.fields->addWidget(formField(QStringLiteral("模型 ID"), model), 1, 0);
    auto* prompt = new QPlainTextEdit(openAi.panel);
    prompt->setObjectName(QStringLiteral("openAiTranslationPrompt"));
    prompt->setPlaceholderText(QStringLiteral("留空保存将恢复默认通用翻译提示词，例如：workspace 统一译为「工作区」。"));
    prompt->setFixedHeight(84);
    openAi.fields->addWidget(formField(QStringLiteral("翻译提示词"), prompt), 2, 0, 1, 2);

    auto* advancedRow = new QWidget(openAi.panel);
    auto* advancedRowLayout = new QHBoxLayout(advancedRow);
    advancedRowLayout->setContentsMargins(0, 2, 0, 0);
    advancedRowLayout->setSpacing(8);
    auto* advancedToggle = new QPushButton(QStringLiteral("▸ 高级选项"), advancedRow);
    advancedToggle->setObjectName(QStringLiteral("openAiAdvancedToggle"));
    advancedToggle->setProperty("buttonVariant", QStringLiteral("ghost"));
    advancedToggle->setCheckable(true);
    advancedToggle->setCursor(Qt::PointingHandCursor);
    advancedToggle->setMinimumHeight(26);
    auto* advancedSummary = new QLabel(advancedRow);
    advancedSummary->setObjectName(QStringLiteral("openAiAdvancedSummary"));
    advancedSummary->setTextFormat(Qt::PlainText);
    advancedRowLayout->addWidget(advancedToggle);
    advancedRowLayout->addWidget(advancedSummary, 1);
    openAi.fields->addWidget(advancedRow, 3, 0, 1, 2);

    auto* advancedPanel = new QWidget(openAi.panel);
    advancedPanel->setObjectName(QStringLiteral("openAiAdvancedOptions"));
    auto* advancedGrid = new QHBoxLayout(advancedPanel);
    advancedGrid->setContentsMargins(0, 2, 0, 2);
    advancedGrid->setSpacing(14);

    auto* thinkingMode = new SettingsComboBox(advancedPanel);
    thinkingMode->setObjectName(QStringLiteral("openAiThinkingMode"));
    thinkingMode->setMinimumHeight(34);
    thinkingMode->addItem(QStringLiteral("自动关闭"), int(TranslationService::ThinkingMode::AutoOff));
    thinkingMode->addItem(QStringLiteral("开启"), int(TranslationService::ThinkingMode::On));
    thinkingMode->addItem(QStringLiteral("跟随服务端"), int(TranslationService::ThinkingMode::ServerDefault));
    advancedGrid->addWidget(formField(QStringLiteral("思考模式"), thinkingMode), 2);

    auto* tempBox = new QWidget(advancedPanel);
    auto* tempRow = new QHBoxLayout(tempBox);
    tempRow->setContentsMargins(0, 0, 0, 0);
    tempRow->setSpacing(8);
    tempBox->setMinimumHeight(34);
    auto* temperature = new PropSlider(-1, 20, 3, tempBox, false);
    temperature->setObjectName(QStringLiteral("openAiTemperature"));
    temperature->setUseToolbarTheme(false);
    temperature->setSliderWidth(112);
    auto* temperatureValue = new QLabel(tempBox);
    temperatureValue->setObjectName(QStringLiteral("openAiTemperatureValue"));
    temperatureValue->setMinimumWidth(30);
    temperatureValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    tempRow->addWidget(temperature);
    tempRow->addWidget(temperatureValue);
    advancedGrid->addWidget(formField(QStringLiteral("温度值"), tempBox), 2);

    auto* streamBox = new QWidget(advancedPanel);
    auto* streamRow = new QHBoxLayout(streamBox);
    streamRow->setContentsMargins(0, 0, 0, 0);
    streamBox->setMinimumHeight(34);
    auto* streamToggle = new SettingsToggle(themes_, streamBox);
    streamToggle->setObjectName(QStringLiteral("openAiStreamEnabled"));
    streamToggle->setAccessibleName(QStringLiteral("流式输出"));
    streamRow->addWidget(streamToggle, 0, Qt::AlignLeft | Qt::AlignVCenter);
    advancedGrid->addWidget(formField(QStringLiteral("流式输出"), streamBox), 1);

    advancedPanel->hide();
    openAi.fields->addWidget(advancedPanel, 4, 0, 1, 2);

    const auto formatTemperature = [](int sliderValue) {
        return sliderValue < 0 ? QStringLiteral("默认") : QString::number(sliderValue / 10.0, 'f', 1);
    };
    const auto refreshAdvancedSummary = [thinkingMode, temperature, temperatureValue, streamToggle, advancedSummary, formatTemperature] {
        const auto tempText = formatTemperature(temperature->value());
        temperatureValue->setText(tempText);
        advancedSummary->setText(QStringLiteral("思考: %1 · 温度: %2 · 流式: %3")
            .arg(thinkingMode->currentText(), tempText,
                 streamToggle->isChecked() ? QStringLiteral("开") : QStringLiteral("关")));
    };
    connect(advancedToggle, &QPushButton::toggled, this, [advancedToggle, advancedPanel](bool expanded) {
        advancedToggle->setText(expanded ? QStringLiteral("▾ 高级选项") : QStringLiteral("▸ 高级选项"));
        advancedPanel->setVisible(expanded);
    });
    connect(thinkingMode, &QComboBox::currentIndexChanged, this, refreshAdvancedSummary);
    connect(temperature, &PropSlider::valueChanged, this, refreshAdvancedSummary);
    connect(streamToggle, &QCheckBox::toggled, this, refreshAdvancedSummary);

    auto* footerDivider = new QFrame(card);
    footerDivider->setObjectName(QStringLiteral("settingsDivider"));
    footerDivider->setFixedHeight(1);
    cardLayout->addWidget(footerDivider);

    auto* footer = new QHBoxLayout;
    footer->setContentsMargins(0, 0, 0, 0);
    footer->setSpacing(8);
    auto* status = new QLabel(card);
    status->setObjectName(QStringLiteral("translationStatus"));
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    footer->addWidget(status, 1);
    auto* test = new QPushButton(QStringLiteral("测试翻译"), card);
    test->setObjectName(QStringLiteral("testOpenAiTranslation"));
    test->setCursor(Qt::PointingHandCursor);
    test->setMinimumHeight(34);
    test->setMinimumWidth(88);
    footer->addWidget(test);
    auto* save = new QPushButton(QStringLiteral("保存翻译设置"), card);
    save->setObjectName(QStringLiteral("saveTranslationSettings"));
    save->setProperty("buttonVariant", QStringLiteral("primary"));
    save->setCursor(Qt::PointingHandCursor);
    save->setMinimumHeight(34);
    save->setMinimumWidth(112);
    footer->addWidget(save);
    cardLayout->addLayout(footer);

    features.addWidget(card);
    features.addSpacing(10);

    const auto setStatus = [status](const QString& text, const char* tone = "") {
        status->setText(text);
        status->setProperty("statusTone", QString::fromLatin1(tone));
        status->style()->unpolish(status);
        status->style()->polish(status);
    };

    const auto selected = [provider] { return Provider(provider->currentData().toInt()); };
    const auto updateCustom = [this, libre, openAi, providerDivider, selected, test] {
        const auto choice = selected();
        const bool hasCustomFields = choice == Provider::LibreTranslate || choice == Provider::OpenAI;
        providerDivider->setVisible(hasCustomFields);
        libre.panel->setVisible(choice == Provider::LibreTranslate);
        openAi.panel->setVisible(choice == Provider::OpenAI);
        test->setVisible(choice == Provider::OpenAI || choice == Provider::Offline);
        if (!hasCustomFields || featureTabs_->currentIndex() != Recognition) return;
        const auto& controls = choice == Provider::OpenAI ? openAi : libre;
        const auto address = controls.endpoint->text().trimmed();
        if (!address.isEmpty() && !controls.key->isModified()) controls.key->setText(loadTranslationKey(address));
    };
    connect(featureTabs_, &QTabBar::currentChanged, this, updateCustom);

    const auto readSettings = [selected, libre, openAi, model, prompt, thinkingMode, temperature, streamToggle, target, source] {
        auto settings = TranslationService::loadSettings();
        settings.provider = selected();
        settings.target = target->currentData().toString();
        settings.screenshotSource = source->currentData().toString();
        if (settings.provider == Provider::LibreTranslate) settings.endpoint = libre.endpoint->text().trimmed();
        if (settings.provider == Provider::OpenAI) {
            settings.openAiEndpoint = openAi.endpoint->text().trimmed();
            settings.model = model->text().trimmed();
            settings.prompt = prompt->toPlainText().trimmed();
            settings.thinkingMode = TranslationService::ThinkingMode(thinkingMode->currentData().toInt());
            settings.temperature = temperature->value() < 0 ? -1.0 : temperature->value() / 10.0;
            settings.stream = streamToggle->isChecked();
        }
        return settings;
    };
    connect(save, &QPushButton::clicked, this, [this, readSettings, libre, openAi, prompt, setStatus] {
        const auto settings = readSettings();
        const auto error = TranslationService::configurationError(settings);
        if (!error.isEmpty()) {
            setStatus(error, "error");
            return;
        }
        const bool usesKey = settings.provider == Provider::LibreTranslate || settings.provider == Provider::OpenAI;
        const auto& controls = settings.provider == Provider::OpenAI ? openAi : libre;
        if (usesKey && controls.key->isModified()
            && !saveTranslationKey(settings.activeEndpoint(), controls.key->text().trimmed())) {
            setStatus(QStringLiteral("无法将 API 密钥保存到系统凭据库。"), "error");
            return;
        }
        const bool saved = TranslationService::saveSettings(settings);
        if (saved) {
            if (usesKey) controls.key->setModified(false);
            if (settings.provider == Provider::OpenAI && settings.prompt.isEmpty()) {
                prompt->setPlainText(TranslationService::defaultOpenAiPrompt());
            }
            updateResetButtons();
        }
        setStatus(saved ? QStringLiteral("翻译设置已保存。") : QStringLiteral("无法保存翻译设置。"),
                  saved ? "ok" : "error");
    });
    connect(test, &QPushButton::clicked, this, [this, test, readSettings, openAi, setStatus] {
        auto settings = readSettings();
        const auto error = TranslationService::configurationError(settings);
        if (!error.isEmpty()) {
            setStatus(error, "error");
            return;
        }
        settings.quickSource = QStringLiteral("en");
        settings.quickTarget = QStringLiteral("zh");
        const auto key = openAi.key->isModified() ? openAi.key->text().trimmed() : loadTranslationKey(settings.activeEndpoint());
        test->setEnabled(false);
        setStatus(QStringLiteral("正在测试翻译…"));
        auto* service = new TranslationService;
        service->setParent(this);
        service->requestQuick(settings, QStringLiteral("Hello, world!"), key, [service, test, setStatus](const QString& text, const QString& error) {
            service->deleteLater();
            test->setEnabled(true);
            setStatus(error.isEmpty() ? QStringLiteral("测试成功：%1").arg(text) : error,
                      error.isEmpty() ? "ok" : "error");
        });
    });
    connect(provider, &QComboBox::currentIndexChanged, this, [this, selected, updateCustom, setStatus] {
        auto settings = TranslationService::loadSettings();
        settings.provider = selected();
        if (!TranslationService::saveSettings(settings)) showMessage(QStringLiteral("无法保存翻译服务设置。"));
        updateCustom();
        setStatus({});
        updateResetButtons();
    });
    restoreTranslationControls_ = [provider, libre, openAi, model, prompt, thinkingMode, temperature, streamToggle,
                                   refreshAdvancedSummary, target, source, setStatus, updateCustom] {
        const auto settings = TranslationService::loadSettings();
        const QSignalBlocker guard(provider);
        const QSignalBlocker thinkingGuard(thinkingMode);
        const QSignalBlocker tempGuard(temperature);
        const QSignalBlocker streamGuard(streamToggle);
        provider->setCurrentIndex(provider->findData(int(settings.provider)));
        libre.endpoint->setText(settings.endpoint);
        libre.key->clear();
        openAi.endpoint->setText(settings.openAiEndpoint);
        openAi.key->clear();
        model->setText(settings.model);
        prompt->setPlainText(settings.prompt);
        thinkingMode->setCurrentIndex(qMax(0, thinkingMode->findData(int(settings.thinkingMode))));
        temperature->setValue(settings.temperature < 0.0 ? -1 : qBound(0, qRound(settings.temperature * 10.0), 20));
        streamToggle->setChecked(settings.stream);
        target->setCurrentIndex(target->findData(settings.target));
        source->setCurrentIndex(source->findData(settings.screenshotSource));
        refreshAdvancedSummary();
        updateCustom();
        setStatus({});
    };
    restoreTranslationControls_();

    auto* offlineCard = new QFrame;
    offlineCard->setObjectName(QStringLiteral("settingsOption"));
    auto* offlineLayout = new QVBoxLayout(offlineCard);
    offlineLayout->setContentsMargins(16, 14, 16, 14);
    offlineLayout->setSpacing(8);

    auto* offlineTop = new QHBoxLayout;
    offlineTop->setSpacing(10);
    offlineTop->addWidget(label(QStringLiteral("离线翻译"), "featureFieldLabel"));
    auto* packCombo = new SettingsComboBox;
    packCombo->setObjectName(QStringLiteral("offlineTranslationPack"));
    packCombo->setMinimumWidth(124);
    for (const auto& pack : OfflineTranslation::packs()) {
        packCombo->addItem(pack.name, pack.id);
    }
    offlineTop->addWidget(packCombo);
    auto* packStatus = label({}, "secondary");
    packStatus->setObjectName(QStringLiteral("offlineTranslationStatus"));
    offlineTop->addWidget(packStatus);
    offlineTop->addStretch();
    auto* packAction = new QPushButton(QStringLiteral("下载"));
    packAction->setObjectName(QStringLiteral("offlineTranslationActionButton"));
    packAction->setMinimumHeight(30);
    packAction->setMinimumWidth(72);
    offlineTop->addWidget(packAction);
    offlineLayout->addLayout(offlineTop);

    auto* offlineDesc = label(
        QStringLiteral("采用 Firefox 方案，支持简体中文、繁体中文、英文、俄语、韩语、日语、法语、西班牙语、德语互译，按需下载离线语言包，断网可用。下载后可在上方「翻译服务」选择「离线翻译」。"),
        "secondary");
    offlineDesc->setWordWrap(true);
    offlineLayout->addWidget(offlineDesc);

    auto* installedSummary = label({}, "secondary");
    installedSummary->setObjectName(QStringLiteral("offlineTranslationInstalledSummary"));
    installedSummary->setWordWrap(true);
    offlineLayout->addWidget(installedSummary);

    auto* trProgressRow = new QWidget;
    auto* trProgressLayout = new QVBoxLayout(trProgressRow);
    trProgressLayout->setContentsMargins(0, 2, 0, 0);
    trProgressLayout->setSpacing(4);
    auto* trBar = new QProgressBar;
    trBar->setObjectName(QStringLiteral("offlineTranslationProgressBar"));
    trBar->setRange(0, 100);
    trBar->setTextVisible(false);
    trBar->setFixedHeight(6);
    auto* trStage = label({}, "secondary");
    trStage->setObjectName(QStringLiteral("offlineTranslationProgressText"));
    trProgressLayout->addWidget(trBar);
    trProgressLayout->addWidget(trStage);
    trProgressRow->hide();
    offlineLayout->addWidget(trProgressRow);

    features.addWidget(offlineCard);

    const auto trBusy = std::make_shared<bool>(false);
    const auto refreshOfflineCard = [packCombo, packStatus, packAction, installedSummary, trProgressRow, trBusy] {
        const QString packId = packCombo->currentData().toString();
        QString sizeHint;
        for (const auto& info : OfflineTranslation::packs()) {
            if (info.id == packId) {
                sizeHint = info.sizeHint;
                break;
            }
        }
        const bool supported = OfflineTranslation::isPlatformSupported();
        const bool installed = OfflineTranslation::isPackInstalled(packId);
        const bool busy = *trBusy;

        packCombo->setEnabled(!busy);
        trProgressRow->setVisible(busy);
        if (!supported) {
            packStatus->setText(QStringLiteral("当前架构暂不支持"));
            packStatus->setProperty("statusTone", QStringLiteral("error"));
            packAction->setText(QStringLiteral("不可用"));
            packAction->setProperty("buttonVariant", QStringLiteral("outline"));
            packAction->setEnabled(false);
        } else if (busy) {
            packStatus->setText(QStringLiteral("正在下载…"));
            packStatus->setProperty("statusTone", QString{});
            packAction->setText(QStringLiteral("取消"));
            packAction->setProperty("buttonVariant", QStringLiteral("outline"));
            packAction->setEnabled(true);
        } else if (installed) {
            packStatus->setText(QStringLiteral("已安装 · %1").arg(sizeHint));
            packStatus->setProperty("statusTone", QStringLiteral("ok"));
            packAction->setText(QStringLiteral("卸载"));
            packAction->setProperty("buttonVariant", QStringLiteral("outline"));
            packAction->setEnabled(true);
        } else {
            packStatus->setText(QStringLiteral("%1 · 未下载").arg(sizeHint));
            packStatus->setProperty("statusTone", QString{});
            packAction->setText(QStringLiteral("下载"));
            packAction->setProperty("buttonVariant", QStringLiteral("primary"));
            packAction->setEnabled(true);
        }
        packStatus->style()->unpolish(packStatus);
        packStatus->style()->polish(packStatus);
        packAction->style()->unpolish(packAction);
        packAction->style()->polish(packAction);

        const auto installedIds = OfflineTranslation::installedPacks();
        if (installedIds.isEmpty()) {
            installedSummary->hide();
        } else {
            QStringList names;
            for (const auto& id : installedIds) names.append(OfflineTranslation::packName(id));
            installedSummary->setText(QStringLiteral("已安装语言包：%1").arg(names.join(QStringLiteral(" · "))));
            installedSummary->show();
        }
    };

    connect(packCombo, &QComboBox::currentIndexChanged, this, refreshOfflineCard);
    connect(packAction, &QPushButton::clicked, this, [this, packCombo, trBar, trStage, trBusy, refreshOfflineCard] {
        if (*trBusy) {
            if (offlineTranslationCancel_) offlineTranslationCancel_->store(true);
            return;
        }
        const QString packId = packCombo->currentData().toString();
        const QString name = OfflineTranslation::packName(packId);
        if (OfflineTranslation::isPackInstalled(packId)) {
            const bool removed = OfflineTranslation::uninstallPack(packId);
            refreshOfflineCard();
            showMessage(removed
                ? QStringLiteral("已卸载离线翻译语言包（%1）。").arg(name)
                : QStringLiteral("卸载离线翻译语言包（%1）失败，请检查文件权限或稍后重试。").arg(name));
            return;
        }
        *trBusy = true;
        offlineTranslationCancel_ = std::make_shared<std::atomic<bool>>(false);
        const auto cancel = offlineTranslationCancel_;
        const auto alive = alive_;
        const QPointer<QProgressBar> barGuard(trBar);
        const QPointer<QLabel> stageGuard(trStage);
        trBar->setValue(0);
        trStage->setText(QStringLiteral("准备下载 %1…").arg(name));
        refreshOfflineCard();

        offlineTranslationWatcher_.disconnect(this);
        connect(&offlineTranslationWatcher_, &QFutureWatcher<std::pair<bool, QString>>::finished, this,
            [this, name, trBusy, refreshOfflineCard] {
                const auto [ok, error] = offlineTranslationWatcher_.result();
                *trBusy = false;
                refreshOfflineCard();
                if (ok) {
                    showMessage(QStringLiteral("离线翻译语言包（%1）已安装，可在上方「翻译服务」选择「离线翻译」使用。").arg(name));
                } else if (!error.isEmpty()) {
                    showMessage(error);
                }
            });
        offlineTranslationWatcher_.setFuture(QtConcurrent::run([packId, cancel, alive, barGuard, stageGuard] {
            QString error;
            const bool ok = OfflineTranslation::installPackSync(
                packId,
                *cancel,
                [cancel, alive, barGuard, stageGuard](const OfflineTranslationProgress& progress) {
                    if (cancel->load() || !alive->load()) return;
                    auto* app = QCoreApplication::instance();
                    if (!app) return;
                    const int pct = qBound(0, qRound(progress.fraction * 100.0), 100);
                    const QString text = progress.stage;
                    QMetaObject::invokeMethod(app, [barGuard, stageGuard, pct, text] {
                        if (barGuard) barGuard->setValue(pct);
                        if (stageGuard) stageGuard->setText(text);
                    }, Qt::QueuedConnection);
                },
                &error);
            return std::pair{ok, error};
        }));
    });

    const auto prevRefresh = refreshOfflineModelCards_;
    refreshOfflineModelCards_ = [prevRefresh, refreshOfflineCard] {
        if (prevRefresh) prevRefresh();
        refreshOfflineCard();
    };
    refreshOfflineCard();
}

void SettingsWindow::buildOfflineModelStorage(QVBoxLayout& page)
{
    page.addSpacing(8);
    page.addWidget(label(QStringLiteral("离线模型存储"), "secondary"));

    auto* card = new QFrame;
    card->setObjectName(QStringLiteral("settingsOption"));
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(8);

    auto* topRow = new QHBoxLayout;
    topRow->setSpacing(8);
    auto* textCol = new QVBoxLayout;
    textCol->setContentsMargins(0, 0, 0, 0);
    textCol->setSpacing(3);
    textCol->addWidget(label(QStringLiteral("模型存储目录"), "featureFieldLabel"));
    auto* summary = label(ModelManager::directory(), "secondary");
    summary->setObjectName(QStringLiteral("pluginDirectoryLabel"));
    summary->setWordWrap(true);
    textCol->addWidget(summary);
    topRow->addLayout(textCol, 1);

    auto* chooseDir = new QPushButton(QStringLiteral("更改目录"));
    chooseDir->setObjectName(QStringLiteral("choosePluginDirectory"));
    chooseDir->setProperty("buttonVariant", QStringLiteral("outline"));
    chooseDir->setMinimumHeight(30);
    auto* openDir = new QPushButton(QStringLiteral("打开目录"));
    openDir->setObjectName(QStringLiteral("openPluginDirectory"));
    openDir->setProperty("buttonVariant", QStringLiteral("outline"));
    openDir->setMinimumHeight(30);
    topRow->addWidget(chooseDir, 0, Qt::AlignVCenter);
    topRow->addWidget(openDir, 0, Qt::AlignVCenter);
    layout->addLayout(topRow);

    const auto formatBadges = [] {
        const auto langs = ModelManager::installedTesseractLanguages();
        return langs.isEmpty()
            ? QStringLiteral("用于存放本地离线文字识别与离线翻译模型包（当前尚未检测到额外语言包）")
            : QStringLiteral("已检测本地语言包：%1").arg(langs.join(QStringLiteral(" · ")));
    };
    auto* langBadge = label(formatBadges(), "secondary");
    langBadge->setObjectName(QStringLiteral("tesseractModelBadges"));
    langBadge->setWordWrap(true);
    layout->addWidget(langBadge);
    page.addWidget(card);

    connect(chooseDir, &QPushButton::clicked, this, [this, chooseDir, summary, langBadge, formatBadges] {
        if (modelMigrationWatcher_.isRunning()) return;
        const QString picked = QFileDialog::getExistingDirectory(this, QStringLiteral("选择离线模型存储目录"), ModelManager::directory());
        if (picked.isEmpty()) return;
        chooseDir->setEnabled(false);
        showMessage(QStringLiteral("正在迁移离线模型目录，请稍候…"));
        modelMigrationWatcher_.disconnect(this);
        connect(&modelMigrationWatcher_, &QFutureWatcher<std::pair<bool, QString>>::finished, this,
                [this, chooseDir, summary, langBadge, formatBadges] {
                    chooseDir->setEnabled(true);
                    const auto [ok, error] = modelMigrationWatcher_.result();
                    if (ok) {
                        summary->setText(ModelManager::directory());
                        langBadge->setText(formatBadges());
                        if (refreshOfflineModelCards_) refreshOfflineModelCards_();
                        refreshOcrEngines();
                        showMessage(QStringLiteral("已更新离线模型存储目录。"));
                    } else {
                        showMessage(error);
                    }
                });
        modelMigrationWatcher_.setFuture(QtConcurrent::run([picked] {
            QString error;
            const bool ok = ModelManager::migrateDirectory(picked, &error);
            return std::pair{ok, error};
        }));
    });
    connect(openDir, &QPushButton::clicked, this, [] {
        const QString dir = ModelManager::directory();
        QDir().mkpath(dir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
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
    screenshotRadius_ = new SettingsSpinBox;
    screenshotRadius_->setFixedWidth(140);
    screenshotRadius_->setRange(0, 32);
    screenshotRadius_->setSuffix(QStringLiteral(" px"));
    addRow(page, QStringLiteral("截图导出圆角"), screenshotRadius_);
    addRow(page, QStringLiteral("截图导出阴影"),
           preferenceToggle(themes, "screenshotExportShadow", &CapturePreferences::screenshotExportShadow));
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

void SettingsWindow::buildClipboard(QVBoxLayout& page, ThemeManager& themes)
{
    addRow(page, QStringLiteral("记录剪贴板历史"),
           preferenceToggle(themes, "clipboardHistoryEnabled", &CapturePreferences::clipboardHistoryEnabled),
           compactRowHeight, label(QStringLiteral("新复制的内容保存在本机。关闭后暂停记录，已有历史仍可使用。"), "secondary"));
    addRow(page, QStringLiteral("选中后自动粘贴"),
           preferenceToggle(themes, "clipboardAutoPaste", &CapturePreferences::clipboardAutoPaste));
#ifdef Q_OS_MACOS
    auto* clipboardPermission = accessibilityPermissionButton();
    clipboardPermission->setToolTip(QStringLiteral("自动粘贴需要 macOS 辅助功能权限"));
    addRow(page, QStringLiteral("辅助功能权限"), clipboardPermission);
#endif
    addRow(page, QStringLiteral("记录文本和链接"),
           preferenceToggle(themes, "clipboardRecordText", &CapturePreferences::clipboardRecordText));
    addRow(page, QStringLiteral("记录图片"),
           preferenceToggle(themes, "clipboardRecordImages", &CapturePreferences::clipboardRecordImages));
    addRow(page, QStringLiteral("记录文件"),
           preferenceToggle(themes, "clipboardRecordFiles", &CapturePreferences::clipboardRecordFiles));
    addRow(page, QStringLiteral("悬停预览"),
           preferenceToggle(themes, "quickClipboardHoverPreview", &CapturePreferences::clipboardHoverPreview));
    auto* clipboardShortcut = new QPushButton(QStringLiteral("设置呼出快捷键"));
    connect(clipboardShortcut, &QPushButton::clicked, this, [this] { navigation_->button(globalShortcutsPage_)->setChecked(true); });
    addRow(page, QStringLiteral("快捷键"), clipboardShortcut);
    auto* entryLimit = preferenceNumber("clipboardEntryLimit", &CapturePreferences::clipboardEntryLimit, 20, 300);
    entryLimit->setFixedWidth(140);
    entryLimit->setSuffix(QStringLiteral(" 条"));
    addRow(page, QStringLiteral("保留条数"), entryLimit);
    auto* diskBudget = preferenceNumber("clipboardDiskBudgetMiB", &CapturePreferences::clipboardDiskBudgetMiB, 64, 1024);
    diskBudget->setFixedWidth(140);
    diskBudget->setSuffix(QStringLiteral(" MiB"));
    addRow(page, QStringLiteral("磁盘预算"), diskBudget);
    auto* manageClipboard = new QPushButton(QStringLiteral("管理与清理历史"));
    connect(manageClipboard, &QPushButton::clicked, this, &SettingsWindow::selectClipboardHistory);
    addRow(page, QStringLiteral("本机历史"), manageClipboard);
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
        restoreTranslationControls_();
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

void SettingsWindow::refreshOcrEngines()
{
    if (ocrEngines_.isRunning()) return;
    ocrStatus_->setText(QStringLiteral("正在检测…"));
    ocrEngines_.setFuture(QtConcurrent::run([] { return OcrService(nativeOcrBackend()).engines(); }));
}
