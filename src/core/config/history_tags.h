#pragma once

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
