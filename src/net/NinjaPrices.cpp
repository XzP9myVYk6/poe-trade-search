// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/NinjaPrices.h"

#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrlQuery>

namespace pts {
namespace {
constexpr qint64 kFreshSeconds = 15 * 60;
constexpr qint64 kRetrySeconds = 60;

bool isFresh(const std::optional<NinjaPrices::Overview>& data, const QDateTime& fetchedAt, const QDateTime& now)
{
    return data.has_value() && fetchedAt.isValid() && fetchedAt.secsTo(now) < kFreshSeconds;
}
} // namespace

QStringList NinjaPrices::typesForGroup(const QString& group)
{
    if (group.isEmpty())
        return {};
    if (group == QStringLiteral("Expedition"))
        return {QStringLiteral("Expedition"), QStringLiteral("Ritual"), QStringLiteral("Runes"), QStringLiteral("Idols")};
    if (group == QStringLiteral("Vaal"))
        return {QStringLiteral("Currency"), QStringLiteral("SoulCores")};
    if (group == QStringLiteral("Ritual"))
        return {QStringLiteral("Ritual"), QStringLiteral("Idols"), QStringLiteral("Fragments"), QStringLiteral("SoulCores")};
    if (group == QStringLiteral("Delirium"))
        return {QStringLiteral("Delirium"), QStringLiteral("Fragments")};
    return {group};
}

QStringList NinjaPrices::expandTypes(const QStringList& groups)
{
    QStringList out;
    for (const QString& group : groups) {
        for (const QString& type : typesForGroup(group)) {
            if (!out.contains(type))
                out << type;
        }
    }
    return out;
}

std::optional<NinjaPrices::Overview> NinjaPrices::parse(const QByteArray& body)
{
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    const QJsonValue lines = root.value(QStringLiteral("lines"));
    if (!lines.isArray())
        return std::nullopt;
    Overview o;
    const QJsonObject core = root.value(QStringLiteral("core")).toObject();
    const QJsonObject rates = core.value(QStringLiteral("rates")).toObject();
    // 기준(primary) 화폐가 신성이 아니면 값 단위를 모르므로 버림
    if (core.value(QStringLiteral("primary")).toString(QStringLiteral("divine")) != QStringLiteral("divine"))
        return std::nullopt;
    o.exaltedPerDivine = rates.value(QStringLiteral("exalted")).toDouble();
    o.chaosPerDivine = rates.value(QStringLiteral("chaos")).toDouble();
    for (const auto& v : lines.toArray()) {
        const QJsonObject line = v.toObject();
        const QString id = line.value(QStringLiteral("id")).toString();
        const double value = line.value(QStringLiteral("primaryValue")).toDouble();
        if (!id.isEmpty() && value > 0)
            o.divine.insert(id, value);
    }
    o.divine.insert(QStringLiteral("divine"), 1.0);
    return o;
}

NinjaPrices::NinjaPrices(QObject* parent) : QObject(parent), m_network(new QNetworkAccessManager(this))
{
}

void NinjaPrices::fetch(const QString& league, const QStringList& groups)
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (const QString& type : expandTypes(groups)) {
        if (type.isEmpty() || league.isEmpty())
            continue;
        Entry& e = m_cache[key(league, type)];
        if (e.loading || isFresh(e.data, e.fetchedAt, now) || (e.retryAt.isValid() && now < e.retryAt))
            continue;
        e.loading = true;
        QUrl url(QStringLiteral("https://poe.ninja/poe2/api/economy/exchange/current/overview"));
        QUrlQuery q;
        q.addQueryItem(QStringLiteral("league"), league);
        q.addQueryItem(QStringLiteral("type"), type);
        url.setQuery(q);
        QNetworkRequest request(url);
        request.setHeader(QNetworkRequest::UserAgentHeader,
                          QStringLiteral("PoeTradeSearch/%1 (https://github.com/%2)")
                              .arg(QStringLiteral(PTS_VERSION), QStringLiteral(PTS_HOMEPAGE_REPO)));
        request.setRawHeader("Accept", "application/json");
        request.setTransferTimeout(8000);
        QNetworkReply* reply = m_network->get(request);
        const QString k = key(league, type);
        connect(reply, &QNetworkReply::finished, this, [this, k, reply]() {
            Entry& state = m_cache[k];
            state.loading = false;
            const QDateTime finishedAt = QDateTime::currentDateTimeUtc();
            std::optional<Overview> parsed;
            if (reply->error() == QNetworkReply::NoError)
                parsed = parse(reply->readAll());
            if (parsed) {
                state.data = std::move(parsed);
                state.fetchedAt = finishedAt;
                state.retryAt = {};
                state.lastFailed = false;
            } else {
                qWarning().noquote() << "poe.ninja fetch failed:" << k << reply->errorString();
                if (!isFresh(state.data, state.fetchedAt, finishedAt))
                    state.data.reset();
                state.retryAt = finishedAt.addSecs(kRetrySeconds);
                state.lastFailed = true;
            }
            reply->deleteLater();
            emit updated();
        });
    }
}

bool NinjaPrices::isLoading(const QString& league, const QStringList& groups) const
{
    for (const QString& type : expandTypes(groups)) {
        const auto it = m_cache.constFind(key(league, type));
        if (it != m_cache.constEnd() && it->loading)
            return true;
    }
    return false;
}

std::optional<double> NinjaPrices::divine(const QString& league, const QString& group, const QString& id,
                                          const QDateTime& now) const
{
    if (league.isEmpty() || id.isEmpty())
        return std::nullopt;
    const QDateTime ts = now.isValid() ? now : QDateTime::currentDateTimeUtc();
    auto lookup = [&](const QString& type) -> std::optional<double> {
        const auto it = m_cache.constFind(key(league, type));
        if (it == m_cache.constEnd() || !isFresh(it->data, it->fetchedAt, ts))
            return std::nullopt;
        const auto v = it->data->divine.constFind(id);
        return v == it->data->divine.constEnd() ? std::nullopt : std::optional<double>(*v);
    };
    for (const QString& type : typesForGroup(group)) {
        if (auto v = lookup(type))
            return v;
    }
    const QString prefix = league + QLatin1Char('|');
    std::optional<double> found;
    QDateTime latest;
    for (auto it = m_cache.constBegin(); it != m_cache.constEnd(); ++it) {
        if (!it.key().startsWith(prefix) || !isFresh(it->data, it->fetchedAt, ts))
            continue;
        const auto v = it->data->divine.constFind(id);
        if (v != it->data->divine.constEnd() && (!latest.isValid() || it->fetchedAt > latest)) {
            latest = it->fetchedAt;
            found = *v;
        }
    }
    return found;
}

double NinjaPrices::exaltedPerDivine(const QString& league, const QDateTime& now) const
{
    const QDateTime ts = now.isValid() ? now : QDateTime::currentDateTimeUtc();
    const QString prefix = league + QLatin1Char('|');
    double best = 0;
    QDateTime latest;
    for (auto it = m_cache.constBegin(); it != m_cache.constEnd(); ++it) {
        if (it.key().startsWith(prefix) && isFresh(it->data, it->fetchedAt, ts) && it->data->exaltedPerDivine > 0
            && (!latest.isValid() || it->fetchedAt > latest)) {
            latest = it->fetchedAt;
            best = it->data->exaltedPerDivine;
        }
    }
    return best;
}

std::optional<QDateTime> NinjaPrices::fetchedAt(const QString& league, const QStringList& groups,
                                                const QDateTime& now) const
{
    if (league.isEmpty())
        return std::nullopt;
    const QDateTime ts = now.isValid() ? now : QDateTime::currentDateTimeUtc();
    std::optional<QDateTime> oldest;
    for (const QString& type : expandTypes(groups)) {
        const auto it = m_cache.constFind(key(league, type));
        if (it == m_cache.constEnd() || !isFresh(it->data, it->fetchedAt, ts))
            continue;
        if (!oldest || it->fetchedAt < *oldest)
            oldest = it->fetchedAt;
    }
    return oldest;
}

bool NinjaPrices::hasError(const QString& league, const QStringList& groups, const QDateTime& now) const
{
    if (league.isEmpty())
        return false;
    const QDateTime ts = now.isValid() ? now : QDateTime::currentDateTimeUtc();
    for (const QString& type : expandTypes(groups)) {
        const auto it = m_cache.constFind(key(league, type));
        if (it != m_cache.constEnd() && it->lastFailed && !isFresh(it->data, it->fetchedAt, ts))
            return true;
    }
    return false;
}

void NinjaPrices::seedCache(const QString& league, const QString& type, Overview overview, const QDateTime& fetchedAt)
{
    Entry& e = m_cache[key(league, type)];
    e.data = std::move(overview);
    e.fetchedAt = fetchedAt;
    e.retryAt = {};
    e.loading = false;
    e.lastFailed = false;
}

void NinjaPrices::seedFailure(const QString& league, const QString& type, const QDateTime& now)
{
    const QDateTime ts = now.isValid() ? now : QDateTime::currentDateTimeUtc();
    Entry& e = m_cache[key(league, type)];
    e.loading = false;
    e.lastFailed = true;
    if (!isFresh(e.data, e.fetchedAt, ts))
        e.data.reset();
    e.retryAt = ts.addSecs(kRetrySeconds);
}

} // namespace pts
