#include "capture_history.h"

#include "capture_preferences.h"
#include "history_tags.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QMutex>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>

namespace {

constexpr qsizetype historyLimit = 100;
QMutex historyMutex;

QString pathIdentity(const QString& path)
{
    return normalizedPathIdentity(path, true);
}

QString tagsKey(const QString& path)
{
    const auto hash = QCryptographicHash::hash(pathIdentity(path).toUtf8(), QCryptographicHash::Sha256);
    return QStringLiteral("history/tags/") + QString::fromLatin1(hash.toHex());
}

QString filesGroup(CaptureOutputKind kind)
{
    return kind == CaptureOutputKind::Screenshot ? QStringLiteral("history/files") : QStringLiteral("history/recordings");
}

QString lastDirectoryKey(CaptureOutputKind kind)
{
    return kind == CaptureOutputKind::Screenshot ? QStringLiteral("history/lastDirectory") : QStringLiteral("history/lastRecordingDirectory");
}

void removeIndexedCapture(QSettings& entries, const QString& key)
{
    const auto path = entries.value(key).toMap().value(QStringLiteral("path")).toString();
    entries.remove(key);
    const auto group = entries.group();
    entries.endGroup();
    entries.remove(tagsKey(path));
    entries.beginGroup(group);
}

void removeExpired(QSettings& entries, int retentionDays)
{
    if (retentionDays < 0) return;
    const auto cutoff = QDateTime::currentDateTimeUtc().addSecs(-qint64(retentionDays) * 86400);
    for (const auto& key : entries.childKeys()) {
        const auto savedAt = entries.value(key).toMap().value(QStringLiteral("savedAt")).toDateTime();
        if (savedAt.isValid() && savedAt < cutoff) removeIndexedCapture(entries, key);
    }
}

} // namespace

QList<SavedCapture> savedCaptures(const CaptureHistoryFilter& filter, CaptureOutputKind kind)
{
    const QMutexLocker lock(&historyMutex);
    QSettings settings;
    settings.beginGroup(filesGroup(kind));
    removeExpired(settings, CapturePreferences::currentOutput(kind).retentionDays);
    const QSettings tags;
    QList<SavedCapture> records;
    for (const auto& key : settings.childKeys()) {
        const auto entry = settings.value(key).toMap();
        const auto path = entry.value(QStringLiteral("path")).toString();
        if (!path.isEmpty()) {
            records.append({path, entry.value(QStringLiteral("size")).toSize(),
                            entry.value(QStringLiteral("savedAt")).toDateTime(), kind, tags.value(tagsKey(path)).toStringList()});
        }
    }
    std::sort(records.begin(), records.end(), [](const SavedCapture& first, const SavedCapture& second) {
        return first.savedAt > second.savedAt;
    });
    if (records.size() > historyLimit) records.resize(historyLimit);
    records.removeIf([&](const SavedCapture& record) { return !filter.matches(record); });
    return records;
}

bool CaptureHistoryFilter::matches(const SavedCapture& capture) const
{
    if (!matchesHistoryDateAndTag(capture.savedAt, capture.tags, from, through, tag)) return false;
    const auto term = fileName.trimmed();
    const auto contains = [&](const QString& text) { return text.contains(term, Qt::CaseInsensitive); };
    return contains(QFileInfo(capture.path).fileName()) || std::ranges::any_of(capture.tags, contains);
}

bool setCaptureHistoryTags(const QString& path, const QStringList& tags)
{
    const QMutexLocker lock(&historyMutex);
    QSettings settings;
    const auto key = tagsKey(path);
    const auto normalized = normalizedHistoryTags(tags);
    if (normalized.isEmpty()) settings.remove(key);
    else settings.setValue(key, normalized);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

bool trashCaptureHistoryFile(const QString& path)
{
    return trashCaptureHistoryFiles({path});
}

bool trashCaptureHistoryFiles(const QStringList& paths)
{
    if (paths.isEmpty()) return true;
    bool allRemoved = true;
    QSet<QString> identities;
    for (const auto& path : paths) {
        const QFileInfo info(path);
        if (info.exists() && (!info.isFile() || !QFile::moveToTrash(path))) {
            allRemoved = false;
            continue;
        }
        identities.insert(pathIdentity(path));
    }
    if (identities.isEmpty()) return allRemoved;

    const QMutexLocker lock(&historyMutex);
    QSettings settings;
    for (const auto kind : CaptureOutput::kinds) {
        settings.beginGroup(filesGroup(kind));
        for (const auto& key : settings.childKeys()) {
            if (identities.contains(pathIdentity(settings.value(key).toMap().value(QStringLiteral("path")).toString()))) {
                removeIndexedCapture(settings, key);
            }
        }
        settings.endGroup();
    }
    settings.sync();
    return allRemoved && settings.status() == QSettings::NoError;
}

void recordSavedCapture(const QString& path, QSize size, bool recordHistory, CaptureOutputKind kind)
{
    const QFileInfo info(path);
    const QMutexLocker lock(&historyMutex);
    QSettings settings;
    settings.setValue(lastDirectoryKey(kind), info.absolutePath());
    if (!recordHistory) return;

    settings.beginGroup(filesGroup(kind));
    removeExpired(settings, CapturePreferences::currentOutput(kind).retentionDays);
    const auto absolutePath = info.absoluteFilePath();
    const auto key = QString::fromLatin1(QCryptographicHash::hash(pathIdentity(absolutePath).toUtf8(), QCryptographicHash::Sha256).toHex());
    settings.setValue(key, QVariantMap{{QStringLiteral("path"), absolutePath}, {QStringLiteral("size"), size},
                                      {QStringLiteral("savedAt"), QDateTime::currentDateTimeUtc()}});
    auto keys = settings.childKeys();
    if (keys.size() > historyLimit) {
        std::sort(keys.begin(), keys.end(), [&settings](const QString& first, const QString& second) {
            return settings.value(first).toMap().value(QStringLiteral("savedAt")).toDateTime()
                > settings.value(second).toMap().value(QStringLiteral("savedAt")).toDateTime();
        });
        for (qsizetype i = historyLimit; i < keys.size(); ++i) removeIndexedCapture(settings, keys[i]);
    }
}

void pruneSavedCaptures(CaptureOutputKind kind, int retentionDays)
{
    if (retentionDays < 0) return;
    const QMutexLocker lock(&historyMutex);
    QSettings settings;
    settings.beginGroup(filesGroup(kind));
    removeExpired(settings, retentionDays);
}

QString captureDirectory(CaptureOutputKind kind, const CaptureOutputSettings& output)
{
    if (QDir::isAbsolutePath(output.directory) && QFileInfo(output.directory).isDir()) return output.directory;
    const auto last = QSettings().value(lastDirectoryKey(kind)).toString();
    if (QFileInfo(last).isDir()) return last;
    const auto location = kind == CaptureOutputKind::Screenshot ? QStandardPaths::PicturesLocation : QStandardPaths::MoviesLocation;
    const auto standard = QStandardPaths::writableLocation(location);
    return QFileInfo(standard).isDir() ? standard : QDir::homePath();
}

QString screenshotDirectory()
{
    constexpr auto kind = CaptureOutputKind::Screenshot;
    return captureDirectory(kind, CapturePreferences::currentOutput(kind));
}
