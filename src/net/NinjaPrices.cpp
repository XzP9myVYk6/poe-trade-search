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
} // namespace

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

void NinjaPrices::fetch(const QString& league, const QStringList& types)
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (const QString& type : types) {
        if (type.isEmpty() || league.isEmpty())
            continue;
        Entry& e = m_cache[key(league, type)];
        if (e.loading || (e.data && e.fetchedAt.secsTo(now) < kFreshSeconds) || (e.retryAt.isValid() && now < e.retryAt))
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
            std::optional<Overview> parsed;
            if (reply->error() == QNetworkReply::NoError)
                parsed = parse(reply->readAll());
            if (parsed) {
                state.data = std::move(parsed);
                state.fetchedAt = QDateTime::currentDateTimeUtc();
                state.retryAt = {};
            } else {
                qWarning().noquote() << "poe.ninja fetch failed:" << k << reply->errorString();
                state.retryAt = QDateTime::currentDateTimeUtc().addSecs(kRetrySeconds);
            }
            reply->deleteLater();
            emit updated();
        });
    }
}

bool NinjaPrices::isLoading(const QString& league, const QStringList& types) const
{
    for (const QString& type : types) {
        const auto it = m_cache.constFind(key(league, type));
        if (it != m_cache.constEnd() && it->loading)
            return true;
    }
    return false;
}

std::optional<double> NinjaPrices::divine(const QString& league, const QString& type, const QString& id) const
{
    const auto it = m_cache.constFind(key(league, type));
    if (it == m_cache.constEnd() || !it->data)
        return std::nullopt;
    const auto v = it->data->divine.constFind(id);
    return v == it->data->divine.constEnd() ? std::nullopt : std::optional<double>(*v);
}

double NinjaPrices::exaltedPerDivine(const QString& league) const
{
    for (auto it = m_cache.constBegin(); it != m_cache.constEnd(); ++it) {
        if (it->data && it->data->exaltedPerDivine > 0 && it.key().startsWith(league + QLatin1Char('|')))
            return it->data->exaltedPerDivine;
    }
    return 0;
}

} // namespace pts
