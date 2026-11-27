#include "capture_history.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>

namespace {

constexpr qsizetype historyLimit = 100;

} // namespace

QList<SavedCapture> savedCaptures()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("history/files"));
    QList<SavedCapture> records;
    for (const auto& key : settings.childKeys()) {
        const auto entry = settings.value(key).toMap();
        const auto path = entry.value(QStringLiteral("path")).toString();
        if (!path.isEmpty()) {
            records.append({path, entry.value(QStringLiteral("size")).toSize(),
                            entry.value(QStringLiteral("savedAt")).toDateTime()});
        }
    }
    std::sort(records.begin(), records.end(), [](const SavedCapture& first, const SavedCapture& second) {
        return first.savedAt > second.savedAt;
    });
    if (records.size() > historyLimit) records.resize(historyLimit);
    return records;
}

void recordSavedCapture(const QString& path, QSize size, bool recordHistory)
{
    const QFileInfo info(path);
    QSettings settings;
    settings.setValue(QStringLiteral("history/lastDirectory"), info.absolutePath());
    if (!recordHistory) return;

    settings.beginGroup(QStringLiteral("history/files"));
    const auto absolutePath = info.absoluteFilePath();
    const auto key = QString::fromLatin1(QCryptographicHash::hash(absolutePath.toUtf8(), QCryptographicHash::Sha256).toHex());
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

QString screenshotDirectory()
{
    const auto last = QSettings().value(QStringLiteral("history/lastDirectory")).toString();
    if (QFileInfo(last).isDir()) return last;
    const auto pictures = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    return QFileInfo(pictures).isDir() ? pictures : QDir::homePath();
}
