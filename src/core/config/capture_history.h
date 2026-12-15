#pragma once

#include "capture_output.h"

#include <QDateTime>
#include <QList>
#include <QSize>
#include <QString>
#include <QStringList>

struct SavedCapture
{
    QString path;
    QSize size;
    QDateTime savedAt;
    CaptureOutputKind kind = CaptureOutputKind::Screenshot;
    QStringList tags;
    bool operator==(const SavedCapture&) const = default;
};

struct CaptureHistoryFilter
{
    QString fileName;
    QDate from;
    QDate through;
    QString tag;
    bool matches(const SavedCapture& capture) const;
};

QList<SavedCapture> savedCaptures(const CaptureHistoryFilter& filter = {}, CaptureOutputKind kind = CaptureOutputKind::Screenshot);
QList<SavedCapture> otherCaptures();
QStringList configuredCaptureDirectories();
bool setCaptureHistoryTags(const QString& path, const QStringList& tags);
bool trashCaptureHistoryFile(const QString& path);
bool trashCaptureHistoryFiles(const QStringList& paths);
void recordSavedCapture(const QString& path, QSize size, bool recordHistory, CaptureOutputKind kind = CaptureOutputKind::Screenshot);
void pruneSavedCaptures(CaptureOutputKind kind, int retentionDays);
QString captureDirectory(CaptureOutputKind kind, const CaptureOutputSettings& output);
QString screenshotDirectory();
