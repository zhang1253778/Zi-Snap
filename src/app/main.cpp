#include "application.h"
#include "config/app_logger.h"
#include "config/single_instance_guard.h"
#include "text/offline_model_downloader.h"
#include "theme/brand_icons.h"

#include <QApplication>
#include <QBuffer>
#include <QFile>
#include <QPluginLoader>
#include <cstdlib>
#include <string_view>

namespace {

int checkRuntime(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    if (const auto platformPlugin = deployedPlatformPlugin(); !platformPlugin.isEmpty()) {
        QPluginLoader platform;
        for (const auto& path : QCoreApplication::libraryPaths()) {
            const auto file = QDir(path).filePath(platformPlugin);
            if (!QFile::exists(file)) continue;
            platform.setFileName(file);
            if (platform.load()) break;
        }
        if (!platform.isLoaded()) {
            qCritical("Could not load the Qt platform plugin: %s", qPrintable(platform.errorString()));
            return EXIT_FAILURE;
        }
    }
    QImage sample(16, 16, QImage::Format_RGB32);
    sample.fill(Qt::white);
    QBuffer encoded;
    if (!encoded.open(QIODevice::WriteOnly) || !sample.save(&encoded, "JPEG")
        || QImage::fromData(encoded.data(), "JPEG").size() != sample.size()) {
        qCritical("The deployed JPEG image plugin could not encode and decode an image.");
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

} // namespace

int main(int argc, char* argv[])
{
    configureBundlePluginPath();
    configurePlatformApplication();
    if (argc == 2 && std::string_view(argv[1]) == "--check-runtime") return checkRuntime(argc, argv);

    QApplication app(argc, argv);
    OfflineModelDownloader::configureSystemNetworkProxy();
    app.setOrganizationName(QStringLiteral("Zi-Snap"));
    app.setOrganizationDomain(QStringLiteral("zhang1253778.github.io"));
    app.setApplicationName(QStringLiteral("ZiSnap"));
    app.setApplicationVersion(QStringLiteral(ZISNAP_VERSION));
    app.setWindowIcon(BrandIcons::appIcon());
    AppLogger::install();
    qCInfo(logApp) << "Zi-Snap starting version" << ZISNAP_VERSION;

    SingleInstanceGuard instanceGuard(QStringLiteral("io.github.zhang1253778.zisnap"));
    if (!instanceGuard.tryAcquire()) {
        qCInfo(logApp) << "Secondary instance forwarded activation to primary and exiting";
        AppLogger::uninstall();
        return EXIT_SUCCESS;
    }

    ZiSnapApplication controller(app);
    QObject::connect(&instanceGuard, &SingleInstanceGuard::activationRequested, &controller,
                     [&controller](const QByteArray&) { controller.handleExternalActivation(); });
    return app.exec();
}
