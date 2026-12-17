#pragma once

#include <QLoggingCategory>
#include <QString>

Q_DECLARE_LOGGING_CATEGORY(logApp)
Q_DECLARE_LOGGING_CATEGORY(logCapture)
Q_DECLARE_LOGGING_CATEGORY(logMedia)
Q_DECLARE_LOGGING_CATEGORY(logText)
Q_DECLARE_LOGGING_CATEGORY(logConfig)
Q_DECLARE_LOGGING_CATEGORY(logPlatform)

namespace AppLogger {

void install(const QString& logDirectory = {}, qint64 maxFileBytes = 2LL * 1024 * 1024, int maxBackups = 3);
void uninstall();
bool isInstalled();

QString defaultLogDirectory();
QString logDirectory();
QString currentLogPath();
QString sanitizeMessage(const QString& message);
QString recentLogExcerpt(int maxBytes = 128 * 1024);
bool exportDiagnostics(const QString& targetPath, QString* error = nullptr);

} // namespace AppLogger
