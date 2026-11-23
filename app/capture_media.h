#pragma once

#include <QImage>
#include <QList>
#include <QSaveFile>

class LongImage
{
public:
    enum class Append { Added, Unchanged, NoOverlap, Limit };
    Append append(const QImage& frame);
    QImage image() const;

private:
    QList<QImage> strips_;
    QImage previous_;
    int height_ = 0;
};

class AviRecording
{
public:
    AviRecording(const QString& path, QSize size, int fps);
    bool isOpen() const { return file_.isOpen() && frameOffset_ > 0 && !failed_; }
    bool add(const QImage& frame, int count = 1);
    bool finish();
    int frames() const { return int(index_.size()); }

private:
    void tag(const char* bytes);
    void number(quint32 value);
    void small(quint16 value);
    void patch(qint64 offset, quint32 value);
    void list(const char* type, qint64& sizeOffset);

    QSaveFile file_;
    QSize size_;
    int fps_;
    QList<QPair<quint32, quint32>> index_;
    qint64 riffSize_ = 0;
    qint64 frameOffset_ = 0;
    qint64 streamFrames_ = 0;
    qint64 movieSize_ = 0;
    quint32 largest_ = 0;
    bool failed_ = false;
};
