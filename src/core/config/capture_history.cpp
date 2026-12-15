#include "capture_history.h"

#include "capture_preferences.h"
#include "capture/capture_media.h"
#include "history_tags.h"
#include "imaging/image_io.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>

namespace {

constexpr qsizetype historyLimit = 100;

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

void removeExpired(QSettings& entries, int retentionDays)
{
    if (retentionDays < 0) return;
    const auto cutoff = QDateTime::currentDateTimeUtc().addSecs(-qint64(retentionDays) * 86400);
    for (const auto& key : entries.childKeys()) {
        const auto savedAt = entries.value(key).toMap().value(QStringLiteral("savedAt")).toDateTime();
        if (savedAt.isValid() && savedAt < cutoff) entries.remove(key);
    }
}

} // namespace

QList<SavedCapture> savedCaptures(const CaptureHistoryFilter& filter, CaptureOutputKind kind)
{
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

QStringList configuredCaptureDirectories()
{
    QStringList directories;
    for (const auto kind : CaptureOutput::kinds) {
        const auto directory = CapturePreferences::currentOutput(kind).directory;
        if (QDir::isAbsolutePath(directory) && QFileInfo(directory).isDir()) directories.append(QDir::cleanPath(directory));
    }
    directories.removeDuplicates();
    return directories;
}

QList<SavedCapture> otherCaptures()
{
    QSet<QString> seen;
    const QSettings tags;
    for (const auto kind : CaptureOutput::kinds) {
        QSettings index;
        index.beginGroup(filesGroup(kind));
        for (const auto& key : index.childKeys()) {
            seen.insert(pathIdentity(index.value(key).toMap().value(QStringLiteral("path")).toString()));
        }
    }
    QList<SavedCapture> results;
    for (const auto& directory : configuredCaptureDirectories()) {
        QDirIterator files(directory, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            files.next();
            const auto info = files.fileInfo();
            const bool recording = recordingFormatForSuffix(info.suffix()).has_value();
            if (!recording && !ImageIO::supportsFileSuffix(info.suffix())) continue;
            const auto path = info.absoluteFilePath();
            const auto key = pathIdentity(path);
            if (seen.contains(key)) continue;
            seen.insert(key);
            const auto date = info.birthTime().isValid() ? info.birthTime() : info.lastModified();
            results.append({path, {}, date, recording ? CaptureOutputKind::Recording : CaptureOutputKind::Screenshot,
                            tags.value(tagsKey(path)).toStringList()});
        }
    }
    return results;
}

bool setCaptureHistoryTags(const QString& path, const QStringList& tags)
{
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
    QStringList removedPaths;
    removedPaths.reserve(paths.size());
    for (const auto& path : paths) {
        const QFileInfo info(path);
        if (info.exists() && (!info.isFile() || !QFile::moveToTrash(path))) {
            allRemoved = false;
            continue;
        }
        identities.insert(pathIdentity(path));
        removedPaths.append(path);
    }
    if (identities.isEmpty()) return allRemoved;

    QSettings settings;
    for (const auto kind : CaptureOutput::kinds) {
        settings.beginGroup(filesGroup(kind));
        for (const auto& key : settings.childKeys()) {
            if (identities.contains(pathIdentity(settings.value(key).toMap().value(QStringLiteral("path")).toString()))) {
                settings.remove(key);
            }
        }
        settings.endGroup();
    }
    for (const auto& path : removedPaths) settings.remove(tagsKey(path));
    settings.sync();
    return allRemoved && settings.status() == QSettings::NoError;
}

void recordSavedCapture(const QString& path, QSize size, bool recordHistory, CaptureOutputKind kind)
{
    const QFileInfo info(path);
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
        for (qsizetype i = historyLimit; i < keys.size(); ++i) settings.remove(keys[i]);
    }
}

void pruneSavedCaptures(CaptureOutputKind kind, int retentionDays)
{
    if (retentionDays < 0) return;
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
