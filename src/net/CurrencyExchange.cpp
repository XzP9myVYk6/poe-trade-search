// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/CurrencyExchange.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimeZone>

namespace pts {
namespace {

constexpr qint64 kHourSeconds = 3600;
const QString kChaos = QStringLiteral("chaos");

QDateTime latestReportHour(const QDateTime& now)
{
    const qint64 seconds = now.toSecsSinceEpoch();
    return QDateTime::fromSecsSinceEpoch(seconds - seconds % kHourSeconds - kHourSeconds, QTimeZone::utc());
}

QString marketId(Game game, const QString& tradeId)
{
    static const QJsonObject ids = [] {
        QFile f(QStringLiteral(":/data/exchange-ids.json"));
        return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject{};
    }();
    const QString id = ids.value(gameKey(game)).toObject().value(tradeId).toString();
    return id.isEmpty() ? QString{} : QStringLiteral("Metadata/Items/") + id;
}

struct Pair {
    double currencyPerItem = 0;
    qint64 itemVolume = 0;
};

std::optional<Pair> tradedPair(const QJsonArray& markets, const QString& league, const QString& item,
                               const QString& currency)
{
    for (const auto& v : markets) {
        const QJsonObject market = v.toObject();
        if (market.value(QStringLiteral("league")).toString() != league)
            continue;
        const QJsonObject volumes = market.value(QStringLiteral("volume_traded")).toObject();
        const qint64 itemVolume = volumes.value(item).toInteger();
        const qint64 currencyVolume = volumes.value(currency).toInteger();
        if (itemVolume > 0 && currencyVolume > 0)
            return Pair{static_cast<double>(currencyVolume) / itemVolume, itemVolume};
    }
    return std::nullopt;
}

} // namespace

CurrencyExchange::CurrencyExchange(QObject* parent) : QObject(parent), m_network(new QNetworkAccessManager(this))
{
}

bool CurrencyExchange::supports(Game game, const QString& tradeId)
{
    return !tradeId.isEmpty() && tradeId != kChaos && !marketId(game, tradeId).isEmpty();
}

std::optional<CurrencyExchange::Snapshot> CurrencyExchange::Snapshot::parse(const QDateTime& hour,
                                                                            const QByteArray& body)
{
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    const QJsonValue markets = root.value(QStringLiteral("markets"));
    const qint64 next = root.value(QStringLiteral("next_change_id")).toInteger();
    if (!markets.isArray() || next <= hour.toSecsSinceEpoch())
        return std::nullopt;
    return Snapshot{hour, markets.toArray()};
}

std::optional<CurrencyExchange::Quote> CurrencyExchange::Snapshot::quote(Game game, const QString& league,
                                                                        const QString& tradeId) const
{
    const QString item = marketId(game, tradeId);
    const QString chaos = marketId(game, kChaos);
    if (item.isEmpty() || chaos.isEmpty() || item == chaos || league.isEmpty())
        return std::nullopt;

    if (const auto direct = tradedPair(markets, league, item, chaos))
        return Quote{direct->currencyPerItem, direct->itemVolume, hour, false};

    // 같은 리그·시간의 거래량으로만 환산. 거래가 없거나 환산할 수 없으면 웹 매물로 넘어감.
    for (const QString& bridge : {QStringLiteral("divine"), QStringLiteral("exalted")}) {
        const QString id = marketId(game, bridge);
        if (id.isEmpty() || id == item)
            continue;
        const auto itemPair = tradedPair(markets, league, item, id);
        const auto rate = tradedPair(markets, league, id, chaos);
        if (itemPair && rate)
            return Quote{itemPair->currencyPerItem * rate->currencyPerItem, itemPair->itemVolume, hour, true};
    }
    return std::nullopt;
}

CurrencyExchange::Status CurrencyExchange::ensureLatest(Game game)
{
    Cache& cache = m_cache[gi(game)];
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const QDateTime hour = latestReportHour(now);
    if (cache.snapshot && cache.snapshot->hour == hour)
        return Status::Ready;
    if (cache.loading)
        return Status::Loading;
    if (cache.requestedHour == hour && now < cache.retryAt)
        return Status::Unavailable;

    cache.loading = true;
    cache.requestedHour = hour;
    QNetworkRequest request{QUrl(QStringLiteral("https://web.poecdn.com/api/currency-exchange/%1%2")
                                     .arg(game == Game::Poe2 ? QStringLiteral("poe2/") : QString(),
                                          QString::number(hour.toSecsSinceEpoch())))};
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("PoeTradeSearch/%1 (https://github.com/%2)")
                          .arg(QStringLiteral(PTS_VERSION), QStringLiteral(PTS_HOMEPAGE_REPO)));
    request.setRawHeader("Accept", "application/json");
    request.setTransferTimeout(6000);
    QNetworkReply* reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, game, hour, reply]() {
        Cache& state = m_cache[gi(game)];
        if (reply->error() == QNetworkReply::NoError)
            state.snapshot = Snapshot::parse(hour, reply->readAll());
        const int retry = reply->rawHeader("Retry-After").toInt();
        state.retryAt = QDateTime::currentDateTimeUtc().addSecs(qMax(60, retry));
        state.loading = false;
        reply->deleteLater();
        emit finished(game);
    });
    return Status::Loading;
}

std::optional<CurrencyExchange::Quote> CurrencyExchange::quote(Game game, const QString& league,
                                                              const QString& tradeId) const
{
    const auto& snapshot = m_cache[gi(game)].snapshot;
    if (!snapshot || snapshot->hour != latestReportHour(QDateTime::currentDateTimeUtc()))
        return std::nullopt;
    return snapshot->quote(game, league, tradeId);
}

} // namespace pts
