#include "settings/settings_page_helpers.h"

#include "config/app_logger.h"
#include "text/update_checker.h"
#include "theme/brand_icons.h"
#include "theme/snowair_icons.h"
#include "theme/theme_manager.h"

#include <QApplication>
#include <QDateTime>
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

void SettingsWindow::buildAbout()
{
    auto* wrapper = new QWidget;
    pages_->addWidget(wrapper);
    auto* page = new QVBoxLayout(wrapper);
    page->setContentsMargins(contentInset, contentInset, contentInset, contentInset);
    page->setSpacing(0);

    page->addSpacing(12);
    page->addStretch(2);

    auto* logo = new QLabel;
    logo->setObjectName(QStringLiteral("brandMark"));
    logo->setFixedHeight(76);
    logo->setAlignment(Qt::AlignCenter);
    const auto refreshAboutLogo = [this, logo] {
        logo->setPixmap(BrandIcons::appPixmap(72, snowAirIconDprForWindow(devicePixelRatioF())));
    };
    refreshVisualIcons_.append(refreshAboutLogo);
    refreshAboutLogo();
    page->addWidget(logo);

    page->addSpacing(10);
    auto* title = label(QStringLiteral("Zi-Snap"), "aboutBrandTitle");
    title->setAlignment(Qt::AlignCenter);
    page->addWidget(title);

    page->addSpacing(12);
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
#elif defined(Q_OS_WIN)
    addBadge(QStringLiteral("Windows · Qt %1").arg(QString::fromLatin1(qVersion())), "aboutPlatformBadge");
#elif defined(Q_OS_LINUX)
    addBadge(QStringLiteral("Linux · Qt %1").arg(QString::fromLatin1(qVersion())), "aboutPlatformBadge");
#else
    addBadge(QStringLiteral("Desktop · Qt %1").arg(QString::fromLatin1(qVersion())), "aboutPlatformBadge");
#endif
    badges->addStretch();
    page->addLayout(badges);

    page->addSpacing(14);
    auto* slogan = new QLabel(QStringLiteral("轻巧、顺手的跨平台截图 · 标注 · 贴图 · 录屏工具"));
    slogan->setAlignment(Qt::AlignCenter);
    page->addWidget(slogan);

    page->addSpacing(28);

    auto* actions = new QHBoxLayout;
    actions->setSpacing(10);
    actions->addStretch();
    auto* checkUpdate = new QPushButton(QStringLiteral("检查更新"));
    checkUpdate->setObjectName(QStringLiteral("aboutCheckUpdate"));
    checkUpdate->setProperty("buttonVariant", QStringLiteral("primary"));
    checkUpdate->setFixedHeight(36);
    checkUpdate->setIconSize(QSize(15, 15));

    auto* downloadUpdate = new QPushButton(QStringLiteral("前往下载"));
    downloadUpdate->setObjectName(QStringLiteral("aboutDownloadUpdate"));
    downloadUpdate->setProperty("buttonVariant", QStringLiteral("outline"));
    downloadUpdate->setFixedHeight(36);
    downloadUpdate->setIconSize(QSize(15, 15));
    themes_.bindIcon(downloadUpdate, SnowAirIcon::Download, 15, ThemeManager::IconRole::Primary);
    downloadUpdate->hide();
    auto downloadUrl = std::make_shared<QUrl>(UpdateChecker::releasesPageUrl());
    connect(downloadUpdate, &QPushButton::clicked, this, [downloadUrl] {
        const QUrl target = UpdateChecker::isSafeReleaseUrl(*downloadUrl)
            ? *downloadUrl : UpdateChecker::releasesPageUrl();
        QDesktopServices::openUrl(target);
    });

    if (!updateChecker_) updateChecker_ = new UpdateChecker(this);
    auto* spinTimer = new QTimer(this);
    spinTimer->setInterval(100);
    auto spinStep = std::make_shared<int>(0);
    const auto refreshCheckUpdateIcon = [this, checkUpdate, spinTimer, spinStep] {
        const wchar_t glyph = spinTimer->isActive()
            ? SnowAirIcon::LoadingFrames[*spinStep]
            : SnowAirIcon::Refresh;
        const QColor color = checkUpdate->isEnabled()
            ? themes_.tokens().primaryForeground
            : themes_.tokens().secondary;
        checkUpdate->setIcon(snowAirIcon(glyph, 15, color));
    };
    connect(&themes_, &ThemeManager::themeChanged, checkUpdate, refreshCheckUpdateIcon);
    connect(spinTimer, &QTimer::timeout, checkUpdate, [spinStep, refreshCheckUpdateIcon] {
        *spinStep = (*spinStep + 1) % int(SnowAirIcon::LoadingFrames.size());
        refreshCheckUpdateIcon();
    });
    refreshCheckUpdateIcon();

    auto* status = label(QStringLiteral("当前版本 v%1").arg(QApplication::applicationVersion()), "secondary");
    status->setObjectName(QStringLiteral("aboutUpdateStatus"));
    status->setAlignment(Qt::AlignCenter);
    status->setWordWrap(true);

    connect(checkUpdate, &QPushButton::clicked, this, [this, checkUpdate, downloadUpdate, status, spinTimer, spinStep, downloadUrl, refreshCheckUpdateIcon] {
        checkUpdate->setEnabled(false);
        downloadUpdate->hide();
        *spinStep = 0;
        status->setText(QStringLiteral("正在检查更新…"));
        spinTimer->start();
        refreshCheckUpdateIcon();
        QPointer<QPushButton> checkGuard(checkUpdate);
        QPointer<QPushButton> downloadGuard(downloadUpdate);
        QPointer<QLabel> statusGuard(status);
        QPointer<QTimer> timerGuard(spinTimer);
        updateChecker_->checkLatest(QApplication::applicationVersion(),
            [checkGuard, downloadGuard, statusGuard, timerGuard, downloadUrl, refreshCheckUpdateIcon](UpdateChecker::ReleaseInfo info) {
                if (timerGuard) timerGuard->stop();
                if (checkGuard) {
                    checkGuard->setEnabled(true);
                    if (timerGuard) refreshCheckUpdateIcon();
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
                const QUrl parsed(info.url);
                *downloadUrl = UpdateChecker::isSafeReleaseUrl(parsed) ? parsed : UpdateChecker::releasesPageUrl();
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

    page->addSpacing(12);
    page->addWidget(status);
    page->addSpacing(16);
    page->addStretch(3);

    auto* divider = new QFrame;
    divider->setObjectName(QStringLiteral("settingsDivider"));
    divider->setFixedHeight(1);
    page->addWidget(divider);
    page->addSpacing(12);

    auto* footer = new QHBoxLayout;
    footer->setSpacing(8);
    auto* openDataDir = new QPushButton(QStringLiteral("打开数据目录"));
    openDataDir->setObjectName(QStringLiteral("aboutOpenConfigDir"));
    openDataDir->setToolTip(QStringLiteral("打开本地数据目录（包含运行日志与剪贴板历史）"));
    openDataDir->setProperty("buttonVariant", QStringLiteral("ghost"));
    openDataDir->setIconSize(QSize(14, 14));
    themes_.bindIcon(openDataDir, SnowAirIcon::Folder, 14, ThemeManager::IconRole::Secondary);
    connect(openDataDir, &QPushButton::clicked, this, [] {
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        QDir().mkpath(dir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    footer->addWidget(openDataDir);

    auto* exportDiag = new QPushButton(QStringLiteral("导出诊断报告"));
    exportDiag->setObjectName(QStringLiteral("aboutExportDiagnostics"));
    exportDiag->setProperty("buttonVariant", QStringLiteral("ghost"));
    exportDiag->setIconSize(QSize(14, 14));
    themes_.bindIcon(exportDiag, SnowAirIcon::Save, 14, ThemeManager::IconRole::Secondary);
    connect(exportDiag, &QPushButton::clicked, this, [this] {
        const QString defaultName = QStringLiteral("ZiSnap-diagnostics-%1.txt")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")));
        const QString defaultPath = QDir(QStandardPaths::writableLocation(QStandardPaths::DesktopLocation))
            .filePath(defaultName);
        const QString target = QFileDialog::getSaveFileName(
            this, QStringLiteral("导出诊断报告"), defaultPath, QStringLiteral("文本文件 (*.txt)"));
        if (target.isEmpty()) return;
        QString error;
        if (AppLogger::exportDiagnostics(target, &error)) {
            showMessage(QStringLiteral("诊断报告已导出至：%1").arg(QDir::toNativeSeparators(target)));
        } else {
            showMessage(error.isEmpty() ? QStringLiteral("导出诊断报告失败。") : error);
        }
    });
    footer->addWidget(exportDiag);

    auto* origRepo = new QPushButton(QStringLiteral("SnowAir 原项目"));
    origRepo->setObjectName(QStringLiteral("aboutUpstreamRepo"));
    origRepo->setProperty("buttonVariant", QStringLiteral("ghost"));
    origRepo->setIconSize(QSize(14, 14));
    themes_.bindIcon(origRepo, SnowAirIcon::ClipLink, 14, ThemeManager::IconRole::Secondary);
    connect(origRepo, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/CM-idea/SnowAir")));
    });
    footer->addWidget(origRepo);
    footer->addStretch();

    auto* credits = label(QStringLiteral("基于 SnowAir 设计语言 · Apache 2.0"), "version");
    footer->addWidget(credits);
    page->addLayout(footer);
}
