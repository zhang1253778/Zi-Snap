#include "settings/settings_page_helpers.h"

#include "imaging/image_io.h"
#include "text/model_manager.h"
#include "text/text_tools.h"
#include "text/update_checker.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <memory>

using namespace SettingsUi;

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
