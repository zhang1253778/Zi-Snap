#include "clipboard_history.h"

#include "history_tags.h"
#include "imaging/export_service.h"
#include "imaging/image_io.h"
#include "text/http_url.h"

#include <QClipboard>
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
#include <QUrl>
#include <QtConcurrentRun>

#include <algorithm>
#include <array>
#include <utility>

namespace {

constexpr qsizetype historyLimit = 100;
constexpr qsizetype metadataLimit = 1024 * 1024;
constexpr QSize thumbnailSize(108, 96);
const auto thumbnailSuffix = QStringLiteral(".thumb");
const auto tagsSuffix = QStringLiteral(".tags");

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
    if (entry.isImage() && !removeCachedFile(entry.path + thumbnailSuffix)) return false;
    return removeCachedFile(entry.path + tagsSuffix) && removeCachedFile(entry.path);
}

QString contentName(QByteArrayView data, const QString& suffix)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex()) + suffix;
}

QString imageContentName(const QImage& image)
{
    const auto pixels = image.convertToFormat(QImage::Format_RGBA8888);
    const QByteArrayView bytes(reinterpret_cast<const char*>(pixels.constBits()), pixels.sizeInBytes());
    const auto suffix = QStringLiteral("-%1x%2.png").arg(pixels.width()).arg(pixels.height());
    return contentName(bytes, suffix);
}

bool touchFile(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadWrite)
        && file.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
}

bool writeMetadata(const QString& path, const QByteArray& bytes)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

QByteArray encodeList(const QStringList& values)
{
    return QJsonDocument(QJsonArray::fromStringList(values)).toJson(QJsonDocument::Compact);
}

QStringList readTags(const QString& path)
{
    QFile file(path + tagsSuffix);
    if (!file.open(QIODevice::ReadOnly) || file.size() > metadataLimit) return {};
    const auto array = QJsonDocument::fromJson(file.readAll()).array();
    QStringList tags;
    for (const auto& value : array) tags.append(value.toString());
    return normalizedHistoryTags(tags);
}

bool writeClipboardImageFiles(const QString& path, const QImage& image)
{
    if (!ImageIO::writePng(path, image)) return false;
    const auto size = image.size().scaled(thumbnailSize, Qt::KeepAspectRatio).boundedTo(image.size()).expandedTo(QSize(1, 1));
    ImageIO::writePng(path + thumbnailSuffix, image.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    return true;
}

bool ensureHistoryDirectory(const QString& directory)
{
    if (QFileInfo::exists(directory)) return true;
    if (!QDir().mkpath(directory)) return false;
    QFile::setPermissions(directory, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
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
    return safeHttpUrl(text.trimmed());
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

ClipboardHistory::ClipboardHistory(QString directory) : directory_(std::move(directory))
{
    const auto files = QDir(directory_).entryInfoList({QStringLiteral("*.txt"), QStringLiteral("*.png"), QStringLiteral("*.files")},
                                                      QDir::Files, QDir::Time);
    for (const auto& file : files) {
        if (!isStoredEntryName(file.fileName())) continue;
        ClipboardHistoryEntry entry{.path = file.absoluteFilePath(), .copiedAt = file.lastModified()};
        if (file.suffix() != QStringLiteral("png")) {
            QFile source(entry.path);
            if (!source.open(QIODevice::ReadOnly) || source.size() > metadataLimit) continue;
            const auto bytes = source.readAll();
            if (file.suffix() == QStringLiteral("txt")) {
                entry.text = QString::fromUtf8(bytes);
            } else {
                const auto paths = QJsonDocument::fromJson(bytes).array();
                for (const auto& value : paths) {
                    const auto path = value.toString();
                    if (QDir::isAbsolutePath(path)) entry.files.append(path);
                }
            }
            if (entry.text.isEmpty() && entry.files.isEmpty()) continue;
        }
        entry.tags = readTags(entry.path);
        entries_.append(std::move(entry));
        if (entries_.size() == historyLimit) break;
    }
}

ClipboardHistory::~ClipboardHistory()
{
    for (auto& future : pendingImageWrites_) {
        if (future.isRunning()) future.waitForFinished();
    }
}

QList<ClipboardHistoryEntry> ClipboardHistory::entries(const ClipboardHistoryFilter& filter) const
{
    auto results = entries_;
    const auto keyword = filter.keyword.trimmed();
    const auto tag = filter.tag.trimmed();
    results.removeIf([&](const auto& entry) {
        if (!matchesHistoryDateAndTag(entry.copiedAt, entry.tags, filter.from, filter.through, tag)) return true;
        if (keyword.isEmpty()) return false;
        const auto matches = [&](const QString& text) { return text.contains(keyword, Qt::CaseInsensitive); };
        if (matches(entry.typeLabel()) || matches(entry.text)
            || (!entry.text.isEmpty() && matches(QStringLiteral("文字")))) return false;
        return !std::ranges::any_of(entry.tags, matches) && !std::ranges::any_of(entry.fileNames(), matches);
    });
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
    emit changed();
    return true;
}

void ClipboardHistory::captureClipboard()
{
    const auto* clipboard = QGuiApplication::clipboard();
    const auto* data = clipboard->mimeData();
    if (!data || data->hasFormat(QStringLiteral("application/x-qt-windows-mime;value=\"ExcludeClipboardContentFromMonitorProcessing\""))) return;
    if (data->hasUrls()) {
        QStringList files;
        for (const auto& url : data->urls()) {
            const auto path = url.toLocalFile();
            if (QDir::isAbsolutePath(path)) files.append(path);
        }
        if (!files.isEmpty()) {
            recordFiles(files);
            return;
        }
    }
    if (data->hasImage()) recordImageAsync(clipboard->image());
    else if (data->hasText()) recordText(data->text());
}

void ClipboardHistory::recordText(const QString& text)
{
    const auto bytes = text.toUtf8();
    if (bytes.isEmpty() || bytes.size() > metadataLimit) return;
    remember({.path = contentName(bytes, QStringLiteral(".txt")), .text = text}, [&](const QString& path) {
        return writeMetadata(path, bytes);
    });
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
    pendingImageWrites_.removeIf([](const QFuture<void>& future) { return future.isFinished(); });
    const QPointer<ClipboardHistory> self(this);
    const QString dir = directory_;
    const quint64 generation = clearGeneration_;
    pendingImageWrites_.append(QtConcurrent::run([self, dir, generation, image] {
        const auto path = QDir(dir).absoluteFilePath(imageContentName(image));
        bool newlyWritten = false;
        if (QFileInfo::exists(path)) {
            if (!touchFile(path)) return;
        } else {
            if (!ensureHistoryDirectory(dir) || !writeClipboardImageFiles(path, image)) return;
            newlyWritten = true;
        }
        const auto modified = QFileInfo(path).lastModified();
        if (!self) return;
        QMetaObject::invokeMethod(self.data(), [self, generation, path, modified, newlyWritten] {
            if (!self) return;
            if (generation != self->clearGeneration_) {
                if (newlyWritten) {
                    removeCachedFile(path + thumbnailSuffix);
                    removeCachedFile(path);
                }
                return;
            }
            self->commitStoredEntry({.path = path, .copiedAt = modified});
        }, Qt::QueuedConnection);
    }));
}

void ClipboardHistory::commitStoredEntry(ClipboardHistoryEntry entry)
{
    const auto existing = std::find_if(entries_.begin(), entries_.end(), [&](const auto& saved) { return saved.path == entry.path; });
    if (existing != entries_.end()) {
        if (existing == entries_.begin()) {
            existing->copiedAt = entry.copiedAt;
            return;
        }
        entry.tags = existing->tags;
        entries_.erase(existing);
    }
    entries_.prepend(std::move(entry));
    if (entries_.size() > historyLimit) removeStoredEntry(entries_.takeLast());
    emit changed();
}

void ClipboardHistory::remember(ClipboardHistoryEntry entry, const std::function<bool(const QString&)>& write)
{
    const auto path = QDir(directory_).absoluteFilePath(entry.path);
    const auto existing = std::find_if(entries_.begin(), entries_.end(), [&](const auto& saved) { return saved.path == path; });
    if (existing != entries_.end()) {
        if (existing == entries_.begin()) return;
        if (!touchFile(path)) return;
        entry = *existing;
    } else {
        if (!ensureHistoryDirectory(directory_) || !write(path)) return;
    }
    entry.path = path;
    entry.copiedAt = QFileInfo(path).lastModified();
    commitStoredEntry(std::move(entry));
}

bool ClipboardHistory::removeEntry(const QString& path)
{
    const auto entry = std::find_if(entries_.begin(), entries_.end(), [&](const auto& saved) { return saved.path == path; });
    if (entry == entries_.end()) return true;
    if (!removeStoredEntry(*entry)) return false;
    entries_.erase(entry);
    emit changed();
    return true;
}

bool ClipboardHistory::clearHistory()
{
    ++clearGeneration_;
    bool cleared = true;
    for (const auto& file : QDir(directory_).entryInfoList(QDir::Files)) {
        auto name = file.fileName();
        if (name.endsWith(QStringLiteral(".png.thumb"))) name.chop(thumbnailSuffix.size());
        if (name.endsWith(tagsSuffix)) name.chop(tagsSuffix.size());
        if (isStoredEntryName(name) && !removeCachedFile(file.absoluteFilePath())) cleared = false;
    }
    entries_.removeIf([](const auto& entry) { return !QFileInfo::exists(entry.path); });
    emit changed();
    return cleared;
}

QImage ClipboardHistory::thumbnail(const ClipboardHistoryEntry& entry)
{
    return ImageIO::read(entry.path + thumbnailSuffix, thumbnailSize);
}

bool ClipboardHistory::restore(const ClipboardHistoryEntry& entry) const
{
    if (entry.hasFiles()) return ExportService::copyFiles(entry.files);
    if (entry.isImage()) return ExportService::copyImage(ImageIO::read(entry.path));
    ExportService::copyText(entry.text);
    return true;
}
