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
    enum class Usage { Unknown, Unused, Used };
    QString path;
    QString text;
    QDateTime copiedAt;
    QStringList files;
    QStringList tags;
    bool favorite = false;
    Usage usage = Usage::Unknown;
    QDateTime promotedAt;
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
    enum class Type { All, Text, Image, Files, Favorites };
    Type type = Type::All;
    bool includePasteOrder = false;
};

class ClipboardHistory final : public QObject
{
    Q_OBJECT

public:
    static constexpr qint64 kDefaultDiskByteBudget = 256LL * 1024 * 1024;
    enum class RestoreMode { RecordAgain, QuickPaste };

    explicit ClipboardHistory(QString directory, qsizetype entryLimit = 100, qint64 diskBudget = kDefaultDiskByteBudget);
    ~ClipboardHistory() override;
    bool isEmpty() const { return entries_.isEmpty(); }
    void setDiskByteBudget(qint64 bytes);
    void setLimits(qsizetype entryLimit, qint64 diskBudget);
    qint64 totalStoredBytes() const;
    QList<ClipboardHistoryEntry> entries(const ClipboardHistoryFilter& filter = {}) const;
    QStringList availableTags() const;
    bool setFavorite(const QString& path, bool favorite);
    bool setTags(const QString& path, const QStringList& tags);
    void captureClipboard();
    void recordText(const QString& text);
    void recordImage(const QImage& image);
    void recordImageAsync(const QImage& image);
    static QImage thumbnail(const ClipboardHistoryEntry& entry);
    bool restore(const ClipboardHistoryEntry& entry, RestoreMode mode = RestoreMode::RecordAgain);
    void promotePastedEntry(const QString& path);
    bool removeEntry(const QString& path);
    QStringList unusedEntryPaths() const;
    bool removeUnusedEntries(const QStringList& paths);
    bool clearHistory();

signals:
    void changed();

private:
    void recordFiles(const QStringList& files);
    void remember(ClipboardHistoryEntry entry, const std::function<bool(const QString&)>& write);
    void commitStoredEntry(ClipboardHistoryEntry entry, bool newlyWritten);
    void markUsed(const QString& path, bool promote);
    void enforceLimits();

    QString directory_;
    QList<ClipboardHistoryEntry> entries_;
    QFuture<void> imageWrite_;
    QImage pendingImage_;
    qint64 activeImageBytes_ = 0;
    qsizetype entryLimit_;
    qint64 diskByteBudget_;
    quint64 clearGeneration_ = 0;
};
