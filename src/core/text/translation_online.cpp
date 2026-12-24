#include "translation_internal.h"

#include <QDeadlineTimer>
#include <QJsonArray>
#include <QNetworkReply>
#include <QPointer>
#include <QTextBoundaryFinder>

#include <utility>

namespace {

using namespace TranslationDetail;
using Progress = TranslationService::Progress;

QString webLanguage(const QString& code)
{
    if (code == QStringLiteral("zh")) return QStringLiteral("zh-CN");
    if (code == QStringLiteral("zh-Hant")) return QStringLiteral("zh-TW");
    return code;
}

constexpr int chunkBytes = 500;

QStringList splitForWeb(const QString& text)
{
    if (text.toUtf8().size() <= chunkBytes) return {text};

    QStringList parts;
    QTextBoundaryFinder sentences(QTextBoundaryFinder::Sentence, text);
    QTextBoundaryFinder graphemes(QTextBoundaryFinder::Grapheme, text);
    const auto append = [&](qsizetype start, qsizetype end) { parts.append(text.mid(start, end - start)); };
    qsizetype start = 0;
    qsizetype sentence = sentences.toNextBoundary();
    qsizetype end = graphemes.toNextBoundary();
    while (end != -1) {
        qsizetype last = start;
        qsizetype lastSentence = start;
        qsizetype lastSpace = start;
        int bytes = 0;
        while (end != -1) {
            const auto size = QStringView(text).mid(last, end - last).toUtf8().size();
            if (bytes + size > chunkBytes) break;
            bytes += size;
            last = end;
            if (text.at(end - 1).isSpace()) lastSpace = end;
            while (sentence != -1 && sentence <= end) {
                if (sentence == end) lastSentence = sentence;
                sentence = sentences.toNextBoundary();
            }
            end = graphemes.toNextBoundary();
        }
        // A pathological grapheme can itself exceed the API limit. Split at a Unicode scalar.
        if (last == start) {
            last = start;
            while (last < end) {
                const int units = text[last].isHighSurrogate() ? 2 : 1;
                const auto size = QStringView(text).mid(last, units).toUtf8().size();
                if (bytes + size > chunkBytes) break;
                last += units;
                bytes += size;
            }
        } else if (end != -1 && (lastSentence > start || lastSpace > start)) {
            last = lastSentence > start ? lastSentence : lastSpace;
            graphemes.setPosition(last);
            end = graphemes.toNextBoundary();
        }
        append(start, last);
        start = last;
    }
    return parts;
}

QString googleText(const QJsonValue& response)
{
    const auto segments = response.toArray().at(0).toArray();
    QString text;
    for (const auto& segment : segments) text += segment.toArray().at(0).toString();
    return text.trimmed();
}

class OnlineTranslation final : public QObject
{
public:
    using Done = std::function<void(QStringList, QString, bool)>;

    OnlineTranslation(QObject& parent, QNetworkAccessManager& network, QStringList input, QString from, QString target,
                      Progress progress, Done completed)
        : QObject(&parent), network_(network), source_(std::move(from)), target_(webLanguage(target)),
          progress_(std::move(progress)), completed_(std::move(completed))
    {
        for (qsizetype partIndex = 0; partIndex < input.size(); ++partIndex) {
            const auto split = splitForWeb(input.at(partIndex));
            chunks_.append(split);
            for (qsizetype chunkIndex = 0; chunkIndex < split.size(); ++chunkIndex) {
                if (!QStringView(split.at(chunkIndex)).trimmed().isEmpty()) {
                    tasks_.append({partIndex, chunkIndex});
                }
            }
        }
        translatedPieces_.resize(chunks_.size());
        for (qsizetype partIndex = 0; partIndex < chunks_.size(); ++partIndex) {
            translatedPieces_[partIndex].resize(chunks_.at(partIndex).size());
        }
        resetAttempt(false);
    }

    ~OnlineTranslation() override
    {
        abortActive();
    }

    void start() { dispatch(); }

private:
    static constexpr int kMaxConcurrent = 3;
    struct Task
    {
        qsizetype part = 0;
        qsizetype chunk = 0;
    };

    void abortActive()
    {
        ++attempt_;
        for (const auto& reply : std::as_const(activeReplies_)) {
            if (!reply) continue;
            disconnect(reply, nullptr, this, nullptr);
            if (reply->isRunning()) reply->abort();
        }
        activeReplies_.clear();
    }

    void resetAttempt(bool useMemory)
    {
        abortActive();
        memory_ = useMemory;
        nextTask_ = 0;
        completedTasks_ = 0;
        probed_ = useMemory;
        for (auto& pieces : translatedPieces_) {
            for (auto& piece : pieces) piece.clear();
        }
        const int extra = qMax(0, int(tasks_.size()) - 1);
        const int totalTimeout = useMemory ? qMin(30000, 12000 + extra * 2000)
                                           : qMin(20000, 5000 + extra * 1500);
        deadline_.setRemainingTime(totalTimeout, Qt::PreciseTimer);
    }

    void dispatch()
    {
        if (completedTasks_ == tasks_.size()) {
            finish(assembleOutput(), {});
            return;
        }
        const int limit = probed_ ? kMaxConcurrent : 1;
        while (activeReplies_.size() < limit && nextTask_ < tasks_.size()) {
            const auto remaining = deadline_.remainingTime();
            if (remaining <= 0) {
                failed({{}, 0, false, true});
                return;
            }
            const qsizetype taskIndex = nextTask_++;
            const auto task = tasks_.at(taskIndex);
            const auto trimmed = QStringView(chunks_.at(task.part).at(task.chunk)).trimmed();

            QUrl url(memory_ ? QStringLiteral("https://api.mymemory.translated.net/get")
                             : QStringLiteral("https://translate.googleapis.com/translate_a/single"));
            QByteArray encoded = "q=" + QUrl::toPercentEncoding(trimmed.toString());
            if (memory_) {
                encoded += "&langpair=" + QUrl::toPercentEncoding(webLanguage(source_) + u'|' + target_);
            } else {
                encoded += "&client=gtx&sl=" + QUrl::toPercentEncoding(webLanguage(source_))
                    + "&tl=" + QUrl::toPercentEncoding(target_) + "&dt=t";
            }
            url.setQuery(QString::fromLatin1(encoded), QUrl::StrictMode);
            const int perRequestCap = memory_ ? 12000 : 5000;
            const int timeout = qMin(perRequestCap, int(remaining));
            const quint64 currentAttempt = attempt_;
            const QPointer<OnlineTranslation> guard(this);
            auto* reply = send(network_, *this, QNetworkRequest(url), {}, timeout, [this, task, currentAttempt](NetworkResult response) {
                if (currentAttempt != attempt_) return;
                activeReplies_.removeIf([](const QPointer<QNetworkReply>& candidate) {
                    return !candidate || candidate->isFinished();
                });
                const auto object = response.json.toObject();
                const auto text = memory_ ? object.value(QStringLiteral("responseData")).toObject()
                                                .value(QStringLiteral("translatedText")).toString().trimmed()
                                          : googleText(response.json);
                const bool valid = response.ok && !text.isEmpty()
                    && (!memory_ || (object.value(QStringLiteral("responseStatus")).toInt() == 200
                                     && !object.value(QStringLiteral("quotaFinished")).toBool()));
                if (!valid) {
                    failed(response);
                    return;
                }
                probed_ = true;
                translatedPieces_[task.part][task.chunk] = text;
                ++completedTasks_;
                dispatch();
            });
            if (guard && reply && !reply->isFinished()) activeReplies_.append(reply);
        }
    }

    QStringList assembleOutput() const
    {
        QStringList output;
        output.reserve(chunks_.size());
        for (qsizetype partIndex = 0; partIndex < chunks_.size(); ++partIndex) {
            QString assembled;
            const auto& originalChunks = chunks_.at(partIndex);
            const auto& pieces = translatedPieces_.at(partIndex);
            for (qsizetype chunkIndex = 0; chunkIndex < originalChunks.size(); ++chunkIndex) {
                const auto& original = originalChunks.at(chunkIndex);
                const auto core = QStringView(original).trimmed();
                if (core.isEmpty()) {
                    assembled += original;
                    continue;
                }
                const auto& text = pieces.at(chunkIndex);
                const auto leading = core.data() - original.constData();
                if (target_ != QStringLiteral("zh-CN") && target_ != QStringLiteral("zh-TW") && target_ != QStringLiteral("ja")
                    && leading == 0 && !assembled.isEmpty() && !assembled.back().isSpace()
                    && !text.isEmpty() && text.front().isLetterOrNumber()) {
                    assembled += u' ';
                }
                assembled += original.left(leading) + text + original.mid(leading + core.size());
            }
            output.append(std::move(assembled));
        }
        return output;
    }

    void failed(const NetworkResult& response)
    {
        abortActive();
        if (!memory_) {
            if (source_ == QStringLiteral("auto")) {
                QString all;
                for (const auto& part : chunks_) all += part.join(QString{}) + u'\n';
                source_ = detectedLanguage(all);
            }
            if (source_.isEmpty()) {
                finish({}, unknownSourceError, true);
                return;
            }
            // MyMemory needs distinct source and target languages.
            if (sameLanguage(source_, target_)) {
                QStringList original;
                for (const auto& part : chunks_) original.append(part.join(QString{}));
                finish(std::move(original), {});
                return;
            }
            resetAttempt(true);
            if (progress_) progress_(QStringLiteral("正在使用 MyMemory 翻译…"));
            dispatch();
            return;
        }
        const auto json = response.json.toObject();
        const bool quota = json.value(QStringLiteral("quotaFinished")).toBool()
            || json.value(QStringLiteral("responseStatus")).toInt() == 429 || response.status == 429;
        const auto error = quota ? QStringLiteral("MyMemory 翻译额度已用尽或请求受限。")
            : response.timedOut ? QStringLiteral("MyMemory 翻译超时，请重试。")
            : QStringLiteral("谷歌和 MyMemory 均未返回有效译文，请重试。");
        finish({}, error);
    }

    void finish(QStringList parts, QString error, bool needsSource = false)
    {
        abortActive();
        auto completed = std::move(completed_);
        deleteLater();
        completed(std::move(parts), std::move(error), needsSource);
    }

    QNetworkAccessManager& network_;
    QString source_;
    QString target_;
    Progress progress_;
    Done completed_;
    QList<QStringList> chunks_;
    QList<QStringList> translatedPieces_;
    QList<Task> tasks_;
    qsizetype nextTask_ = 0;
    qsizetype completedTasks_ = 0;
    bool memory_ = false;
    bool probed_ = false;
    quint64 attempt_ = 0;
    QDeadlineTimer deadline_;
    QList<QPointer<QNetworkReply>> activeReplies_;
};

} // namespace

void TranslationService::translateOnline(const QStringList& parts, const QString& source, const QString& target,
                                         Progress progress, std::function<void(Output)> finish)
{
    if (progress) progress(QStringLiteral("正在使用谷歌翻译…"));
    auto* job = new OnlineTranslation(requests_, *network_, parts, source,
        target, std::move(progress), [finish = std::move(finish)](QStringList result, QString error, bool needsSource) {
            auto text = result.join(QStringLiteral("\n\n"));
            finish({std::move(text), std::move(result), std::move(error), needsSource});
        });
    job->start();
}
