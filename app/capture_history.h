#pragma once

#include <QDateTime>
#include <QList>
#include <QSize>
#include <QString>

struct SavedCapture
{
    QString path;
    QSize size;
    QDateTime savedAt;
};

QList<SavedCapture> savedCaptures();
void recordSavedCapture(const QString& path, QSize size, bool recordHistory);
QString screenshotDirectory();
