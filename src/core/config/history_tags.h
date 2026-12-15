#pragma once

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QStringList>

inline QStringList normalizedHistoryTags(const QStringList& values)
{
    QStringList tags;
    for (const auto& value : values) {
        const auto tag = value.trimmed();
        if (!tag.isEmpty() && !tags.contains(tag, Qt::CaseInsensitive)) tags.append(tag);
    }
    return tags;
}

inline QString normalizedPathIdentity(const QString& path, bool resolveAbsolute = false)
{
    auto identity = QDir::cleanPath(resolveAbsolute ? QFileInfo(path).absoluteFilePath() : path);
#ifdef Q_OS_WIN
    identity = identity.toCaseFolded();
#endif
    return identity;
}

inline bool matchesHistoryDateAndTag(const QDateTime& timestamp, const QStringList& tags,
                                     QDate from, QDate through, const QString& tag)
{
    if (!tag.isEmpty() && !tags.contains(tag, Qt::CaseInsensitive)) return false;
    if (from.isValid() || through.isValid()) {
        const auto day = timestamp.toLocalTime().date();
        if (!day.isValid() || (from.isValid() && day < from) || (through.isValid() && day > through)) return false;
    }
    return true;
}
