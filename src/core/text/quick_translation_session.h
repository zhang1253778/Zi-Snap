#pragma once

#include <QList>
#include <QString>

struct QuickTranslationMessage
{
    QString text;
    bool original = false;
    bool copyable = false;
    bool operator==(const QuickTranslationMessage&) const = default;
};

struct QuickTranslationSession
{
    QString draft;
    QList<QuickTranslationMessage> messages;

    bool isEmpty() const { return draft.isEmpty() && messages.isEmpty(); }

    void clear()
    {
        draft.clear();
        messages.clear();
    }
};
