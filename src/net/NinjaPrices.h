// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QStringList>
#include <optional>

class QNetworkAccessManager;

namespace pts {

// poe.ninja PoE2 일괄 교환 시세 (economy/exchange/current/overview). 탐험 보상 OCR 목록처럼
// 여러 아이템 값을 한 번에 보여줄 때만 씀 (거래소 요청 제한을 안 씀). 리그+종류별 15분 캐시
class NinjaPrices : public QObject {
    Q_OBJECT
public:
    struct Overview {
        QHash<QString, double> divine; // static id -> 신성 오브 기준 값
        double exaltedPerDivine = 0;
        double chaosPerDivine = 0;
    };
    static std::optional<Overview> parse(const QByteArray& body);

    explicit NinjaPrices(QObject* parent = nullptr);

    // type = static 그룹 id ("Currency", "Verisium", "Runes", "Expedition" ...). 캐시가 새로우면 요청 안 함
    void fetch(const QString& league, const QStringList& types);
    bool isLoading(const QString& league, const QStringList& types) const;
    std::optional<double> divine(const QString& league, const QString& type, const QString& id) const;
    double exaltedPerDivine(const QString& league) const; // 모르면 0

signals:
    void updated();

private:
    struct Entry {
        std::optional<Overview> data;
        QDateTime fetchedAt;
        QDateTime retryAt;
        bool loading = false;
    };
    static QString key(const QString& league, const QString& type) { return league + QLatin1Char('|') + type; }

    QNetworkAccessManager* m_network;
    QHash<QString, Entry> m_cache;
};

} // namespace pts
