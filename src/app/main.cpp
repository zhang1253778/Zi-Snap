#include "application.h"
#include "config/app_logger.h"
#include "config/perf_trace.h"
#include "config/single_instance_guard.h"
#include "text/offline_model_downloader.h"
#include "theme/brand_icons.h"

#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QPluginLoader>
#include <QSettings>
#include <QTimer>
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
    const std::uint64_t mainStartNs = PerfTrace::enabled() ? PerfTrace::monotonicNs() : 0;
    configureBundlePluginPath();
    configurePlatformApplication();
    if (argc == 2 && std::string_view(argv[1]) == "--check-runtime") return checkRuntime(argc, argv);

    const QString testDataDir = qEnvironmentVariable("ZISNAP_TEST_DATA_DIR").trimmed();
    if (!testDataDir.isEmpty()) {
        QDir().mkpath(testDataDir + QStringLiteral("/settings"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, testDataDir + QStringLiteral("/settings"));
    }

    QApplication app(argc, argv);
    if (PerfTrace::enabled()) {
        PerfTrace::record("startup.qapp_us", 0, static_cast<std::int64_t>((PerfTrace::monotonicNs() - mainStartNs) / 1000ULL));
    }
    {
        PerfTrace::Scope scope("startup.proxy_us");
        OfflineModelDownloader::configureSystemNetworkProxy();
    }
    app.setOrganizationName(QStringLiteral("Zi-Snap"));
    app.setOrganizationDomain(QStringLiteral("zhang1253778.github.io"));
    app.setApplicationName(QStringLiteral("ZiSnap"));
    app.setApplicationVersion(QStringLiteral(ZISNAP_VERSION));
#ifndef Q_OS_MACOS
    {
        PerfTrace::Scope scope("startup.app_icon_us");
        app.setWindowIcon(BrandIcons::appIcon());
    }
#endif
    {
        PerfTrace::Scope scope("startup.logger_us");
        AppLogger::install(testDataDir.isEmpty() ? QString{} : testDataDir + QStringLiteral("/logs"));
    }
    qCInfo(logApp) << "Zi-Snap starting version" << ZISNAP_VERSION;

    const QString lockDir = testDataDir.isEmpty() ? QString{} : testDataDir + QStringLiteral("/lock");
    SingleInstanceGuard instanceGuard(QStringLiteral("io.github.zhang1253778.zisnap"), lockDir);
    if (!instanceGuard.tryAcquire()) {
        qCInfo(logApp) << "Secondary instance forwarded activation to primary and exiting";
        AppLogger::uninstall();
        return EXIT_SUCCESS;
    }

    ZiSnapApplication controller(app);
    if (PerfTrace::enabled()) {
        PerfTrace::record("startup.controller_ready_us", 0,
                          static_cast<std::int64_t>((PerfTrace::monotonicNs() - mainStartNs) / 1000ULL));
        QTimer::singleShot(0, &app, [mainStartNs] {
            PerfTrace::record("startup.event_loop_ready_us", 0,
                              static_cast<std::int64_t>((PerfTrace::monotonicNs() - mainStartNs) / 1000ULL));
        });
    }
    const bool perfCommandsAllowed = PerfTrace::enabled() && !testDataDir.isEmpty();
    QObject::connect(&instanceGuard, &SingleInstanceGuard::activationRequested, &controller,
                     [&controller, perfCommandsAllowed](const QByteArray& payload) {
                         if (perfCommandsAllowed && payload.startsWith("perf:")) {
                             controller.handlePerfCommand(payload);
                             return;
                         }
                         controller.handleExternalActivation();
                     });
    return app.exec();
}
