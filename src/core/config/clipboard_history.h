#pragma once

#include <QColor>
#include <QDateTime>
#include <QFuture>
#include <QImage>
#include <QObject>
#include <QStringList>
#include <QUrl>

#include <functional>

struct ClipboardHistoryEntry
{
    QString path;
    QString text;
    QDateTime copiedAt;
    QStringList files;
    QStringList tags;
    bool operator==(const ClipboardHistoryEntry&) const = default;
    bool isImage() const { return text.isEmpty() && files.isEmpty(); }
    bool hasFiles() const { return !files.isEmpty(); }
    bool hasImageFiles() const;
    QColor color() const;
    QUrl webUrl() const;
    QString typeLabel() const;
    QStringList fileNames() const;
};

struct ClipboardHistoryFilter
{
    QString keyword;
    QString tag;
    QDate from;
    QDate through;
};

class ClipboardHistory final : public QObject
{
    Q_OBJECT

public:
    explicit ClipboardHistory(QString directory);
    ~ClipboardHistory() override;
    bool isEmpty() const { return entries_.isEmpty(); }
    QList<ClipboardHistoryEntry> entries(const ClipboardHistoryFilter& filter = {}) const;
    QStringList availableTags() const;
    bool setTags(const QString& path, const QStringList& tags);
    void captureClipboard();
    void recordText(const QString& text);
    void recordImage(const QImage& image);
    void recordImageAsync(const QImage& image);
    static QImage thumbnail(const ClipboardHistoryEntry& entry);
    bool restore(const ClipboardHistoryEntry& entry) const;
    bool removeEntry(const QString& path);
    bool clearHistory();

signals:
    void changed();

private:
    void recordFiles(const QStringList& files);
    void remember(ClipboardHistoryEntry entry, const std::function<bool(const QString&)>& write);
    void commitStoredEntry(ClipboardHistoryEntry entry);

    QString directory_;
    QList<ClipboardHistoryEntry> entries_;
    QList<QFuture<void>> pendingImageWrites_;
    quint64 clearGeneration_ = 0;
};
