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
    if (ocrEngines_.isRunning()) return;
    ocrStatus_->setText(QStringLiteral("正在检测…"));
    ocrEngines_.setFuture(QtConcurrent::run([] { return OcrService(nativeOcrBackend()).engines(); }));
}
