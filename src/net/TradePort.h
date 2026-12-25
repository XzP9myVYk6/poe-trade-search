// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/PriceSummary.h"
#include "core/Types.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>
#include <functional>

namespace pts {

// 시세 조회가 쓰는 거래소 고수준 동작만 모은 좁은 이음매.
// 실제 구현은 TradeClient (레이트 리밋 큐), 테스트는 메모리 가짜 구현.
class TradePort {
public:
    struct SearchResult {
        QString id;
        QStringList ids;
        int total = 0;
        QString error;
        bool tooComplex = false;
        bool invalidQuery = false; // 400 code 2 "Invalid query": 끝난 리그로 검색해도 이렇게 옴
        bool unreachable = false;  // 서버 응답 없음 (5xx, 연결 실패·시간 초과)
        bool rateLimited = false;
    };
    struct PriceProgress {
        QVector<Listing> listings; // 이번에 새로 받은 것
        SearchResult search; // 완료 응답에서 이어서 불러올 검색 결과
        int fetched = 0;
        int requested = 0;
        int total = 0;
    };
    struct ExchangeResult {
        QString id;
        QVector<Listing> listings;
        int total = 0;
        QString error;
        bool rateLimited = false;
    };
    using ProgressFn = std::function<void(const PriceProgress&)>;
    using PriceDoneFn = std::function<void(const PriceProgress& all, const QString& error)>;
    using ListingsFn = std::function<void(const QVector<Listing>&, const QString&)>;
    using ExchangeFn = std::function<void(const ExchangeResult&)>;
    using ThrottleFn = std::function<void(int waitSeconds)>;

    virtual ~TradePort() = default;

    // token: cancel() 로 한 번에 취소할 묶음 번호 (취소된 묶음의 콜백은 부르지 않음)
    virtual quint64 newToken() = 0;
    virtual void cancel(quint64 token) = 0;
    // 검색 -> fetch(10개씩) 까지
    virtual void priceCheck(Game g, Lang server, const QString& league, const QJsonObject& query, int count,
                            ProgressFn progress, PriceDoneFn done, quint64 token) = 0;
    virtual void fetchListings(Game g, Lang server, const QString& searchId, const QStringList& ids, ListingsFn done,
                               quint64 token) = 0;
    virtual void exchange(Game g, Lang server, const QString& league, const QString& have, const QString& want,
                          ExchangeFn cb, quint64 token = 0) = 0;
    // 요청 제한으로 오래(1.5초 넘게) 기다릴 때 알림. 하나만 등록 (빈 함수면 해제)
    virtual void setThrottleListener(ThrottleFn fn) = 0;

protected:
    TradePort() = default;
    TradePort(const TradePort&) = default;
    TradePort& operator=(const TradePort&) = default;
};

} // namespace pts
