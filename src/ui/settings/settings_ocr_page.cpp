#include "settings/settings_page_helpers.h"

#include "imaging/image_io.h"
#include "platform/ocr_backend.h"
#include "text/model_manager.h"
#include "text/ppocr_engine.h"
#include "text/text_tools.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QMetaObject>
#include <QPointer>
#include <QProgressBar>
#include <QUrl>
#include <QtConcurrentRun>

using namespace SettingsUi;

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

    auto* card = new QFrame;
    card->setObjectName(QStringLiteral("ocrConfigCard"));
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(18, 16, 18, 16);
    cardLayout->setSpacing(14);

    const auto formField = [](const QString& title, QWidget* field) {
        auto* box = new QWidget;
        auto* column = new QVBoxLayout(box);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(6);
        auto* caption = new QLabel(title, box);
        caption->setObjectName(QStringLiteral("ocrFieldLabel"));
        caption->setBuddy(field);
        field->setAccessibleName(title);
        column->addWidget(caption);
        column->addWidget(field);
        return box;
    };

    ocrEngine_ = new SettingsComboBox;
    ocrEngine_->setObjectName(QStringLiteral("ocrEngine"));
    ocrEngine_->setMinimumHeight(34);
    ocrEngine_->setEnabled(false);

    auto* resultMode = preferenceChoice("ocrResultMode", &CapturePreferences::ocrReflow,
        {QStringLiteral("原位显示"), QStringLiteral("文本重排")});
    resultMode->setMinimumHeight(34);

    auto* baseGrid = new QGridLayout;
    baseGrid->setContentsMargins(0, 0, 0, 0);
    baseGrid->setHorizontalSpacing(12);
    baseGrid->setColumnStretch(0, 1);
    baseGrid->setColumnStretch(1, 1);
    baseGrid->addWidget(formField(QStringLiteral("首选 OCR 引擎"), ocrEngine_), 0, 0);
    baseGrid->addWidget(formField(QStringLiteral("识别结果模式"), resultMode), 0, 1);
    cardLayout->addLayout(baseGrid);

    auto* divider = new QFrame(card);
    divider->setObjectName(QStringLiteral("settingsDivider"));
    divider->setFixedHeight(1);
    cardLayout->addWidget(divider);

    auto* summaryPanel = new QWidget(card);
    summaryPanel->setObjectName(QStringLiteral("ocrSummaryPanel"));
    auto* summaryRow = new QHBoxLayout(summaryPanel);
    summaryRow->setContentsMargins(0, 0, 0, 0);
    summaryRow->setSpacing(10);
    ocrStatus_ = new QLabel(QStringLiteral("正在检测本地 OCR 引擎…"), summaryPanel);
    ocrStatus_->setObjectName(QStringLiteral("ocrStatus"));
    ocrStatus_->setAccessibleName(QStringLiteral("OCR 后端"));
    ocrStatus_->setWordWrap(true);
    summaryRow->addWidget(ocrStatus_, 1);
    auto* jumpToPpOcr = new QPushButton(QStringLiteral("管理 PP-OCRv6 增强模型 →"), summaryPanel);
    jumpToPpOcr->setObjectName(QStringLiteral("ocrJumpToPpOcr"));
    jumpToPpOcr->setProperty("buttonVariant", QStringLiteral("ghost"));
    jumpToPpOcr->setCursor(Qt::PointingHandCursor);
    jumpToPpOcr->setMinimumHeight(26);
    summaryRow->addWidget(jumpToPpOcr, 0, Qt::AlignVCenter);
    cardLayout->addWidget(summaryPanel);

    auto* ppPanel = new QWidget(card);
    ppPanel->setObjectName(QStringLiteral("ppOcrPanel"));
    auto* ppLayout = new QVBoxLayout(ppPanel);
    ppLayout->setContentsMargins(0, 0, 0, 0);
    ppLayout->setSpacing(8);

    auto* ppTop = new QHBoxLayout;
    ppTop->setContentsMargins(0, 0, 0, 0);
    ppTop->setSpacing(10);
    ppTop->addWidget(label(QStringLiteral("模型档位"), "featureFieldLabel"));
    auto* ppVariant = new SettingsComboBox;
    ppVariant->setObjectName(QStringLiteral("ppOcrVariant"));
    ppVariant->setMinimumWidth(144);
    ppVariant->setMinimumHeight(32);
    for (const auto& info : PpOcrEngine::variants()) {
        ppVariant->addItem(QStringLiteral("%1（%2）").arg(info.name, info.sizeHint), int(info.variant));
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

    auto* ppDesc = label({}, "secondary");
    ppDesc->setObjectName(QStringLiteral("ppOcrDescription"));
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

    auto* ppError = label({}, "secondary");
    ppError->setObjectName(QStringLiteral("ppOcrError"));
    ppError->setWordWrap(true);
    ppError->hide();
    ppLayout->addWidget(ppError);

    ppPanel->hide();
    cardLayout->addWidget(ppPanel);

    page.addWidget(card);
    page.addSpacing(8);

    const auto ppBusy = std::make_shared<bool>(false);
    const auto engineStatuses = std::make_shared<QList<OcrEngineStatus>>();

    const auto setTone = [](QLabel* target, const QString& tone) {
        if (target->property("statusTone").toString() == tone) return;
        target->setProperty("statusTone", tone);
        target->style()->unpolish(target);
        target->style()->polish(target);
    };

    const auto refreshOcrContext = [this, summaryPanel, ppPanel, jumpToPpOcr, ppVariant, ppStatus, ppDesc, ppAction,
                                    ppProgressRow, ppBusy, engineStatuses, setTone] {
        const auto currentEngine = preferences_.ocrEngine;
        const bool showPp = currentEngine == OcrEngine::PpOcr || *ppBusy;
        summaryPanel->setVisible(!showPp);
        ppPanel->setVisible(showPp);

        const auto findStatus = [&](OcrEngine engine) -> const OcrEngineStatus* {
            for (const auto& s : *engineStatuses) {
                if (s.engine == engine) return &s;
            }
            return nullptr;
        };

        if (!showPp) {
            QStringList unavailableReasons;
            for (const auto& s : *engineStatuses) {
                if (!s.available && !s.reason.isEmpty()) unavailableReasons.append(s.reason);
            }
            ocrStatus_->setToolTip(unavailableReasons.join(u'\n'));

            if (engineStatuses->isEmpty()) {
                ocrStatus_->setText(QStringLiteral("正在检测本地 OCR 引擎…"));
                setTone(ocrStatus_, {});
                jumpToPpOcr->setVisible(false);
            } else if (currentEngine == OcrEngine::Automatic) {
                const OcrEngineStatus* firstAvailable = nullptr;
                QStringList chain;
                for (const auto& s : *engineStatuses) {
                    chain.append(OcrService::engineName(s.engine));
                    if (!firstAvailable && s.available) firstAvailable = &s;
                }
                if (firstAvailable) {
                    ocrStatus_->setText(QStringLiteral("当前优先使用：%1 · 按 %2 顺序自动回退")
                                            .arg(OcrService::engineName(firstAvailable->engine),
                                                 chain.join(QStringLiteral(" → "))));
                    setTone(ocrStatus_, QStringLiteral("ok"));
                } else {
                    ocrStatus_->setText(QStringLiteral("暂无可用本地 OCR 引擎，可安装 PP-OCRv6 离线增强模型"));
                    setTone(ocrStatus_, QStringLiteral("error"));
                }
                const bool ppReady = PpOcrEngine::isAnyInstalled();
                jumpToPpOcr->setText(ppReady ? QStringLiteral("管理 PP-OCRv6 模型 →")
                                             : QStringLiteral("可选安装 PP-OCRv6 增强模型 →"));
                jumpToPpOcr->setVisible(PpOcrEngine::isPlatformSupported());
            } else if (currentEngine == OcrEngine::Vision || currentEngine == OcrEngine::Windows) {
                const auto* nativeStatus = findStatus(currentEngine);
                const QString name = OcrService::engineName(currentEngine);
                if (nativeStatus && nativeStatus->available) {
                    ocrStatus_->setText(QStringLiteral("%1 已就绪 · 系统原生离线框架，免下载，支持逐词定位").arg(name));
                    setTone(ocrStatus_, QStringLiteral("ok"));
                } else {
                    const QString reason = nativeStatus && !nativeStatus->reason.isEmpty()
                        ? nativeStatus->reason : QStringLiteral("当前环境不可用");
                    ocrStatus_->setText(QStringLiteral("%1 不可用 · %2").arg(name, reason));
                    setTone(ocrStatus_, QStringLiteral("error"));
                }
                const bool ppReady = PpOcrEngine::isAnyInstalled();
                jumpToPpOcr->setText(ppReady ? QStringLiteral("管理 PP-OCRv6 模型 →")
                                             : QStringLiteral("管理 PP-OCRv6 增强模型 →"));
                jumpToPpOcr->setVisible(PpOcrEngine::isPlatformSupported());
            } else {
                const auto* tessStatus = findStatus(OcrEngine::Tesseract);
                if (tessStatus && tessStatus->available) {
                    const auto langs = ModelManager::installedTesseractLanguages();
                    const QString langInfo = langs.isEmpty()
                        ? QStringLiteral("使用系统语言包")
                        : QStringLiteral("已检测到 %1 个本地语言包").arg(langs.size());
                    ocrStatus_->setText(QStringLiteral("Tesseract 已就绪 · %1（仅支持文本重排模式）").arg(langInfo));
                    setTone(ocrStatus_, QStringLiteral("ok"));
                } else {
                    const QString reason = tessStatus && !tessStatus->reason.isEmpty()
                        ? tessStatus->reason : QStringLiteral("未检测到 Tesseract");
                    ocrStatus_->setText(QStringLiteral("Tesseract 不可用 · %1（仅支持文本重排）").arg(reason));
                    setTone(ocrStatus_, QStringLiteral("error"));
                }
                jumpToPpOcr->setVisible(false);
            }
        }

        const auto variant = PpOcrEngine::clampVariant(ppVariant->currentData().toInt());
        const auto& info = PpOcrEngine::variants().at(int(variant));
        const bool supported = PpOcrEngine::isPlatformSupported();
        const bool installed = PpOcrEngine::isInstalled(variant);
        const bool busy = *ppBusy;

        ppVariant->setEnabled(!busy);
        ppProgressRow->setVisible(busy);
        if (!supported) {
            ppStatus->setText(QStringLiteral("当前架构暂不支持"));
            setTone(ppStatus, QStringLiteral("error"));
            ppAction->setText(QStringLiteral("不可用"));
            ppAction->setProperty("buttonVariant", QStringLiteral("outline"));
            ppAction->setEnabled(false);
        } else if (busy) {
            ppStatus->setText(QStringLiteral("正在下载…"));
            setTone(ppStatus, {});
            ppAction->setText(QStringLiteral("取消"));
            ppAction->setProperty("buttonVariant", QStringLiteral("outline"));
            ppAction->setEnabled(true);
        } else if (installed) {
            ppStatus->setText(QStringLiteral("已安装 · %1").arg(info.sizeHint));
            setTone(ppStatus, QStringLiteral("ok"));
            ppAction->setText(QStringLiteral("卸载"));
            ppAction->setProperty("buttonVariant", QStringLiteral("outline"));
            ppAction->setEnabled(true);
        } else {
            ppStatus->setText(QStringLiteral("未下载 · 需下载后生效"));
            setTone(ppStatus, QStringLiteral("error"));
            ppAction->setText(QStringLiteral("下载"));
            ppAction->setProperty("buttonVariant", QStringLiteral("primary"));
            ppAction->setEnabled(true);
        }
        ppAction->style()->unpolish(ppAction);
        ppAction->style()->polish(ppAction);

        const QString variantDesc = variant == PpOcrVariant::Small
            ? QStringLiteral("精度更高，支持更多语言与复杂排版")
            : QStringLiteral("速度最快，适合日常中英文快速识别");
        const QString readyHint = installed
            ? QStringLiteral("已就绪，截图按 W 即可直接使用。")
            : QStringLiteral("下载完成后将直接生效，无需再次切换。");
        ppDesc->setText(QStringLiteral("PP-OCRv6 本地离线增强模型：%1。%2").arg(variantDesc, readyHint));
    };

    connect(&ocrEngines_, &QFutureWatcher<QList<OcrEngineStatus>>::finished, this, [this, engineStatuses, refreshOcrContext] {
        *engineStatuses = ocrEngines_.result();
        const QSignalBlocker guard(ocrEngine_);
        ocrEngine_->clear();

        QString autoLabel = OcrService::engineName(OcrEngine::Automatic);
        for (const auto& status : *engineStatuses) {
            if (status.available) {
                autoLabel = QStringLiteral("自动（优先 %1）").arg(OcrService::engineName(status.engine));
                break;
            }
        }
        ocrEngine_->addItem(autoLabel, int(OcrEngine::Automatic));

        for (const auto& status : *engineStatuses) {
            const auto name = OcrService::engineName(status.engine);
            QString itemLabel = name;
            if (status.engine == OcrEngine::Vision || status.engine == OcrEngine::Windows) {
                itemLabel = status.available
                    ? QStringLiteral("%1 · 系统自带").arg(name)
                    : QStringLiteral("%1 · 不可用").arg(name);
            } else if (status.engine == OcrEngine::PpOcr) {
                itemLabel = status.available
                    ? QStringLiteral("%1 · 已安装").arg(name)
                    : QStringLiteral("%1 · 未下载").arg(name);
            } else if (status.engine == OcrEngine::Tesseract) {
                itemLabel = status.available
                    ? QStringLiteral("%1 · 可用").arg(name)
                    : QStringLiteral("%1 · 未安装").arg(name);
            }
            ocrEngine_->addItem(itemLabel, int(status.engine));
        }
        const int preference = int(preferences_.ocrEngine);
        if (ocrEngine_->findData(preference) < 0) {
            ocrEngine_->addItem(OcrService::engineName(preferences_.ocrEngine), preference);
        }
        ocrEngine_->setCurrentIndex(ocrEngine_->findData(preference));
        ocrEngine_->setEnabled(true);
        refreshOcrContext();
    });

    connect(ocrEngine_, &QComboBox::currentIndexChanged, this, [this, refreshOcrContext] {
        auto next = preferences_;
        next.ocrEngine = OcrEngine(ocrEngine_->currentData().toInt());
        apply(next);
        refreshOcrContext();
    });
    refreshPreferences_.append([this, refreshOcrContext] {
        const QSignalBlocker ocrEngineGuard(ocrEngine_);
        ocrEngine_->setCurrentIndex(ocrEngine_->findData(int(preferences_.ocrEngine)));
        refreshOcrContext();
    });

    connect(jumpToPpOcr, &QPushButton::clicked, this, [this] {
        const int idx = ocrEngine_->findData(int(OcrEngine::PpOcr));
        if (idx >= 0) ocrEngine_->setCurrentIndex(idx);
    });

    refreshPreferences_.append([this, ppVariant, refreshOcrContext] {
        const QSignalBlocker guard(ppVariant);
        ppVariant->setCurrentIndex(qMax(0, ppVariant->findData(preferences_.ppOcrVariant)));
        refreshOcrContext();
    });
    connect(ppVariant, &QComboBox::currentIndexChanged, this, [this, ppVariant, ppError, refreshOcrContext] {
        ppError->clear();
        ppError->hide();
        auto next = preferences_;
        next.ppOcrVariant = ppVariant->currentData().toInt();
        apply(next);
        refreshOcrContext();
    });
    connect(ppAction, &QPushButton::clicked, this, [this, ppVariant, ppBar, ppStage, ppError, ppBusy, refreshOcrContext, setTone] {
        if (*ppBusy) {
            if (ppOcrCancel_) ppOcrCancel_->store(true);
            return;
        }
        ppError->clear();
        ppError->hide();
        const auto variant = PpOcrEngine::clampVariant(ppVariant->currentData().toInt());
        if (PpOcrEngine::isInstalled(variant)) {
            const bool removed = PpOcrEngine::uninstall(variant);
            refreshOcrContext();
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
        ppBar->setRange(0, 0);
        ppStage->setText(QStringLiteral("正在准备下载 PP-OCRv6…"));
        refreshOcrContext();

        ppOcrWatcher_.disconnect(this);
        connect(&ppOcrWatcher_, &QFutureWatcher<std::pair<bool, QString>>::finished, this,
            [this, variant, ppBar, ppError, ppBusy, refreshOcrContext, setTone] {
                const auto [ok, error] = ppOcrWatcher_.result();
                *ppBusy = false;
                ppBar->setRange(0, 100);
                ppBar->setValue(ok ? 100 : 0);
                refreshOcrContext();
                refreshOcrEngines();
                if (ok) {
                    ppError->clear();
                    ppError->hide();
                    showMessage(QStringLiteral("PP-OCRv6（%1）已安装，可直接使用。")
                                    .arg(PpOcrEngine::variantLabel(variant)));
                } else if (!error.isEmpty()) {
                    setTone(ppError, QStringLiteral("error"));
                    ppError->setText(error);
                    ppError->show();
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
    refreshOfflineModelCards_ = [prevRefresh, refreshOcrContext] {
        if (prevRefresh) prevRefresh();
        refreshOcrContext();
    };
    refreshOcrContext();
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

void SettingsWindow::refreshOcrEngines()
{
    if (!ocrEngine_ || !ocrStatus_ || ocrEngines_.isRunning()) return;
    ocrStatus_->setText(QStringLiteral("正在检测…"));
    ocrEngines_.setFuture(QtConcurrent::run([] { return OcrService(nativeOcrBackend()).engines(); }));
}
