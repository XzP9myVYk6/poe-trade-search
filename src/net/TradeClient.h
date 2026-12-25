// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/PriceSummary.h"
#include "core/Types.h"
#include "net/RateLimiter.h"
#include "net/TradePort.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QQueue>
#include <QTimer>
#include <QUrl>
#include <functional>
#include <memory>
#include <optional>

class QNetworkAccessManager;
class QNetworkReply;

namespace pts {

// 거래소 API 클라이언트. 요청은 한 줄로 세워서 레이트 리밋 지키며 하나씩 보냄.
class TradeClient : public QObject, public TradePort {
    Q_OBJECT
public:
    using Policy = RateLimiter::Policy;
    struct HttpCacheHeaders {
        QString etag;
        QString lastModified;
    };
    using RawCallback = std::function<void(int status, const QByteArray& body, const QString& error)>;
    using ConditionalCallback =
        std::function<void(int status, const QByteArray& body, const HttpCacheHeaders& headers, const QString& error)>;

    explicit TradeClient(QObject* parent = nullptr);

    void setTimeoutSec(int s) { m_timeoutSec = s; }
    void setUserAgent(const QString& ua) { m_userAgent = ua; }

    // token: cancel() 로 한 번에 취소할 묶음 번호
    quint64 newToken() override { return ++m_lastToken; }
    void cancel(quint64 token) override;

    void get(Policy p, const QUrl& url, RawCallback cb, quint64 token = 0);
    // If-None-Match / If-Modified-Since 조건부 GET (304 Not Modified 지원)
    void getConditional(Policy p, const QUrl& url, const HttpCacheHeaders& cache, ConditionalCallback cb,
                        quint64 token = 0);
    void post(Policy p, const QUrl& url, const QByteArray& json, RawCallback cb, quint64 token = 0);

    // ---- 고수준
    // SearchResult / PriceProgress / ExchangeResult 는 TradePort 에 있음
    static SearchResult parseSearchReply(int status, const QByteArray& data, const QString& error);
    // 거래소 JSON 오류가 없는 실패 응답의 문구. HTTP/2 는 사유 문구가 없어 Qt 문구("server replied: ")만으론
    // 원인을 알 수 없으므로 상태 코드와 본문 요약(HTML 이면 <title>)을 붙임. status 0(연결 실패)은 Qt 문구 그대로
    static QString httpErrorText(int status, const QByteArray& body, const QString& qtError);

    // ---- 카카오 거래소 장애 대응
    // 카카오가 5xx(524 같은 Cloudflare 오류 포함)나 연결 실패·시간 초과로 실패하면 kDownMs 동안 '응답 없음'으로 보고
    // 그동안 카카오 요청은 네트워크로 보내지 않고 바로 실패시킴. 앱은 이때 글로벌(GGG)로 검색함.
    // GGG 는 갈 곳이 없으니 추적하지 않음 (인터넷이 잠깐 끊겨도 5분씩 막히지 않게)
    static constexpr qint64 kDownMs = 5 * 60 * 1000;
    static constexpr int kKakaoTimeoutSec = 5; // 카카오는 응답 없이 이 이상 기다리지 않음 (설정 대기 시간이 더 길어도)
    static std::optional<Lang> serverOf(const QUrl& url); // 거래소 호스트가 아니면 nullopt
    static bool indicatesServerDown(int status) { return status == 0 || status >= 500; }
    bool isServerDown(Lang server) const;
    void markServerDown(Lang server);
    void search(Game g, Lang server, const QString& league, const QJsonObject& query,
                std::function<void(const SearchResult&)> cb, quint64 token = 0);

    // 검색 -> fetch(10개씩) 까지
    void priceCheck(Game g, Lang server, const QString& league, const QJsonObject& query, int count,
                    ProgressFn progress, PriceDoneFn done, quint64 token) override;
    void fetchListings(Game g, Lang server, const QString& searchId, const QStringList& ids, ListingsFn done,
                       quint64 token) override;
    // fetch 응답의 result 배열 -> Listing 목록 (툴팁용 아이템 요약 포함)
    static QVector<Listing> parseFetchListings(const QJsonArray& res);

    static ExchangeResult parseExchangeReply(const QByteArray& data);
    static QJsonObject exchangeQuery(const QString& have, const QString& want);
    void exchange(Game g, Lang server, const QString& league, const QString& have, const QString& want,
                  ExchangeFn cb, quint64 token = 0) override;
    void setThrottleListener(ThrottleFn fn) override { m_throttleListener = std::move(fn); }

    qint64 waitMs(Policy p) const;
    RateLimiter::Status rateLimitStatus(Policy p) const;

signals:
    void throttled(int waitSeconds);
    void rateLimitChanged();
    void serverUnavailable(pts::Lang server); // 응답 없음으로 바뀐 순간 한 번

private:
    struct Job {
        Policy policy;
        QUrl url;
        QByteArray body;
        bool isPost = false;
        HttpCacheHeaders ifMatch;
        RawCallback cb;
        ConditionalCallback condCb;
        quint64 token = 0;
    };
    void pump();
    void start(const Job& j);
    void divertDownJobs();
    void flushFailed();
    void fetchFirstPricePage(Game g, Lang server, const std::shared_ptr<PriceProgress>& all,
                             ProgressFn progress, PriceDoneFn done, quint64 token);

    QNetworkAccessManager* m_nam;
    RateLimiter m_limiter;
    QQueue<Job> m_queue;
    QQueue<Job> m_failed; // 응답 없는 서버로 가던 요청 (다음 이벤트 루프에서 실패 콜백)
    QTimer m_failTimer;
    qint64 m_kakaoDownUntil = 0;
    QPointer<QNetworkReply> m_running;
    Job m_runningJob;
    QTimer m_timer;
    int m_timeoutSec = 10;
    QString m_userAgent;
    quint64 m_lastToken = 0;
    ThrottleFn m_throttleListener;
};

} // namespace pts
