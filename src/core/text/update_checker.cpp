#include "update_checker.h"
#include "http_url.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>

#include <memory>
#include <utility>

namespace {

constexpr qint64 kMaxReleasePayloadBytes = 512 * 1024;

QList<int> parseVersionParts(QString raw)
{
    raw = raw.trimmed();
    if (raw.startsWith(u'v', Qt::CaseInsensitive)) raw.remove(0, 1);
    const int suffix = raw.indexOf(QRegularExpression(QStringLiteral("[-+\\s]")));
    if (suffix >= 0) raw = raw.left(suffix);
    QList<int> parts;
    for (const auto& token : raw.split(u'.', Qt::SkipEmptyParts)) {
        bool ok = false;
        const int value = token.toInt(&ok);
        if (!ok) break;
        parts.append(value);
    }
    while (parts.size() < 3) parts.append(0);
    return parts;
}

bool isAllowedEndpoint(const QUrl& url)
{
    const auto safe = safeHttpUrl(url.toString());
    if (!safe.isValid()) return false;
    const QString scheme = safe.scheme().toLower();
    if (scheme == QLatin1String("https")) return true;
    const QString host = safe.host().toLower();
    return host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost") || host == QLatin1String("::1");
}

} // namespace

UpdateChecker::UpdateChecker(QObject* parent)
    : QObject(parent), network_(new QNetworkAccessManager(this))
{
}

UpdateChecker::UpdateChecker(QNetworkAccessManager& network, QObject* parent)
    : QObject(parent), network_(&network)
{
}

QUrl UpdateChecker::defaultEndpoint()
{
    return QUrl(QStringLiteral("https://api.github.com/repos/zhang1253778/Zi-Snap/releases/latest"));
}

QUrl UpdateChecker::releasesPageUrl()
{
    return QUrl(QStringLiteral("https://github.com/zhang1253778/Zi-Snap/releases"));
}

bool UpdateChecker::isSafeReleaseUrl(const QUrl& url)
{
    const auto safe = safeHttpUrl(url.toString());
    if (!safe.isValid()) return false;
    if (safe.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) != 0) return false;
    if (safe.host().compare(QLatin1String("github.com"), Qt::CaseInsensitive) != 0) return false;
    const QString path = safe.path();
    return path.startsWith(QStringLiteral("/zhang1253778/Zi-Snap/"), Qt::CaseInsensitive)
        || path.compare(QStringLiteral("/zhang1253778/Zi-Snap"), Qt::CaseInsensitive) == 0;
}

bool UpdateChecker::isNewerVersion(const QString& current, const QString& remote)
{
    if (remote.trimmed().isEmpty()) return false;
    const auto cur = parseVersionParts(current);
    const auto rem = parseVersionParts(remote);
    const qsizetype count = qMax(cur.size(), rem.size());
    for (qsizetype i = 0; i < count; ++i) {
        const int c = i < cur.size() ? cur[i] : 0;
        const int r = i < rem.size() ? rem[i] : 0;
        if (r != c) return r > c;
    }
    return false;
}

UpdateChecker::ReleaseInfo UpdateChecker::parseReleaseJson(const QByteArray& payload, const QString& currentVersion)
{
    QJsonParseError parseError;
    const auto doc = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return {.error = QStringLiteral("更新信息解析失败。")};
    }
    const auto obj = doc.object();
    QString tag = obj.value(QStringLiteral("tag_name")).toString().trimmed();
    if (tag.isEmpty()) tag = obj.value(QStringLiteral("name")).toString().trimmed();
    if (tag.isEmpty()) {
        return {.error = QStringLiteral("未检测到正式发布版本。")};
    }
    QString cleanVersion = tag;
    if (cleanVersion.startsWith(u'v', Qt::CaseInsensitive)) cleanVersion.remove(0, 1);
    const QString rawUrl = obj.value(QStringLiteral("html_url")).toString().trimmed();
    const QUrl parsedUrl(rawUrl);
    const QString safeUrl = isSafeReleaseUrl(parsedUrl) ? parsedUrl.toString() : releasesPageUrl().toString();
    const QString notes = obj.value(QStringLiteral("body")).toString().trimmed();
    return {
        .version = cleanVersion,
        .url = safeUrl,
        .notes = notes,
        .hasUpdate = isNewerVersion(currentVersion, cleanVersion),
    };
}

void UpdateChecker::checkLatest(const QString& currentVersion, Completed completed, const QUrl& endpoint)
{
    if (!isAllowedEndpoint(endpoint)) {
        if (completed) completed({.error = QStringLiteral("拒绝访问不安全的更新地址。")});
        return;
    }

    QNetworkRequest request(endpoint);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setMaximumRedirectsAllowed(5);
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("User-Agent", "Zi-Snap");
    request.setTransferTimeout(10000);

    QPointer<UpdateChecker> guard(this);
    auto* reply = network_->get(request);
    auto body = std::make_shared<QByteArray>();
    auto oversized = std::make_shared<bool>(false);
    connect(reply, &QNetworkReply::readyRead, this, [reply, body, oversized] {
        if (*oversized) return;
        const QByteArray chunk = reply->readAll();
        if (body->size() + chunk.size() > kMaxReleasePayloadBytes) {
            *oversized = true;
            reply->abort();
            return;
        }
        body->append(chunk);
    });
    connect(reply, &QNetworkReply::finished, this, [guard, reply, body, oversized, currentVersion, completed = std::move(completed)]() mutable {
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto netError = reply->error();
        if (!*oversized) {
            const QByteArray tail = reply->readAll();
            if (body->size() + tail.size() > kMaxReleasePayloadBytes) *oversized = true;
            else body->append(tail);
        }
        reply->deleteLater();
        if (!guard || !completed) return;
        if (*oversized) {
            completed({.error = QStringLiteral("更新响应体积异常，请稍后重试或手动打开发布页。")});
            return;
        }
        if (netError != QNetworkReply::NoError) {
            completed({.error = status == 404
                ? QStringLiteral("仓库暂无正式 Release 发布。")
                : QStringLiteral("无法连接更新服务，请稍后重试或手动打开发布页。")});
            return;
        }
        completed(parseReleaseJson(*body, currentVersion));
    });
}
