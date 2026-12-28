#include "settings/settings_page_helpers.h"

#include "common/prop_slider.h"
#include "text/offline_translation.h"
#include "text/translation_service.h"
#include "translation_key.h"

#include <QCoreApplication>
#include <QLineEdit>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QtConcurrentRun>

using namespace SettingsUi;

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

    auto* trError = label({}, "secondary");
    trError->setObjectName(QStringLiteral("offlineTranslationError"));
    trError->setWordWrap(true);
    trError->hide();
    offlineLayout->addWidget(trError);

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

    connect(packCombo, &QComboBox::currentIndexChanged, this, [trError, refreshOfflineCard] {
        trError->clear();
        trError->hide();
        refreshOfflineCard();
    });
    connect(packAction, &QPushButton::clicked, this, [this, packCombo, trBar, trStage, trError, trBusy, refreshOfflineCard] {
        if (*trBusy) {
            if (offlineTranslationCancel_) offlineTranslationCancel_->store(true);
            return;
        }
        trError->clear();
        trError->hide();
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
        trBar->setRange(0, 0);
        trStage->setText(QStringLiteral("正在连接下载服务器（%1）…").arg(name));
        refreshOfflineCard();

        offlineTranslationWatcher_.disconnect(this);
        connect(&offlineTranslationWatcher_, &QFutureWatcher<std::pair<bool, QString>>::finished, this,
            [this, name, trBar, trError, trBusy, refreshOfflineCard] {
                const auto [ok, error] = offlineTranslationWatcher_.result();
                *trBusy = false;
                trBar->setRange(0, 100);
                trBar->setValue(ok ? 100 : 0);
                refreshOfflineCard();
                if (ok) {
                    trError->clear();
                    trError->hide();
                    showMessage(QStringLiteral("离线翻译语言包（%1）已安装，可在上方「翻译服务」选择「离线翻译」使用。").arg(name));
                } else if (!error.isEmpty()) {
                    trError->setProperty("statusTone", QStringLiteral("error"));
                    trError->style()->unpolish(trError);
                    trError->style()->polish(trError);
                    trError->setText(error);
                    trError->show();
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
                    const bool indeterminate = progress.indeterminate;
                    QMetaObject::invokeMethod(app, [barGuard, stageGuard, pct, text, indeterminate] {
                        if (barGuard) {
                            if (indeterminate) {
                                if (barGuard->minimum() != 0 || barGuard->maximum() != 0) barGuard->setRange(0, 0);
                            } else {
                                if (barGuard->minimum() != 0 || barGuard->maximum() != 100) barGuard->setRange(0, 100);
                                barGuard->setValue(pct);
                            }
                        }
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
