#include "settings/settings_page_helpers.h"

#include "capture/capture_media.h"
#include "config/capture_history.h"
#include "config/capture_output.h"
#include "platform/ocr_backend.h"
#include "platform/screen_capture.h"
#include "text/translation_service.h"
#include "theme/theme_manager.h"
#include "translation_key.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyle>
#include <QTabBar>
#include <QVBoxLayout>
#include <QtConcurrentRun>

using namespace SettingsUi;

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
                                       QStringLiteral("https://api.openai.com/v1/chat/completions"), true);
    auto* model = new QLineEdit(openAi.panel);
    model->setObjectName(QStringLiteral("openAiTranslationModel"));
    model->setMinimumHeight(34);
    model->setPlaceholderText(QStringLiteral("例如：gpt-4o-mini / qwen-plus"));
    openAi.fields->addWidget(formField(QStringLiteral("模型 ID"), model), 1, 0);
    auto* prompt = new QPlainTextEdit(openAi.panel);
    prompt->setObjectName(QStringLiteral("openAiTranslationPrompt"));
    prompt->setPlaceholderText(QStringLiteral("例如：保留产品名，workspace 统一译为「工作区」。"));
    prompt->setFixedHeight(68);
    openAi.fields->addWidget(formField(QStringLiteral("翻译偏好（可选）"), prompt), 2, 0, 1, 2);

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
        providerDivider->setVisible(choice != Provider::Online);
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
    connect(save, &QPushButton::clicked, this, [this, readSettings, libre, openAi, setStatus] {
        const auto settings = readSettings();
        const auto error = TranslationService::configurationError(settings);
        if (!error.isEmpty()) {
            setStatus(error, "error");
            return;
        }
        const auto& controls = settings.provider == Provider::OpenAI ? openAi : libre;
        if (settings.provider != Provider::Online && controls.key->isModified()
            && !saveTranslationKey(settings.activeEndpoint(), controls.key->text().trimmed())) {
            setStatus(QStringLiteral("无法将 API 密钥保存到系统凭据库。"), "error");
            return;
        }
        const bool saved = TranslationService::saveSettings(settings);
        if (saved) {
            if (settings.provider != Provider::Online) controls.key->setModified(false);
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
    restoreTranslationControls_ = [provider, libre, openAi, model, prompt, target, source, setStatus, updateCustom] {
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
        setStatus({});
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
    screenshotRadius_ = new SettingsSpinBox;
    screenshotRadius_->setFixedWidth(140);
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

void SettingsWindow::refreshOcrEngines()
{
    if (ocrEngines_.isRunning()) return;
    ocrStatus_->setText(QStringLiteral("正在检测…"));
    ocrEngines_.setFuture(QtConcurrent::run([] { return OcrService(nativeOcrBackend()).engines(); }));
}
