#pragma once

#include <QUrl>

inline QUrl safeHttpUrl(const QString& text)
{
    if (!text.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)
        && !text.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)) return {};
    for (const auto ch : text) {
        if (ch.isSpace() || ch.category() == QChar::Other_Control || ch.category() == QChar::Other_Format
            || ch == u'\\') return {};
    }
    const QUrl url(text, QUrl::StrictMode);
    return url.isValid() && !url.host().isEmpty() && !url.authority().contains(u'@') ? url : QUrl{};
}
