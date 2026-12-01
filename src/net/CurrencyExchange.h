// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Types.h"

#include <QDateTime>
#include <QJsonArray>
#include <QObject>
#include <array>
#include <optional>

class QNetworkAccessManager;

namespace pts {

// GGG 화폐거래소 시간별 체결 집계. 웹 매물 조회와 별개의 데이터.
class CurrencyExchange : public QObject {
    Q_OBJECT
public:
    enum class Status { Loading, Ready, Unavailable };
    struct Quote {
        double chaos = 0;
        qint64 volume = 0;
        QDateTime hour;
        bool converted = false;
    };
    struct Snapshot {
        QDateTime hour;
        QJsonArray markets;

        static std::optional<Snapshot> parse(const QDateTime& hour, const QByteArray& body);
        std::optional<Quote> quote(Game game, const QString& league, const QString& tradeId) const;
    };

    explicit CurrencyExchange(QObject* parent = nullptr);

    static bool supports(Game game, const QString& tradeId);
    Status ensureLatest(Game game);
    std::optional<Quote> quote(Game game, const QString& league, const QString& tradeId) const;

signals:
    void finished(pts::Game game);

private:
    struct Cache {
        std::optional<Snapshot> snapshot;
        QDateTime requestedHour;
        QDateTime retryAt;
        bool loading = false;
    };

    QNetworkAccessManager* m_network;
    std::array<Cache, 2> m_cache;
};

} // namespace pts
