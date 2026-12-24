#include "capture_output.h"

#include "capture_history.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QMutex>
#include <QSet>

namespace {

QMutex outputMutex;
QSet<QString> pendingPaths;

QString expandName(const QString& name, const QDateTime& time)
{
    static const QRegularExpression timeToken(QStringLiteral(R"(\{\{([YMDHms0-9_ ./:-]+)\}\})"));
    qsizetype previous = 0;
    QString expanded;
    const auto stamp = time.toLocalTime();
    auto matches = timeToken.globalMatch(name);
    while (matches.hasNext()) {
        const auto match = matches.next();
        expanded += name.sliced(previous, match.capturedStart() - previous);
        auto token = match.captured(1);
        token.replace(QStringLiteral("YYYY"), stamp.toString(QStringLiteral("yyyy")));
        token.replace(QStringLiteral("MM"), stamp.toString(QStringLiteral("MM")));
        token.replace(QStringLiteral("DD"), stamp.toString(QStringLiteral("dd")));
        token.replace(QStringLiteral("HH"), stamp.toString(QStringLiteral("HH")));
        token.replace(QStringLiteral("mm"), stamp.toString(QStringLiteral("mm")));
        token.replace(QStringLiteral("ss"), stamp.toString(QStringLiteral("ss")));
        expanded += token;
        previous = match.capturedEnd();
    }
    return expanded + name.sliced(previous);
}

}

QString CaptureOutput::defaultNameTemplate(CaptureOutputKind kind)
{
    return kind == CaptureOutputKind::Screenshot ? QStringLiteral("Zi-Snap_{{YYYY-MM-DD_HH-mm-ss}}")
                                                 : QStringLiteral("Zi-Snap_Video_{{YYYY-MM-DD_HH-mm-ss}}");
}

QString CaptureOutput::fileName(CaptureOutputKind kind, const QString& nameTemplate, const QString& suffix, QDateTime time)
{
    static const QRegularExpression forbidden(QStringLiteral(R"([<>:"/\\|?*\x00-\x1F])"));
    static const QRegularExpression reserved(QStringLiteral(R"(^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$))"),
                                             QRegularExpression::CaseInsensitiveOption);
    auto stem = expandName(nameTemplate.trimmed(), time);
    stem.replace(forbidden, QStringLiteral("_"));
    while (stem.endsWith(u'.') || stem.endsWith(u' ')) stem.chop(1);
    const auto extension = suffix.isEmpty() ? QString{} : u'.' + suffix;
    if (!extension.isEmpty() && stem.endsWith(extension, Qt::CaseInsensitive)) stem.chop(extension.size());
    if (stem.trimmed().isEmpty()) stem = expandName(defaultNameTemplate(kind), time);
    if (reserved.match(stem).hasMatch()) stem.prepend(u'_');
    return stem + extension;
}

QString CaptureOutput::suggestedPath(CaptureOutputKind kind, const CaptureOutputSettings& settings, const QString& suffix,
                                    QDateTime time, bool reserve)
{
    const QDir directory(captureDirectory(kind, settings));
    const auto name = fileName(kind, settings.nameTemplate, suffix, time);
    auto path = directory.filePath(name);
    const auto extension = suffix.isEmpty() ? QString{} : u'.' + suffix;
    const auto stem = name.first(name.size() - extension.size());
    const QMutexLocker lock(&outputMutex);
    for (int number = 2; pendingPaths.contains(path) || QFileInfo::exists(path); ++number) {
        path = directory.filePath(stem + u'-' + QString::number(number) + extension);
    }
    if (reserve) pendingPaths.insert(path);
    return path;
}

void CaptureOutput::releasePath(const QString& path)
{
    const QMutexLocker lock(&outputMutex);
    pendingPaths.remove(path);
}
