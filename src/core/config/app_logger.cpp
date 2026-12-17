#include "app_logger.h"
#include "capture_preferences.h"
#include "text/model_manager.h"
#include "text/offline_translation.h"
#include "text/ppocr_engine.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTextStream>
#include <QThread>

#include <cstdio>
#include <mutex>

Q_LOGGING_CATEGORY(logApp, "zisnap.app")
Q_LOGGING_CATEGORY(logCapture, "zisnap.capture")
Q_LOGGING_CATEGORY(logMedia, "zisnap.media")
Q_LOGGING_CATEGORY(logText, "zisnap.text")
Q_LOGGING_CATEGORY(logConfig, "zisnap.config")
Q_LOGGING_CATEGORY(logPlatform, "zisnap.platform")

namespace AppLogger {

namespace {

struct LoggerState
{
    std::mutex mutex;
    bool installed = false;
    QtMessageHandler previousHandler = nullptr;
    QString dir;
    QString filePath;
    qint64 maxBytes = 2LL * 1024 * 1024;
    int maxBackups = 3;
};

LoggerState& state()
{
    static LoggerState s;
    return s;
}

const char* levelName(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg: return "DEBUG";
    case QtInfoMsg: return "INFO";
    case QtWarningMsg: return "WARN";
    case QtCriticalMsg: return "ERROR";
    case QtFatalMsg: return "FATAL";
    }
    return "INFO";
}

void rotateLocked(const LoggerState& s)
{
    if (s.filePath.isEmpty() || s.maxBytes <= 0) return;
    const QFileInfo info(s.filePath);
    if (!info.exists() || info.size() < s.maxBytes) return;

    if (s.maxBackups <= 0) {
        QFile::remove(s.filePath);
        return;
    }
    const QString oldest = QStringLiteral("%1.%2").arg(s.filePath).arg(s.maxBackups);
    QFile::remove(oldest);
    for (int i = s.maxBackups - 1; i >= 1; --i) {
        const QString src = QStringLiteral("%1.%2").arg(s.filePath).arg(i);
        const QString dst = QStringLiteral("%1.%2").arg(s.filePath).arg(i + 1);
        if (QFile::exists(src)) QFile::rename(src, dst);
    }
    QFile::rename(s.filePath, QStringLiteral("%1.1").arg(s.filePath));
}

void messageHandler(QtMsgType type, const QMessageLogContext& context, const QString& msg)
{
    const QString clean = sanitizeMessage(msg);
    const QString timestamp = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    const QString category = (context.category && context.category[0] != '\0')
        ? QString::fromLatin1(context.category)
        : QStringLiteral("default");
    const QByteArray line = QStringLiteral("[%1] [%2] [%3] %4\n")
                                .arg(timestamp, QString::fromLatin1(levelName(type)), category, clean)
                                .toUtf8();

    bool mirrorStderr = (type >= QtWarningMsg) || !qEnvironmentVariableIsEmpty("ZISNAP_LOG_STDERR");
    {
        auto& s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.installed && !s.filePath.isEmpty()) {
            QDir().mkpath(s.dir);
            rotateLocked(s);
            QFile file(s.filePath);
            if (file.open(QIODevice::WriteOnly | QIODevice::Append)) {
                file.write(line);
                file.flush();
            }
        }
    }
    if (mirrorStderr) {
        std::fwrite(line.constData(), 1, size_t(line.size()), stderr);
        std::fflush(stderr);
    }
    if (type == QtFatalMsg) {
        std::abort();
    }
}

} // namespace

QString defaultLogDirectory()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    return QDir(base).filePath(QStringLiteral("logs"));
}

void install(const QString& logDirectory, qint64 maxFileBytes, int maxBackups)
{
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    const QString targetDir = QDir::cleanPath(logDirectory.trimmed().isEmpty() ? defaultLogDirectory() : logDirectory.trimmed());
    QDir().mkpath(targetDir);
#ifndef Q_OS_WIN
    QFile::setPermissions(targetDir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
#endif
    s.dir = targetDir;
    s.filePath = QDir(targetDir).filePath(QStringLiteral("zisnap.log"));
    s.maxBytes = qMax<qint64>(1024, maxFileBytes);
    s.maxBackups = qMax(0, maxBackups);
    if (!s.installed) {
        s.previousHandler = qInstallMessageHandler(messageHandler);
        s.installed = true;
    }
}

void uninstall()
{
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.installed) return;
    qInstallMessageHandler(s.previousHandler);
    s.previousHandler = nullptr;
    s.installed = false;
}

bool isInstalled()
{
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    return s.installed;
}

QString logDirectory()
{
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    return s.dir.isEmpty() ? defaultLogDirectory() : s.dir;
}

QString currentLogPath()
{
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    return s.filePath.isEmpty() ? QDir(defaultLogDirectory()).filePath(QStringLiteral("zisnap.log")) : s.filePath;
}

QString sanitizeMessage(const QString& message)
{
    static const QRegularExpression bearerPattern(
        QStringLiteral("(Bearer\\s+)[A-Za-z0-9._~+/=-]{8,}"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression keyParamPattern(
        QStringLiteral("((?:api[_-]?key|token|secret|authorization)[=:\\s\"']+)[^\\s\"'&,;]{6,}"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression openAiKeyPattern(QStringLiteral("\\bsk-[A-Za-z0-9_-]{12,}\\b"));

    QString out = message;
    out.replace(bearerPattern, QStringLiteral("\\1[REDACTED]"));
    out.replace(keyParamPattern, QStringLiteral("\\1[REDACTED]"));
    out.replace(openAiKeyPattern, QStringLiteral("[REDACTED_KEY]"));
    return out;
}

QString recentLogExcerpt(int maxBytes)
{
    if (maxBytes <= 0) return {};
    const QString path = currentLogPath();
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const qint64 size = file.size();
    if (size > maxBytes) file.seek(size - maxBytes);
    return QString::fromUtf8(file.readAll());
}

bool exportDiagnostics(const QString& targetPath, QString* error)
{
    const QFileInfo info(targetPath);
    if (targetPath.trimmed().isEmpty() || !QDir().mkpath(info.absolutePath())) {
        if (error) *error = QStringLiteral("无法创建诊断报告目标目录。");
        return false;
    }

    const auto prefs = CapturePreferences::current();
    QString report;
    QTextStream out(&report);
    out << "=== Zi-Snap Diagnostics Report ===\n";
    out << "Generated (UTC): " << QDateTime::currentDateTimeUtc().toString(Qt::ISODate) << "\n";
    out << "App Version: " << QCoreApplication::applicationVersion() << "\n";
    out << "Qt Version: " << qVersion() << "\n";
    out << "OS: " << QSysInfo::prettyProductName() << " (" << QSysInfo::kernelType() << " "
        << QSysInfo::kernelVersion() << ", " << QSysInfo::currentCpuArchitecture() << ")\n";
    out << "Model Directory: " << ModelManager::directory() << "\n";
    out << "Log File: " << currentLogPath() << "\n";
    out << "PP-OCRv6 Installed: tiny=" << (PpOcrEngine::isInstalled(PpOcrVariant::Tiny) ? "yes" : "no")
        << ", small=" << (PpOcrEngine::isInstalled(PpOcrVariant::Small) ? "yes" : "no")
        << ", runtime=" << (PpOcrEngine::isRuntimeInstalled() ? "yes" : "no") << "\n";
    out << "Offline Translation Packs: " << OfflineTranslation::installedPacks().join(QStringLiteral(", ")) << "\n";
    out << "Tesseract Languages: " << ModelManager::installedTesseractLanguages().join(QStringLiteral(", ")) << "\n";
    out << "Preferences Summary: ocrEngine=" << int(prefs.ocrEngine)
        << ", recordFps=" << prefs.recordFramesPerSecond
        << ", clipboardHistory=" << (prefs.clipboardHistoryEnabled ? "on" : "off")
        << ", exportShadow=" << (prefs.screenshotExportShadow ? "on" : "off") << "\n";
    out << "\n=== Recent Logs ===\n";
    const QString excerpt = recentLogExcerpt(128 * 1024);
    out << (excerpt.isEmpty() ? QStringLiteral("(no log entries recorded yet)\n") : excerpt);

    QSaveFile save(targetPath);
    if (!save.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = QStringLiteral("无法写入诊断报告：%1").arg(save.errorString());
        return false;
    }
    const QByteArray bytes = report.toUtf8();
    if (save.write(bytes) != bytes.size() || !save.commit()) {
        save.cancelWriting();
        if (error) *error = QStringLiteral("保存诊断报告失败：%1").arg(save.errorString());
        return false;
    }
    return true;
}

} // namespace AppLogger
