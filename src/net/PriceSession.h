// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/ItemParser.h"
#include "core/PriceEstimate.h"
#include "core/PriceSummary.h"
#include "core/Types.h"
#include "net/TradePort.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>
#include <functional>
#include <optional>
#include <variant>

namespace pts {

// 시세 표 한 줄 (문자열 목록 대신 값 타입). 열 순서는 Column 과 같음
struct PriceRow {
    enum Column { Price, Conversion, Ilvl, Quality, Dps, Kind, Ago, Account, ColumnCount };

    QString priceText;      // "10 카오스"
    QString conversionText; // 환산 ("0.05 디바인", 같은 단위면 빈 문자열)
    QString ilvlText;
    QString qualityText;
    QString dpsText;
    QString kindText; // "일반" / "교환"
    QString agoText;  // "5분 전" (×N 묶을 때 빼는 칸)
    QString account;
    QString tooltip;
    double amount = 0; // 반올림 전 가격 (가격 노트 복사, ×N 묶기)
    QString currency;  // 거래소 화폐 id
    bool dim = false;  // 미끼(교환) / 오래된 매물(일반)
    int online = -1;   // 0 오프라인 / 1 온라인 / 2 자리비움, -1 모름
    bool isExchange = false;

    QStringList cells() const
    {
        return {priceText, conversionText, ilvlText, qualityText, dpsText, kindText, agoText, account};
    }
};

// 시세 표 열 보이기. 머리글/순서는 PriceRow::Column 고정
struct PriceColumns {
    bool conversion = true;
    bool ilvl = true;
    bool quality = false; // 퀄 열은 안 씀 (사용자 결정)
    bool dps = true;
    bool kind = true;

    static QStringList headers()
    {
        return {QStringLiteral("가격"), QStringLiteral("환산"), QStringLiteral("ilvl"), QStringLiteral("퀄"),
                QStringLiteral("DPS"),  QStringLiteral("구분"), QStringLiteral("등록"), QStringLiteral("판매자")};
    }
    QVector<int> hidden() const
    {
        QVector<int> h;
        if (!conversion)
            h << PriceRow::Conversion;
        if (!ilvl)
            h << PriceRow::Ilvl;
        if (!quality)
            h << PriceRow::Quality;
        if (!dps)
            h << PriceRow::Dps;
        if (!kind)
            h << PriceRow::Kind;
        return h;
    }
};

// 조회 완료 요약 (추정가 줄 + 건수 + 복사할 가격 노트)
struct PriceOutcome {
    QString summary;
    QString count; // "20/2379 검색 · 교환 12건"
    QString tooltip; // "분포: ..."
    PriceTag note;
    bool fellBack = false; // 즉시 구입 0건 -> 직접 거래 포함 재조회 결과
    int total = 0;
};

// "더 불러오기" 상태 줄
struct PricePageStatus {
    bool hasMore = false;
    int loaded = 0;
    int total = 0;
    QString message;
    int exchangeCount = -1;
    bool fellBack = false;
};

// 시세 조회 세션: 환율, 1분 결과 캐시, 교환+일반 조회, 추가 조회(페이지), 취소/초기화를 한곳에서.
// 위젯을 모름. 화면은 시그널로만 알림.
class PriceSession : public QObject {
    Q_OBJECT
public:
    using Clock = std::function<qint64()>;
    using NameFn = std::function<QString(Game, Lang, const QString& currencyId)>;

    struct Target {
        Game game = Game::Poe1;
        Lang server = Lang::En; // 환율·교환 서버
        QString league;
    };
    // 환율이 준비된 뒤 그 시점의 팝업 상태로 만드는 조회 내용
    struct Request {
        ParsedItem item;     // 열 결정, 아이콘 학습
        Lang lang = Lang::En; // 일반 검색 서버 (번역 결과에 따라 Target.server 와 다를 수 있음)
        QJsonObject query;
        QJsonObject fallbackQuery; // 1차 검색 결과가 0건일 때 재시도할 쿼리 (즉시 구입 0건 -> 직접 거래 포함)
        int count = 20;
        QString exchangeId; // 비면 교환 조회 안 함 (설정 꺼짐/교환 아이템 아님)
    };
    using RequestFn = std::function<std::optional<Request>()>;

    static constexpr qint64 kRatesFreshMs = 30 * 60 * 1000;
    static constexpr qint64 kRatesRetryMs = 60 * 1000;
    static constexpr qint64 kCacheMs = 60 * 1000;
    static constexpr int kPageSize = 10;

    explicit PriceSession(TradePort* port, QObject* parent = nullptr, Clock clock = {});

    void setNameFn(NameFn fn) { m_name = std::move(fn); }
    void setRefreshDelayMs(int ms) { m_refresh.setInterval(ms); }

    // ---- 환율 (거래소 일괄 교환 API, 30분 / 실패 시 60초 뒤 재시도, 주기 타이머 없음)
    void prefetchRates(const QVector<Target>& targets);
    void ensureRates(const Target& t, std::function<void()> then);
    Rates ratesFor(const Target& t) const;
    bool ratesLoading(const Target& t) const;

    // ---- 조회 수명
    // 새 조회. 앞 조회/추가 조회는 끊음. build 는 환율 준비 뒤 불림 (nullopt 면 조용히 멈춤)
    void startLookup(const Target& t, RequestFn build);
    void loadMore(); // 다음 10개
    void onNewItem(); // 새 아이템: 진행 중 조회와 페이지 상태 버림
    void onPopupHidden(); // 첫 조회 중이면 취소 안내, 추가 조회 중이면 멈춤
    void onFiltersChanged(bool autoRefresh, bool popupVisible);
    void reset(); // 리그/설정 변경: 전부 버림
    void stopRefresh() { m_refresh.stop(); }

    bool lookupActive() const { return m_lookupActive; }
    bool hasPages() const { return m_pages.has_value(); }
    bool pageLoading() const { return m_pages && m_pages->loading; }

signals:
    void busy(const QString& msg); // 새 조회 시작 (표 비움)
    void status(const QString& msg); // 진행 문구만
    void columns(const pts::PriceColumns& cols);
    void row(const pts::PriceRow& row);
    void done(const pts::PriceOutcome& outcome);
    void pageStatus(const pts::PricePageStatus& page);
    void idle(const QString& msg, const QString& detail = QString()); // detail: 오류 원문 (툴팁)
    void searchTooComplex(pts::Game game, pts::Lang server, const QString& league, const QJsonObject& query);
    // 거래소가 쿼리를 거절함 (끝난 리그일 수 있음 -> 앱이 리그 목록을 다시 확인)
    void searchRejected(pts::Game game, const QString& league);
    // 서버 응답 없음 (5xx·시간 초과). 카카오면 앱이 글로벌로 다시 조회
    void serverUnreachable(pts::Game game, pts::Lang server);
    void refreshDue(); // 조건 변경 자동 재조회 시각
    void currenciesNeeded(pts::Game g, pts::Lang l, const QStringList& ids); // 화폐 아이콘
    void listingsForIcon(const pts::ParsedItem& item, const QVector<pts::Listing>& listings);

private:
    struct RateState {
        Rates rates;
        bool loading = false;
        qint64 retryAfterMs = 0;
        QVector<std::function<void()>> waiters;
    };
    struct Pages {
        Game game = Game::Poe1;
        Lang server = Lang::En;
        Rates rates;
        TradePort::SearchResult search;
        int next = 0;
        int loaded = 0;
        int exchangeCount = -1;
        bool fellBack = false;
        bool loading = false;
    };
    struct Cached {
        qint64 at = 0;
        std::variant<TradePort::PriceProgress, TradePort::ExchangeResult> result;
    };
    struct ExchangePart {
        QString summary;
        double amount = 0;
        QString currency;
        int count = -1;
    };
    struct Run {
        quint64 token = 0;
        quint64 revision = 0;
        Target target;
        Request req;
        Rates rates;
        bool withExchange = false;
        bool fellBack = false;
    };

    static QString ratesKey(const Target& t);
    bool ratesFresh(const Rates& r) const;
    void cancelActive();
    bool current(const Run& run) const { return run.token == m_token && run.revision == m_revision; }
    void begin(const Target& t, quint64 token, const RequestFn& build);
    void runExchange(const Run& run);
    void runNormal(const Run& run, const ExchangePart& ex);
    void finishNormal(const Run& run, const ExchangePart& ex, const TradePort::PriceProgress& all,
                      const QString& error);
    void appendListings(Game g, Lang server, const Rates& rates, const QVector<Listing>& listings);
    void emitPageStatus(const QString& message = {});
    void onThrottled(int sec);
    const Cached* cached(const QString& key);
    QString name(Game g, Lang l, const QString& id) const { return m_name ? m_name(g, l, id) : id; }

    TradePort* m_port;
    Clock m_clock;
    NameFn m_name;
    QHash<QString, RateState> m_rates;
    QHash<QString, Cached> m_cache;
    std::optional<Pages> m_pages;
    quint64 m_token = 0;    // 진행 중 첫 조회 또는 추가 조회
    quint64 m_revision = 0; // 조건 변경/초기화마다 올라감
    bool m_lookupActive = false; // 첫 조회(환율 대기 포함) 진행 중
    QTimer m_refresh;
};

} // namespace pts
