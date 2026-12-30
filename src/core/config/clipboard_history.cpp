#include "clipboard_history.h"

#include "app_logger.h"
#include "capture_preferences.h"
#include "history_tags.h"
#include "imaging/export_service.h"
#include "imaging/image_io.h"
#include "text/http_url.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaObject>
#include <QMimeData>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStringDecoder>
#include <QUrl>
#include <QtConcurrentRun>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

namespace {

constexpr qsizetype metadataLimit = 1024 * 1024;
constexpr QSize thumbnailSize(108, 96);
const auto thumbnailSuffix = QStringLiteral(".thumb");
const auto tagsSuffix = QStringLiteral(".tags");
const auto favoriteSuffix = QStringLiteral(".favorite");
const auto pinnedSuffix = QStringLiteral(".pinned");
const auto usageSuffix = QStringLiteral(".usage");
constexpr qint64 imageQueueBudget = 64LL * 1024 * 1024;

QString truncatePreview(QString text, qsizetype limit)
{
    if (text.size() <= limit) return text;
    if (limit > 0 && text.at(limit - 1).isHighSurrogate()) --limit;
    text.truncate(limit);
    return text;
}

bool isStoredEntryName(const QString& name)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{64}(?:\\.(?:txt|files)|-[0-9]+x[0-9]+\\.png)$"));
    return pattern.match(name).hasMatch();
}

bool removeCachedFile(const QString& path)
{
    return QFile::remove(path) || !QFileInfo::exists(path);
}

bool removeStoredEntry(const ClipboardHistoryEntry& entry)
{
    if (!removeCachedFile(entry.path)) return false;
    bool ok = true;
    if (entry.isImage()) ok = removeCachedFile(entry.path + thumbnailSuffix) && ok;
    ok = removeCachedFile(entry.path + tagsSuffix) && ok;
    ok = removeCachedFile(entry.path + favoriteSuffix) && ok;
    ok = removeCachedFile(entry.path + pinnedSuffix) && ok;
    ok = removeCachedFile(entry.path + usageSuffix) && ok;
    return ok;
}

void restrictFilePermissions(const QString& path)
{
#ifndef Q_OS_WIN
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#else
    Q_UNUSED(path);
#endif
}

qint64 storedEntryBytes(const ClipboardHistoryEntry& entry)
{
    qint64 bytes = QFileInfo(entry.path).size();
    if (entry.isImage()) bytes += QFileInfo(entry.path + thumbnailSuffix).size();
    bytes += QFileInfo(entry.path + tagsSuffix).size();
    bytes += QFileInfo(entry.path + pinnedSuffix).size();
    bytes += QFileInfo(entry.path + usageSuffix).size();
    return bytes;
}

bool isConcealedClipboardData(const QMimeData& data)
{
    if (data.hasFormat(QStringLiteral("application/x-qt-windows-mime;value=\"ExcludeClipboardContentFromMonitorProcessing\""))
        || data.hasFormat(QStringLiteral("application/x-qt-windows-mime;value=\"Clipboard Viewer Ignore\""))) {
        return true;
    }
    const QString winHistoryFmt = QStringLiteral("application/x-qt-windows-mime;value=\"CanIncludeInClipboardHistory\"");
    if (data.hasFormat(winHistoryFmt)) {
        const QByteArray raw = data.data(winHistoryFmt);
        if (raw.size() >= 4 && qFromLittleEndian<quint32>(raw.constData()) == 0) return true;
        if (!raw.isEmpty() && raw.size() < 4 && raw.at(0) == 0) return true;
    }
    const QString kdeHintFmt = QStringLiteral("x-kde-passwordManagerHint");
    if (data.hasFormat(kdeHintFmt)
        && data.data(kdeHintFmt).trimmed().compare("secret", Qt::CaseInsensitive) == 0) {
        return true;
    }
    return false;
}

bool isUnused(const ClipboardHistoryEntry& entry)
{
    return !entry.favorite && !entry.isPinned() && entry.usage == ClipboardHistoryEntry::Usage::Unused;
}

QString contentName(QByteArrayView data, const QString& suffix)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex()) + suffix;
}

QString imageContentName(const QImage& image)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const int width = image.width();
    const int height = image.height();
    const qsizetype rowBytes = qsizetype(width) * 4;
    if (image.format() == QImage::Format_RGBA8888) {
        for (int y = 0; y < height; ++y) {
            hash.addData(QByteArrayView(reinterpret_cast<const char*>(image.constScanLine(y)), rowBytes));
        }
    } else {
        const auto colorTable = image.colorCount() > 0 ? image.colorTable() : QList<QRgb>{};
        for (int y = 0; y < height; ++y) {
            QImage rowView(image.constScanLine(y), width, 1, image.bytesPerLine(), image.format());
            if (!colorTable.isEmpty()) rowView.setColorTable(colorTable);
            const QImage converted = rowView.convertToFormat(QImage::Format_RGBA8888);
            hash.addData(QByteArrayView(reinterpret_cast<const char*>(converted.constBits()), rowBytes));
        }
    }
    return QString::fromLatin1(hash.result().toHex())
        + QStringLiteral("-%1x%2.png").arg(width).arg(height);
}

void touchFile(const QString& path, const QDateTime& copiedAt)
{
    QFile file(path);
    if (file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly)) {
        file.setFileTime(copiedAt, QFileDevice::FileModificationTime);
    }
}

bool writeMetadata(const QString& path, const QByteArray& bytes)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        qCWarning(logConfig) << "Failed to write clipboard metadata:" << path << file.errorString();
        return false;
    }
    restrictFilePermissions(path);
    return true;
}

QByteArray encodeList(const QStringList& values)
{
    return QJsonDocument(QJsonArray::fromStringList(values)).toJson(QJsonDocument::Compact);
}

QStringList readTags(const QString& path)
{
    QFile file(path + tagsSuffix);
    if (!file.open(QIODevice::ReadOnly) || file.size() > metadataLimit) return {};
    QJsonParseError parseError;
    const auto doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isArray()) {
        qCWarning(logConfig) << "Invalid clipboard tags JSON:" << (path + tagsSuffix) << parseError.errorString();
        return {};
    }
    QStringList tags;
    for (const auto& value : doc.array()) tags.append(value.toString());
    return normalizedHistoryTags(tags);
}

bool writeClipboardImageFiles(const QString& path, const QImage& image)
{
    if (!ImageIO::writePng(path, image)) {
        qCWarning(logConfig) << "Failed to write clipboard PNG:" << path;
        return false;
    }
    restrictFilePermissions(path);
    const auto size = image.size().scaled(thumbnailSize, Qt::KeepAspectRatio).boundedTo(image.size()).expandedTo(QSize(1, 1));
    const QString thumbPath = path + thumbnailSuffix;
    if (ImageIO::writePng(thumbPath, image.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation))) {
        restrictFilePermissions(thumbPath);
    } else {
        qCWarning(logConfig) << "Failed to write clipboard thumbnail:" << thumbPath;
    }
    return true;
}

bool ensureHistoryDirectory(const QString& directory)
{
    if (!QFileInfo::exists(directory) && !QDir().mkpath(directory)) return false;
#ifndef Q_OS_WIN
    QFile::setPermissions(directory, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
#endif
    return true;
}

}

QString ClipboardHistoryEntry::typeLabel() const
{
    if (hasImageFiles()) return QStringLiteral("图片文件");
    if (hasFiles()) return QStringLiteral("文件");
    if (isImage()) return QStringLiteral("图片");
    if (!webUrl().isEmpty()) return QStringLiteral("链接");
    if (color().isValid()) return QStringLiteral("色值");
    return QStringLiteral("文字");
}

bool ClipboardHistoryEntry::hasImageFiles() const
{
    return hasFiles() && std::ranges::all_of(files, [](const QString& path) {
        return ImageIO::supportsFileSuffix(QFileInfo(path).suffix());
    });
}

QUrl ClipboardHistoryEntry::webUrl() const
{
    if (!textTruncated) return safeHttpUrl(text.trimmed());
    if (!text.trimmed().startsWith(QStringLiteral("http"), Qt::CaseInsensitive)) return {};
    return safeHttpUrl(ClipboardHistory::fullText(*this).trimmed());
}

QColor ClipboardHistoryEntry::color() const
{
    const auto value = text.trimmed();
    if (value.startsWith(u'#')) {
        switch (value.size()) {
        case 4:
        case 7: return QColor::fromString(value);
        case 9: return QColor::fromString(u'#' + value.last(2) + value.sliced(1, 6));
        default: return {};
        }
    }
    const bool rgba = value.startsWith(QStringLiteral("rgba("), Qt::CaseInsensitive);
    if ((!rgba && !value.startsWith(QStringLiteral("rgb("), Qt::CaseInsensitive)) || !value.endsWith(u')')) return {};
    const auto channels = value.chopped(1).sliced(rgba ? 5 : 4).split(u',');
    if (channels.size() != (rgba ? 4 : 3)) return {};
    int alpha = 255;
    if (rgba) {
        bool ok = false;
        const double opacity = channels.last().toDouble(&ok);
        if (!ok || !qIsFinite(opacity) || opacity < 0 || opacity > 255 || (opacity > 1 && qRound(opacity) != opacity)) return {};
        alpha = qRound(opacity <= 1 ? opacity * 255 : opacity);
    }
    std::array<int, 3> rgb;
    for (int index = 0; index < int(rgb.size()); ++index) {
        bool ok = false;
        rgb[index] = channels.at(index).toInt(&ok);
        if (!ok || rgb[index] < 0 || rgb[index] > 255) return {};
    }
    return QColor(rgb[0], rgb[1], rgb[2], alpha);
}

QStringList ClipboardHistoryEntry::fileNames() const
{
    QStringList names;
    for (const auto& path : files) {
        const auto name = QFileInfo(path).fileName();
        names.append(name.isEmpty() ? path : name);
    }
    return names;
}

ClipboardHistory::ClipboardHistory(QString directory, qsizetype entryLimit, qint64 diskBudget)
    : directory_(std::move(directory)), entryLimit_(qMax<qsizetype>(1, entryLimit)), diskByteBudget_(qMax<qint64>(1, diskBudget))
{
    const auto allFiles = QDir(directory_).entryInfoList(QDir::Files, QDir::Time);
    QList<QFileInfo> primaryFiles;
    QHash<QString, qint64> sidecarSizes;
    QList<QString> sidecarPaths;
    primaryFiles.reserve(allFiles.size());
    sidecarSizes.reserve(allFiles.size());

    for (const auto& info : allFiles) {
        const QString name = info.fileName();
        if (isStoredEntryName(name)) {
            primaryFiles.append(info);
        } else if (name.endsWith(thumbnailSuffix) || name.endsWith(tagsSuffix)
                   || name.endsWith(favoriteSuffix) || name.endsWith(pinnedSuffix)
                   || name.endsWith(usageSuffix)) {
            const QString fullPath = info.absoluteFilePath();
            sidecarSizes.insert(fullPath, info.size());
            sidecarPaths.append(fullPath);
        }
    }

    entries_.reserve(primaryFiles.size());
    entryBytes_.reserve(primaryFiles.size());
    for (const auto& file : primaryFiles) {
        ClipboardHistoryEntry entry{.path = file.absoluteFilePath(), .copiedAt = file.lastModified()};
        const bool isPng = file.suffix() == QStringLiteral("png");
        if (!isPng) {
            QFile source(entry.path);
            if (!source.open(QIODevice::ReadOnly) || source.size() > metadataLimit) continue;
            if (file.suffix() == QStringLiteral("txt")) {
                const qint64 fileSize = source.size();
                if (fileSize <= 0) continue;
                const qint64 readLimit = qMin<qint64>(fileSize, ClipboardHistory::kInMemoryTextLimit * 4);
                QStringDecoder decoder(QStringDecoder::Utf8);
                QString decoded = decoder(source.read(readLimit));
                const bool truncated = fileSize > readLimit || decoded.size() > ClipboardHistory::kInMemoryTextLimit;
                entry.text = truncatePreview(std::move(decoded), ClipboardHistory::kInMemoryTextLimit);
                entry.textTruncated = truncated;
            } else {
                const auto bytes = source.readAll();
                QJsonParseError parseError;
                const auto doc = QJsonDocument::fromJson(bytes, &parseError);
                if (parseError.error != QJsonParseError::NoError || !doc.isArray()) {
                    qCWarning(logConfig) << "Invalid clipboard files JSON:" << entry.path << parseError.errorString();
                    continue;
                }
                for (const auto& value : doc.array()) {
                    const auto path = value.toString();
                    if (QDir::isAbsolutePath(path)) entry.files.append(path);
                }
            }
            if (entry.text.isEmpty() && entry.files.isEmpty()) continue;
        }
        qint64 bytes = file.size();
        const QString thumbPath = entry.path + thumbnailSuffix;
        if (isPng) {
            if (const auto it = sidecarSizes.constFind(thumbPath); it != sidecarSizes.constEnd()) {
                bytes += it.value();
            }
        }
        const QString tagsPath = entry.path + tagsSuffix;
        if (const auto it = sidecarSizes.constFind(tagsPath); it != sidecarSizes.constEnd()) {
            entry.tags = readTags(entry.path);
            bytes += it.value();
        }
        entry.favorite = sidecarSizes.contains(entry.path + favoriteSuffix);
        const QString pinnedPath = entry.path + pinnedSuffix;
        if (const auto it = sidecarSizes.constFind(pinnedPath); it != sidecarSizes.constEnd()) {
            bytes += it.value();
            QFile pinnedFile(pinnedPath);
            if (pinnedFile.open(QIODevice::ReadOnly)) {
                bool ok = false;
                const qint64 rank = QString::fromLatin1(pinnedFile.read(32).trimmed()).toLongLong(&ok);
                if (ok && rank > 0) entry.pinnedRank = rank;
            }
        }
        const QString usagePath = entry.path + usageSuffix;
        if (const auto it = sidecarSizes.constFind(usagePath); it != sidecarSizes.constEnd()) {
            bytes += it.value();
            QFile usage(usagePath);
            if (usage.open(QIODevice::ReadOnly)) {
                const auto value = usage.read(64);
                entry.promotedAt = QDateTime::fromString(QString::fromLatin1(value), Qt::ISODateWithMs);
                if (value == "unused") entry.usage = ClipboardHistoryEntry::Usage::Unused;
                if (value == "used" || entry.promotedAt.isValid()) entry.usage = ClipboardHistoryEntry::Usage::Used;
            }
        }
        entryBytes_.insert(entry.path, bytes);
        storedBytes_ += bytes;
        entries_.append(std::move(entry));
    }
    if (!entries_.isEmpty()) lastCopy_ = entries_.first().copiedAt;
    enforceLimits();
    // Clean up sidecar files whose primary entry no longer exists.
    QSet<QString> keptPaths;
    keptPaths.reserve(entries_.size());
    for (const auto& entry : entries_) keptPaths.insert(entry.path);
    for (const QString& fullPath : sidecarPaths) {
        QString ownerPath = fullPath;
        if (ownerPath.endsWith(thumbnailSuffix)) ownerPath.chop(thumbnailSuffix.size());
        else if (ownerPath.endsWith(tagsSuffix)) ownerPath.chop(tagsSuffix.size());
        else if (ownerPath.endsWith(favoriteSuffix)) ownerPath.chop(favoriteSuffix.size());
        else if (ownerPath.endsWith(pinnedSuffix)) ownerPath.chop(pinnedSuffix.size());
        else if (ownerPath.endsWith(usageSuffix)) ownerPath.chop(usageSuffix.size());
        if (isStoredEntryName(QFileInfo(ownerPath).fileName()) && !keptPaths.contains(ownerPath)) {
            removeCachedFile(fullPath);
        }
    }
}

void ClipboardHistory::setDiskByteBudget(qint64 bytes)
{
    setLimits(entryLimit_, bytes);
}

void ClipboardHistory::setLimits(qsizetype entryLimit, qint64 diskBudget)
{
    entryLimit = qMax<qsizetype>(1, entryLimit);
    diskBudget = qMax<qint64>(1, diskBudget);
    if (entryLimit == entryLimit_ && diskBudget == diskByteBudget_) return;
    entryLimit_ = entryLimit;
    diskByteBudget_ = diskBudget;
    const qsizetype before = entries_.size();
    enforceLimits();
    if (entries_.size() != before) emit changed();
}

void ClipboardHistory::updateBytes(const ClipboardHistoryEntry& entry)
{
    auto& previous = entryBytes_[entry.path];
    const auto bytes = storedEntryBytes(entry);
    storedBytes_ += bytes - std::exchange(previous, bytes);
}

QDateTime ClipboardHistory::nextCopyTime()
{
    lastCopy_ = std::max(QDateTime::currentDateTimeUtc(), lastCopy_.addMSecs(1));
    return lastCopy_;
}

void ClipboardHistory::enforceLimits()
{
    while (entries_.size() > entryLimit_ || (entries_.size() > 1 && storedBytes_ > diskByteBudget_)) {
        auto candidate = std::find_if(entries_.rbegin(), entries_.rend(),
                                      [](const auto& entry) { return !entry.favorite && !entry.isPinned(); });
        auto victim = candidate == entries_.rend() ? std::prev(entries_.end()) : std::prev(candidate.base());
        storedBytes_ -= entryBytes_.take(victim->path);
        if (!removeStoredEntry(*victim)) {
            qCWarning(logConfig) << "Failed to remove evicted clipboard history entry:" << victim->path;
        }
        entries_.erase(victim);
    }
}

ClipboardHistory::~ClipboardHistory()
{
    if (imageWrite_.isStarted()) imageWrite_.waitForFinished();
}

QList<ClipboardHistoryEntry> ClipboardHistory::entries(const ClipboardHistoryFilter& filter) const
{
    auto results = entries_;
    const auto keyword = filter.keyword.trimmed();
    const auto tag = filter.tag.trimmed();
    results.removeIf([&](const auto& entry) {
        using Type = ClipboardHistoryFilter::Type;
        if ((filter.type == Type::Text && entry.text.isEmpty())
            || (filter.type == Type::Image && !entry.isImage())
            || (filter.type == Type::Files && !entry.hasFiles())
            || (filter.type == Type::Favorites && !entry.favorite)) return true;
        if (!matchesHistoryDateAndTag(entry.copiedAt, entry.tags, filter.from, filter.through, tag)) return true;
        if (keyword.isEmpty()) return false;
        const auto matches = [&](const QString& text) { return text.contains(keyword, Qt::CaseInsensitive); };
        if (matches(entry.typeLabel()) || matches(entry.text)
            || (!entry.text.isEmpty() && matches(QStringLiteral("文字")))
            || (entry.textTruncated && matches(fullText(entry)))) return false;
        return !std::ranges::any_of(entry.tags, matches) && !std::ranges::any_of(entry.fileNames(), matches);
    });
    if (filter.pinnedFirst || filter.includePasteOrder) {
        std::stable_sort(results.begin(), results.end(), [&](const auto& a, const auto& b) {
            if (filter.pinnedFirst && a.pinnedRank != b.pinnedRank) return a.pinnedRank > b.pinnedRank;
            if (filter.includePasteOrder) {
                return std::max(a.copiedAt, a.promotedAt) > std::max(b.copiedAt, b.promotedAt);
            }
            return a.copiedAt > b.copiedAt;
        });
    }
    return results;
}

QStringList ClipboardHistory::availableTags() const
{
    QStringList tags;
    for (const auto& entry : entries_) tags.append(entry.tags);
    tags = normalizedHistoryTags(tags);
    tags.sort(Qt::CaseInsensitive);
    return tags;
}

bool ClipboardHistory::setFavorite(const QString& path, bool favorite)
{
    const auto entry = std::find_if(entries_.begin(), entries_.end(), [&](const auto& saved) { return saved.path == path; });
    if (entry == entries_.end()) return false;
    if (entry->favorite == favorite) return true;
    const auto marker = path + favoriteSuffix;
    if (!(favorite ? writeMetadata(marker, {}) : removeCachedFile(marker))) return false;
    entry->favorite = favorite;
    emit changed();
    return true;
}

bool ClipboardHistory::setPinned(const QString& path, bool pinned)
{
    const auto entry = std::find_if(entries_.begin(), entries_.end(), [&](const auto& saved) { return saved.path == path; });
    if (entry == entries_.end()) return false;
    if (entry->isPinned() == pinned) return true;
    const auto marker = path + pinnedSuffix;
    qint64 rank = 0;
    if (pinned) {
        rank = QDateTime::currentMSecsSinceEpoch();
        for (const auto& saved : entries_) {
            if (rank <= saved.pinnedRank) rank = saved.pinnedRank + 1;
        }
        if (rank <= 0) rank = 1;
        if (!writeMetadata(marker, QByteArray::number(rank))) return false;
    } else if (!removeCachedFile(marker)) {
        return false;
    }
    entry->pinnedRank = rank;
    updateBytes(*entry);
    enforceLimits();
    emit changed();
    return true;
}

bool ClipboardHistory::movePinnedEntry(const QString& path, int delta)
{
    if (delta == 0) return false;
    QList<ClipboardHistoryEntry*> pinned;
    for (auto& saved : entries_) {
        if (saved.isPinned()) pinned.append(&saved);
    }
    std::stable_sort(pinned.begin(), pinned.end(), [](const auto* a, const auto* b) {
        return a->pinnedRank > b->pinnedRank;
    });
    const auto it = std::find_if(pinned.begin(), pinned.end(), [&](const auto* item) { return item->path == path; });
    if (it == pinned.end()) return false;
    const qsizetype index = std::distance(pinned.begin(), it);
    const qsizetype target = qBound<qsizetype>(0, index + delta, pinned.size() - 1);
    if (target == index) return false;

    QList<qint64> ranks;
    ranks.reserve(pinned.size());
    for (const auto* item : pinned) ranks.append(item->pinnedRank);
    auto* moved = pinned.takeAt(index);
    pinned.insert(target, moved);

    // Reassign strictly descending ranks only for entries whose rank actually changed.
    QList<std::pair<ClipboardHistoryEntry*, qint64>> updated;
    for (qsizetype i = 0; i < pinned.size(); ++i) {
        if (pinned[i]->pinnedRank != ranks[i]) updated.append({pinned[i], ranks[i]});
    }
    for (const auto& [item, rank] : updated) {
        if (!writeMetadata(item->path + pinnedSuffix, QByteArray::number(rank))) {
            for (const auto& [rollback, _] : updated) {
                writeMetadata(rollback->path + pinnedSuffix, QByteArray::number(rollback->pinnedRank));
            }
            return false;
        }
    }
    for (const auto& [item, rank] : updated) {
        item->pinnedRank = rank;
        updateBytes(*item);
    }
    emit changed();
    return true;
}

bool ClipboardHistory::movePinnedEntryToTop(const QString& path)
{
    const auto entry = std::find_if(entries_.begin(), entries_.end(), [&](const auto& saved) { return saved.path == path; });
    if (entry == entries_.end() || !entry->isPinned()) return false;
    qint64 maxRank = 0;
    int topCount = 0;
    for (const auto& saved : entries_) {
        if (saved.pinnedRank > maxRank) {
            maxRank = saved.pinnedRank;
            topCount = 1;
        } else if (saved.pinnedRank == maxRank) {
            ++topCount;
        }
    }
    if (entry->pinnedRank == maxRank && topCount == 1) return true;
    const qint64 nextRank = std::max(QDateTime::currentMSecsSinceEpoch(), maxRank + 1);
    if (!writeMetadata(path + pinnedSuffix, QByteArray::number(nextRank))) return false;
    entry->pinnedRank = nextRank;
    updateBytes(*entry);
    emit changed();
    return true;
}

bool ClipboardHistory::setTags(const QString& path, const QStringList& tags)
{
    const auto entry = std::find_if(entries_.begin(), entries_.end(), [&](const auto& saved) { return saved.path == path; });
    if (entry == entries_.end()) return false;
    const auto next = normalizedHistoryTags(tags);
    if (entry->tags == next) return true;
    const auto sidecar = path + tagsSuffix;
    if (next.isEmpty()) {
        if (!removeCachedFile(sidecar)) return false;
    } else {
        const auto bytes = encodeList(next);
        if (bytes.size() > metadataLimit || !writeMetadata(sidecar, bytes)) return false;
    }
    entry->tags = next;
    updateBytes(*entry);
    enforceLimits();
    emit changed();
    return true;
}

void ClipboardHistory::captureClipboard()
{
    const auto* clipboard = QGuiApplication::clipboard();
    const auto* data = clipboard->mimeData();
    if (!data || data->hasFormat(QString::fromLatin1(ExportService::historyClipboardFormat))
        || isConcealedClipboardData(*data)) return;
    const auto& preferences = CapturePreferences::current();
    if (data->hasUrls()) {
        QStringList files;
        for (const auto& url : data->urls()) {
            const auto path = url.toLocalFile();
            if (QDir::isAbsolutePath(path)) files.append(path);
        }
        if (!files.isEmpty()) {
            if (preferences.clipboardRecordFiles) recordFiles(files);
            return;
        }
    }
    if (data->hasImage()) {
        if (preferences.clipboardRecordImages) recordImageAsync(clipboard->image());
    } else if (data->hasText() && preferences.clipboardRecordText) {
        recordText(data->text());
    }
}

void ClipboardHistory::recordText(const QString& text)
{
    const auto bytes = text.toUtf8();
    if (bytes.isEmpty() || bytes.size() > metadataLimit) return;
    const bool truncated = text.size() > kInMemoryTextLimit;
    remember({.path = contentName(bytes, QStringLiteral(".txt")),
              .text = truncatePreview(text, kInMemoryTextLimit),
              .textTruncated = truncated},
             [&](const QString& path) { return writeMetadata(path, bytes); });
}

void ClipboardHistory::recordFiles(const QStringList& files)
{
    const auto bytes = encodeList(files);
    if (bytes.size() > metadataLimit) return;
    auto keys = files;
    for (auto& key : keys) key = normalizedPathIdentity(key);
    keys.sort();
    remember({.path = contentName(encodeList(keys), QStringLiteral(".files")), .files = files},
             [&](const QString& path) { return writeMetadata(path, bytes); });
}

void ClipboardHistory::recordImage(const QImage& image)
{
    if (image.isNull() || qint64(image.width()) * image.height() > 40'000'000) return;
    remember({.path = imageContentName(image)}, [&](const QString& path) {
        return writeClipboardImageFiles(path, image);
    });
}

void ClipboardHistory::recordImageAsync(const QImage& image)
{
    if (image.isNull() || qint64(image.width()) * image.height() > 40'000'000) return;
    const auto copiedAt = nextCopyTime();
    if (activeImageBytes_) {
        pendingCopiedAt_ = copiedAt;
        pendingImage_ = activeImageBytes_ + image.sizeInBytes() <= imageQueueBudget ? image : QImage{};
        return;
    }
    writeImageAsync(image, copiedAt);
}

void ClipboardHistory::writeImageAsync(const QImage& image, QDateTime copiedAt)
{
    activeImageBytes_ = image.sizeInBytes();
    const QPointer<ClipboardHistory> self(this);
    const QString dir = directory_;
    const quint64 generation = clearGeneration_;
    imageWrite_ = QtConcurrent::run([self, dir, generation, image, copiedAt] {
        const auto path = QDir(dir).absoluteFilePath(imageContentName(image));
        bool newlyWritten = false;
        const bool saved = QFileInfo::exists(path)
            || (newlyWritten = ensureHistoryDirectory(dir) && writeClipboardImageFiles(path, image));
        if (saved) touchFile(path, copiedAt);
        auto* app = QCoreApplication::instance();
        if (!app) return;
        QMetaObject::invokeMethod(app, [self, generation, path, saved, copiedAt, newlyWritten] {
            if (!self) {
                if (newlyWritten) {
                    removeCachedFile(path + thumbnailSuffix);
                    removeCachedFile(path);
                }
                return;
            }
            if (generation != self->clearGeneration_) {
                if (newlyWritten) {
                    removeCachedFile(path + thumbnailSuffix);
                    removeCachedFile(path);
                }
            } else if (saved && QFileInfo::exists(path)) {
                self->commitStoredEntry({.path = path, .copiedAt = copiedAt}, newlyWritten);
            }
            self->activeImageBytes_ = 0;
            if (auto pending = std::exchange(self->pendingImage_, {}); !pending.isNull()) self->writeImageAsync(pending, self->pendingCopiedAt_);
        }, Qt::QueuedConnection);
    });
}

void ClipboardHistory::commitStoredEntry(ClipboardHistoryEntry entry, bool newlyWritten)
{
    const auto existing = std::find_if(entries_.begin(), entries_.end(), [&](const auto& saved) { return saved.path == entry.path; });
    if (existing != entries_.end()) {
        if (existing->copiedAt > entry.copiedAt) return;
        entry.tags = existing->tags;
        entry.favorite = existing->favorite;
        entry.pinnedRank = existing->pinnedRank;
        entry.usage = existing->usage;
        entry.promotedAt = existing->promotedAt;
        entries_.erase(existing);
    } else if (newlyWritten && writeMetadata(entry.path + usageSuffix, QByteArrayLiteral("unused"))) {
        entry.usage = ClipboardHistoryEntry::Usage::Unused;
    }
    updateBytes(entry);
    const auto position = std::ranges::lower_bound(entries_, entry.copiedAt, std::greater{}, &ClipboardHistoryEntry::copiedAt);
    entries_.insert(position, std::move(entry));
    enforceLimits();
    emit changed();
}

void ClipboardHistory::remember(ClipboardHistoryEntry entry, const std::function<bool(const QString&)>& write)
{
    const auto path = QDir(directory_).absoluteFilePath(entry.path);
    const auto existing = std::find_if(entries_.begin(), entries_.end(), [&](const auto& saved) { return saved.path == path; });
    const auto copiedAt = nextCopyTime();
    if (existing != entries_.end()) entry = *existing;
    else if (!ensureHistoryDirectory(directory_) || !write(path)) return;
    entry.path = path;
    entry.copiedAt = copiedAt;
    touchFile(path, entry.copiedAt);
    commitStoredEntry(std::move(entry), existing == entries_.end());
}

bool ClipboardHistory::removeEntry(const QString& path)
{
    const auto entry = std::find_if(entries_.begin(), entries_.end(), [&](const auto& saved) { return saved.path == path; });
    if (entry == entries_.end()) return true;
    const bool removed = removeStoredEntry(*entry);
    if (removed || !QFileInfo::exists(entry->path)) {
        storedBytes_ -= entryBytes_.take(entry->path);
        entries_.erase(entry);
        emit changed();
    }
    return removed;
}

QStringList ClipboardHistory::unusedEntryPaths() const
{
    QStringList paths;
    for (const auto& entry : entries_) {
        if (isUnused(entry)) paths.append(entry.path);
    }
    return paths;
}

bool ClipboardHistory::removeUnusedEntries(const QStringList& paths)
{
    const QSet<QString> selected(paths.begin(), paths.end());
    bool removedAll = true;
    const auto removedCount = entries_.removeIf([&](const auto& entry) {
        if (!isUnused(entry) || !selected.contains(entry.path)) return false;
        const bool removed = removeStoredEntry(entry);
        removedAll = removedAll && removed;
        if (!removed && QFileInfo::exists(entry.path)) return false;
        storedBytes_ -= entryBytes_.take(entry.path);
        return true;
    });
    if (removedCount) emit changed();
    return removedAll;
}

bool ClipboardHistory::clearHistory()
{
    ++clearGeneration_;
    pendingImage_ = {};
    bool cleared = true;
    for (const auto& file : QDir(directory_).entryInfoList(QDir::Files)) {
        auto name = file.fileName();
        if (name.endsWith(QStringLiteral(".png.thumb"))) name.chop(thumbnailSuffix.size());
        if (name.endsWith(tagsSuffix)) name.chop(tagsSuffix.size());
        if (name.endsWith(favoriteSuffix)) name.chop(favoriteSuffix.size());
        if (name.endsWith(pinnedSuffix)) name.chop(pinnedSuffix.size());
        if (name.endsWith(usageSuffix)) name.chop(usageSuffix.size());
        if (isStoredEntryName(name) && !removeCachedFile(file.absoluteFilePath())) cleared = false;
    }
    entries_.removeIf([this](const auto& entry) {
        if (QFileInfo::exists(entry.path)) return false;
        storedBytes_ -= entryBytes_.take(entry.path);
        return true;
    });
    emit changed();
    return cleared;
}

QImage ClipboardHistory::thumbnail(const ClipboardHistoryEntry& entry)
{
    return ImageIO::read(entry.path + thumbnailSuffix, thumbnailSize);
}

QString ClipboardHistory::fullText(const ClipboardHistoryEntry& entry)
{
    if (!entry.textTruncated) return entry.text;
    QFile source(entry.path);
    if (!source.open(QIODevice::ReadOnly) || source.size() > metadataLimit) return {};
    return QString::fromUtf8(source.readAll());
}

void ClipboardHistory::markUsed(const QString& path, bool promote)
{
    const auto entry = std::find_if(entries_.begin(), entries_.end(), [&](const auto& saved) { return saved.path == path; });
    if (entry == entries_.end() || (!promote && entry->usage == ClipboardHistoryEntry::Usage::Used)) return;
    entry->usage = ClipboardHistoryEntry::Usage::Used;
    if (promote) {
        auto position = QDateTime::currentDateTimeUtc();
        for (const auto& saved : entries_) {
            const auto& rank = std::max(saved.copiedAt, saved.promotedAt);
            if (position <= rank) position = rank.addMSecs(1);
        }
        entry->promotedAt = position;
    }
    const auto value = entry->promotedAt.isValid()
        ? entry->promotedAt.toString(Qt::ISODateWithMs).toLatin1() : QByteArrayLiteral("used");
    const auto marker = entry->path + usageSuffix;
    if (!writeMetadata(marker, value)) removeCachedFile(marker);
    updateBytes(*entry);
    const auto count = entries_.size();
    enforceLimits();
    if (promote || count != entries_.size()) emit changed();
}

void ClipboardHistory::promotePastedEntry(const QString& path)
{
    markUsed(path, true);
}

bool ClipboardHistory::restore(const ClipboardHistoryEntry& entry, RestoreMode mode)
{
    const auto origin = mode == RestoreMode::QuickPaste ? ExportService::ClipboardOrigin::History
                                                       : ExportService::ClipboardOrigin::Normal;
    if (entry.hasFiles()) {
        if (!ExportService::copyFiles(entry.files, origin)) return false;
    } else if (entry.isImage()) {
        if (!ExportService::copyImage(ImageIO::read(entry.path), {}, origin)) return false;
    } else {
        const auto text = fullText(entry);
        if (text.isEmpty()) return false;
        ExportService::copyText(text, origin);
    }
    markUsed(entry.path, false);
    return true;
}
