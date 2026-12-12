// SPDX-License-Identifier: GPL-3.0-or-later
// PriceSession: 메모리 가짜 TradePort + 주입 시계로 시세 조회 수명 검사 (네트워크/sleep 없음)
#include "net/PriceSession.h"

#include <QtTest>

using namespace pts;

namespace {

class FakePort : public TradePort {
public:
    struct PriceCall {
        Lang lang;
        QJsonObject query;
        int count;
        ProgressFn progress;
        PriceDoneFn done;
        quint64 token;
    };
    struct FetchCall {
        QString searchId;
        QStringList ids;
        ListingsFn done;
        quint64 token;
    };
    struct ExCall {
        QString have, want;
        ExchangeFn cb;
        quint64 token;
    };

    quint64 newToken() override { return ++lastToken; }
    void cancel(quint64 token) override { cancelled << token; }
    void priceCheck(Game, Lang server, const QString&, const QJsonObject& query, int count, ProgressFn progress,
                    PriceDoneFn done, quint64 token) override
    {
        prices.push_back({server, query, count, std::move(progress), std::move(done), token});
    }
    void fetchListings(Game, Lang, const QString& searchId, const QStringList& ids, ListingsFn done,
                       quint64 token) override
    {
        fetches.push_back({searchId, ids, std::move(done), token});
    }
    void exchange(Game, Lang, const QString&, const QString& have, const QString& want, ExchangeFn cb,
                  quint64 token) override
    {
        exchanges.push_back({have, want, std::move(cb), token});
    }
    void setThrottleListener(ThrottleFn fn) override { throttle = std::move(fn); }

    // 환율 요청 (token 0, have = 기준 화폐) 만 / 시세 교환 요청만
    QVector<int> rateCalls() const
    {
        QVector<int> out;
        for (int i = 0; i < exchanges.size(); ++i)
            if (exchanges[i].token == 0)
                out << i;
        return out;
    }
    QVector<int> lookupExchangeCalls() const
    {
        QVector<int> out;
        for (int i = 0; i < exchanges.size(); ++i)
            if (exchanges[i].token != 0)
                out << i;
        return out;
    }

    quint64 lastToken = 0;
    QVector<quint64> cancelled;
    QVector<PriceCall> prices;
    QVector<FetchCall> fetches;
    QVector<ExCall> exchanges;
    ThrottleFn throttle;
};

Listing listing(double amount, const QString& currency, const QString& account)
{
    Listing l;
    l.amount = amount;
    l.currency = currency;
    l.account = account;
    l.online = 1;
    return l;
}

Listing offer(double pay, double get, const QString& account)
{
    Listing l;
    l.payAmount = pay;
    l.getAmount = get;
    l.amount = get / pay;
    l.account = account;
    l.stock = 10;
    l.online = 1;
    return l;
}

TradePort::ExchangeResult exResult(const QVector<Listing>& offers, int total = -1)
{
    TradePort::ExchangeResult r;
    r.id = QStringLiteral("exid");
    r.listings = offers;
    r.total = total >= 0 ? total : static_cast<int>(offers.size());
    return r;
}

TradePort::ExchangeResult exError(const QString& e = QStringLiteral("boom"))
{
    TradePort::ExchangeResult r;
    r.error = e;
    return r;
}

// 첫 페이지 응답: progress 한 번 + done
void answerPrice(const FakePort::PriceCall& call, const QVector<Listing>& listings, int total, int ids,
                 const QString& error = {})
{
    TradePort::PriceProgress all;
    all.listings = listings;
    all.total = total;
    all.fetched = static_cast<int>(listings.size());
    all.requested = all.fetched;
    all.search.id = QStringLiteral("sid");
    all.search.total = total;
    for (int i = 0; i < ids; ++i)
        all.search.ids << QStringLiteral("id%1").arg(i);
    if (error.isEmpty() && call.progress)
        call.progress(all);
    call.done(error.isEmpty() ? all : TradePort::PriceProgress{}, error);
}

QVector<Listing> chaosListings(int n, double base = 10)
{
    QVector<Listing> out;
    for (int i = 0; i < n; ++i)
        out << listing(base + i * 0.1, QStringLiteral("chaos"), QStringLiteral("seller%1").arg(i));
    return out;
}

struct Recorder {
    QStringList busy, status, idle, idleDetail;
    QVector<PriceRow> rows;
    QVector<PriceColumns> columns;
    QVector<PriceOutcome> done;
    QVector<PricePageStatus> pages;
    int refreshDue = 0;
    int iconListings = 0;

    explicit Recorder(PriceSession& s)
    {
        QObject::connect(&s, &PriceSession::busy, [this](const QString& m) { busy << m; });
        QObject::connect(&s, &PriceSession::status, [this](const QString& m) { status << m; });
        QObject::connect(&s, &PriceSession::idle, [this](const QString& m, const QString& detail) {
            idle << m;
            idleDetail << detail;
        });
        QObject::connect(&s, &PriceSession::row, [this](const PriceRow& r) { rows << r; });
        QObject::connect(&s, &PriceSession::columns, [this](const PriceColumns& c) { columns << c; });
        QObject::connect(&s, &PriceSession::done, [this](const PriceOutcome& o) { done << o; });
        QObject::connect(&s, &PriceSession::pageStatus, [this](const PricePageStatus& p) { pages << p; });
        QObject::connect(&s, &PriceSession::refreshDue, [this]() { ++refreshDue; });
        QObject::connect(&s, &PriceSession::listingsForIcon,
                         [this](const ParsedItem&, const QVector<Listing>&) { ++iconListings; });
    }
};

const PriceSession::Target kTarget{Game::Poe1, Lang::En, QStringLiteral("Standard")};

PriceSession::RequestFn requestFor(const QString& exchangeId = {}, const QString& queryTag = QStringLiteral("q"))
{
    return [exchangeId, queryTag]() -> std::optional<PriceSession::Request> {
        PriceSession::Request r;
        r.item.game = Game::Poe1;
        r.item.isGear = true;
        r.item.exchangeId = exchangeId;
        r.lang = Lang::En;
        r.query = QJsonObject{{QStringLiteral("tag"), queryTag}};
        r.count = 20;
        r.exchangeId = exchangeId;
        return r;
    };
}

} // namespace

class TestPriceSession : public QObject {
    Q_OBJECT

    qint64 m_now = 1'700'000'000'000;
    PriceSession::Clock clock()
    {
        return [this]() { return m_now; };
    }

    // 환율 요청 두 개(divine/exalted)에 성공 응답
    static void answerRates(FakePort& port, double divine = 150, double exalted = 10, bool exaltedFails = false)
    {
        const QVector<int> calls = port.rateCalls();
        QVERIFY(calls.size() >= 2);
        for (int i : calls.mid(calls.size() - 2)) {
            const FakePort::ExCall c = port.exchanges[i];
            if (c.want == QStringLiteral("divine"))
                c.cb(exResult({offer(divine, 1, QStringLiteral("r1")), offer(divine, 1, QStringLiteral("r2"))}));
            else if (exaltedFails)
                c.cb(exError());
            else
                c.cb(exResult({offer(exalted, 1, QStringLiteral("r1")), offer(exalted, 1, QStringLiteral("r2"))}));
        }
    }
    void primeRates(PriceSession& s, FakePort& port)
    {
        s.prefetchRates({kTarget});
        answerRates(port);
        QVERIFY(s.ratesFor(kTarget).valid());
    }

private slots:
    void init() { m_now = 1'700'000'000'000; }

    // 1. 첫 조회 중 팝업을 닫으면 요청 취소 + 취소 안내 (v0.0.48)
    void hideDuringInitialLookupCancels()
    {
        FakePort port;
        PriceSession s(&port, nullptr, clock());
        Recorder rec(s);
        primeRates(s, port);

        s.startLookup(kTarget, requestFor());
        QCOMPARE(rec.busy, QStringList{QStringLiteral("시세 확인중...")});
        QCOMPARE(port.prices.size(), 1);
        QVERIFY(s.lookupActive());
        const quint64 token = port.prices[0].token;

        s.onPopupHidden();
        QVERIFY(port.cancelled.contains(token));
        QVERIFY(!s.lookupActive());
        QCOMPARE(rec.idle, QStringList{QStringLiteral("조회가 취소되었습니다. 클릭하면 다시 조회합니다.")});

        // 취소된 묶음의 늦은 응답은 무시
        answerPrice(port.prices[0], chaosListings(5), 5, 5);
        QVERIFY(rec.done.isEmpty());
        QVERIFY(rec.rows.isEmpty());

        // 환율을 기다리던 중 닫아도 같은 안내 (요청 전 단계)
        FakePort port2;
        PriceSession s2(&port2, nullptr, clock());
        Recorder rec2(s2);
        s2.startLookup(kTarget, requestFor());
        QVERIFY(port2.prices.isEmpty()); // 환율 대기
        s2.onPopupHidden();
        QCOMPARE(rec2.idle.size(), 1);
        answerRates(port2);
        QVERIFY(port2.prices.isEmpty()); // 취소된 조회는 환율이 와도 시작 안 함

        // 조회 중이 아니면 닫아도 안내 없음
        s.onPopupHidden();
        QCOMPARE(rec.idle.size(), 1);
    }

    // 2. 조회 중 조건 변경: 취소, 자동 재조회 끔 → 안내, 켬 → 지연 재조회, 늦은 콜백 무시
    void filterChangeMidFlight()
    {
        FakePort port;
        PriceSession s(&port, nullptr, clock());
        s.setRefreshDelayMs(5);
        Recorder rec(s);
        primeRates(s, port);

        s.startLookup(kTarget, requestFor());
        const FakePort::PriceCall first = port.prices[0];
        s.onFiltersChanged(false, true);
        QVERIFY(port.cancelled.contains(first.token));
        QCOMPARE(rec.idle, QStringList{QStringLiteral("조건이 변경되었습니다. 클릭하면 다시 조회합니다.")});
        answerPrice(first, chaosListings(5), 5, 5);
        QVERIFY(rec.rows.isEmpty());
        QVERIFY(rec.done.isEmpty());
        QCOMPARE(rec.refreshDue, 0);

        // 자동 재조회 켬: 안내 없이 잠시 뒤 refreshDue
        // (가짜 포트는 취소된 응답도 넘기므로 위 응답이 캐시됨 → 다른 조건으로)
        s.startLookup(kTarget, requestFor(QString(), QStringLiteral("q1")));
        QCOMPARE(port.prices.size(), 2);
        const FakePort::PriceCall second = port.prices[1];
        s.onFiltersChanged(true, true);
        QVERIFY(port.cancelled.contains(second.token));
        QCOMPARE(rec.idle.size(), 1);
        QTRY_COMPARE(rec.refreshDue, 1);
        // 진행 중 progress 가 늦게 와도 (예전 조건) 줄을 붙이지 않음
        second.progress(TradePort::PriceProgress{chaosListings(3), {}, 3, 3, 3});
        QVERIFY(rec.rows.isEmpty());

        // 팝업이 안 보이면 자동 재조회 안 함
        s.onFiltersChanged(true, false);
        QTest::qWait(30);
        QCOMPARE(rec.refreshDue, 1);

        // 조건 변경 뒤 첫 조회가 끝나지 않은 상태에서 조회 결과 이전 리비전은 무시: 새 조회는 정상
        s.startLookup(kTarget, requestFor(QString(), QStringLiteral("q2")));
        answerPrice(port.prices.last(), chaosListings(5), 5, 5);
        QCOMPARE(rec.done.size(), 1);
        QCOMPARE(rec.rows.size(), 5);

        // 페이지가 있던 상태에서 조건 변경: 더 불러오기 끔
        s.startLookup(kTarget, requestFor(QString(), QStringLiteral("q3")));
        answerPrice(port.prices.last(), chaosListings(20), 100, 40);
        QVERIFY(s.hasPages());
        rec.pages.clear();
        s.onFiltersChanged(false, true);
        QVERIFY(!s.hasPages());
        QCOMPARE(rec.pages.size(), 1);
        QVERIFY(!rec.pages[0].hasMore);
        QCOMPARE(rec.pages[0].loaded, 20);
        QCOMPARE(rec.idle.size(), 1); // 첫 조회 중이 아니므로 안내 없음
    }

    // 3. 새 아이템이면 페이지 상태를 버려 loadMore 가 아무것도 안 함 (v0.0.48)
    void newItemClearsPaging()
    {
        FakePort port;
        PriceSession s(&port, nullptr, clock());
        Recorder rec(s);
        primeRates(s, port);
        s.startLookup(kTarget, requestFor());
        answerPrice(port.prices[0], chaosListings(20), 100, 40);
        QVERIFY(s.hasPages());
        QVERIFY(rec.pages.last().hasMore);

        s.onNewItem();
        QVERIFY(!s.hasPages());
        s.loadMore();
        QVERIFY(port.fetches.isEmpty());

        // 진행 중 조회도 끊음
        s.startLookup(kTarget, requestFor(QString(), QStringLiteral("other")));
        const quint64 token = port.prices.last().token;
        s.onNewItem();
        QVERIFY(port.cancelled.contains(token));
        QVERIFY(!s.lookupActive());
        QVERIFY(rec.idle.isEmpty()); // 새 아이템은 안내 없이 (팝업이 다시 그림)

        // reset 도 같은 효과
        s.startLookup(kTarget, requestFor(QString(), QStringLiteral("third")));
        answerPrice(port.prices.last(), chaosListings(20), 100, 40);
        QVERIFY(s.hasPages());
        s.reset();
        QVERIFY(!s.hasPages());
        s.loadMore();
        QVERIFY(port.fetches.isEmpty());
    }

    // 4. 교환 + 일반: 교환 줄 먼저, 요약/건수 합침, 복사 가격 고름
    void exchangeAndNormalCombined()
    {
        FakePort port;
        PriceSession s(&port, nullptr, clock());
        Recorder rec(s);
        primeRates(s, port);

        s.startLookup(kTarget, requestFor(QStringLiteral("screaming-invitation")));
        QCOMPARE(rec.columns.size(), 1);
        QVERIFY(rec.columns[0].kind);
        QVERIFY(rec.columns[0].conversion);
        QVERIFY(!rec.columns[0].dps);
        QVERIFY(rec.columns[0].ilvl);
        QVERIFY(port.prices.isEmpty()); // 교환이 먼저
        const QVector<int> ex = port.lookupExchangeCalls();
        QCOMPARE(ex.size(), 1);
        QCOMPARE(port.exchanges[ex[0]].have, QStringLiteral("chaos"));
        QCOMPARE(port.exchanges[ex[0]].want, QStringLiteral("screaming-invitation"));

        // 1개당 10, 10, 10, 2(미끼) 카오스
        port.exchanges[ex[0]].cb(exResult({offer(10, 1, QStringLiteral("a")), offer(10, 1, QStringLiteral("b")),
                                           offer(2, 1, QStringLiteral("bait")), offer(10, 1, QStringLiteral("c"))},
                                          7));
        QCOMPARE(rec.rows.size(), 4);
        for (const PriceRow& r : rec.rows) {
            QVERIFY(r.isExchange);
            QCOMPARE(r.kindText, QStringLiteral("교환"));
            QCOMPARE(r.currency, QStringLiteral("chaos"));
        }
        QCOMPARE(rec.rows[0].account, QStringLiteral("bait")); // 싼 순서
        QVERIFY(rec.rows[0].dim);                              // 2 < 10 * 0.5
        QVERIFY(!rec.rows[1].dim);
        QCOMPARE(rec.rows[1].amount, 10.0);
        QVERIFY(rec.rows[1].tooltip.contains(QStringLiteral("일괄 교환")));
        QCOMPARE(port.prices.size(), 1);

        answerPrice(port.prices[0], chaosListings(10), 50, 10);
        QCOMPARE(rec.rows.size(), 14);
        for (int i = 4; i < 14; ++i) {
            QVERIFY(!rec.rows[i].isExchange);
            QCOMPARE(rec.rows[i].kindText, QStringLiteral("일반"));
        }
        QCOMPARE(rec.done.size(), 1);
        const PriceOutcome& o = rec.done[0];
        QVERIFY2(o.summary.startsWith(QStringLiteral("≈ ")), qPrintable(o.summary));
        QVERIFY2(o.summary.endsWith(QStringLiteral(" · 교환 1개 ≈ 10 chaos")), qPrintable(o.summary));
        QCOMPARE(o.count, QStringLiteral("10/50 검색 · 교환 7건"));
        QVERIFY(o.note.valid());
        QCOMPARE(o.note.currency, QStringLiteral("chaos")); // 일반 추정가 (교환 아님)
        QVERIFY2(o.note.amount >= 10 && o.note.amount <= 11, qPrintable(QString::number(o.note.amount)));
        QVERIFY(o.tooltip.startsWith(QStringLiteral("분포: ")));
        QCOMPARE(rec.iconListings, 1);
        QVERIFY(!s.lookupActive());
    }

    // 5. 일반 없음/실패 + 교환 성공 → 교환 요약, 교환 실패 + 일반 성공 → 일반 요약 + 부분 안내, 둘 다 실패
    void partialFailures()
    {
        const QVector<Listing> offers = {offer(10, 1, QStringLiteral("a")), offer(10, 1, QStringLiteral("b")),
                                         offer(10, 1, QStringLiteral("c"))};
        const QString exSummary = QStringLiteral("교환 1개 ≈ 10 chaos");
        {
            // 일반 매물 0건
            FakePort port;
            PriceSession s(&port, nullptr, clock());
            Recorder rec(s);
            primeRates(s, port);
            s.startLookup(kTarget, requestFor(QStringLiteral("alch")));
            port.exchanges[port.lookupExchangeCalls()[0]].cb(exResult(offers));
            answerPrice(port.prices[0], {}, 0, 0);
            QCOMPARE(rec.done.size(), 1);
            QCOMPARE(rec.done[0].summary, exSummary);
            QCOMPARE(rec.done[0].note.amount, 10.0);
            QCOMPARE(rec.done[0].note.currency, QStringLiteral("chaos"));
            QCOMPARE(rec.done[0].count, QStringLiteral("0/0 검색 · 교환 3건"));
            QVERIFY(!s.hasPages());
        }
        {
            // 일반 오류
            FakePort port;
            PriceSession s(&port, nullptr, clock());
            Recorder rec(s);
            primeRates(s, port);
            s.startLookup(kTarget, requestFor(QStringLiteral("alch")));
            port.exchanges[port.lookupExchangeCalls()[0]].cb(exResult(offers));
            answerPrice(port.prices[0], {}, 0, 0, QStringLiteral("timeout"));
            QVERIFY(rec.idle.isEmpty());
            QCOMPARE(rec.done.size(), 1);
            QCOMPARE(rec.done[0].summary, exSummary);
            QCOMPARE(rec.done[0].note.amount, 10.0);
        }
        {
            // 교환 오류 + 일반 성공
            FakePort port;
            PriceSession s(&port, nullptr, clock());
            Recorder rec(s);
            primeRates(s, port);
            s.startLookup(kTarget, requestFor(QStringLiteral("alch")));
            port.exchanges[port.lookupExchangeCalls()[0]].cb(exError());
            QVERIFY(rec.rows.isEmpty());
            answerPrice(port.prices[0], chaosListings(8), 8, 8);
            QCOMPARE(rec.done.size(), 1);
            QVERIFY2(rec.done[0].summary.startsWith(QStringLiteral("≈ ")), qPrintable(rec.done[0].summary));
            QVERIFY(rec.done[0].summary.endsWith(QStringLiteral(" · 교환 조회 실패")));
            QCOMPARE(rec.done[0].count, QStringLiteral("8/8 검색")); // 교환 건수 모름
            QCOMPARE(rec.done[0].note.currency, QStringLiteral("chaos"));
        }
        {
            // 둘 다 실패
            FakePort port;
            PriceSession s(&port, nullptr, clock());
            Recorder rec(s);
            primeRates(s, port);
            s.startLookup(kTarget, requestFor(QStringLiteral("alch")));
            port.exchanges[port.lookupExchangeCalls()[0]].cb(exError());
            answerPrice(port.prices[0], {}, 0, 0, QStringLiteral("timeout"));
            QVERIFY(rec.done.isEmpty());
            QCOMPARE(rec.idle.size(), 1);
            QCOMPARE(rec.idle[0], QStringLiteral("시세 조회 실패 · 응답 시간 초과"));
            QCOMPARE(rec.idleDetail[0], QStringLiteral("timeout"));
            QVERIFY(!s.lookupActive());
        }
    }

    void complexSearchOffersFailedQuery()
    {
        FakePort port;
        PriceSession s(&port, nullptr, clock());
        Recorder rec(s);
        QSignalSpy fallback(&s, &PriceSession::searchTooComplex);
        primeRates(s, port);
        s.startLookup(kTarget, requestFor());
        QCOMPARE(port.prices.size(), 1);

        TradePort::PriceProgress result;
        result.search.tooComplex = true;
        port.prices[0].done(result, QStringLiteral("Query is too complex"));

        QCOMPARE(rec.idle.size(), 1);
        QVERIFY(rec.idle.first().contains(QStringLiteral("거래소에 로그인")));
        QCOMPARE(fallback.size(), 1);
        const auto args = fallback.first();
        QCOMPARE(args.at(0).value<Game>(), kTarget.game);
        QCOMPARE(args.at(1).value<Lang>(), port.prices[0].lang);
        QCOMPARE(args.at(2).toString(), kTarget.league);
        QCOMPARE(args.at(3).toJsonObject(), port.prices[0].query);
        QVERIFY(!s.lookupActive());
        QVERIFY(!s.hasPages());
    }

    // 끝난 리그 등으로 거래소가 쿼리를 거절하면 리그 재확인을 요청하고 안내 문구를 띄움
    void invalidQueryRequestsLeagueRecheck()
    {
        FakePort port;
        PriceSession s(&port, nullptr, clock());
        Recorder rec(s);
        QSignalSpy rejected(&s, &PriceSession::searchRejected);
        primeRates(s, port);
        s.startLookup(kTarget, requestFor());
        QCOMPARE(port.prices.size(), 1);

        TradePort::PriceProgress result;
        result.search.invalidQuery = true;
        port.prices[0].done(result, QStringLiteral("Invalid query"));

        QCOMPARE(rec.idle.size(), 1);
        QVERIFY2(rec.idle.first().contains(QStringLiteral("리그")), qPrintable(rec.idle.first()));
        QCOMPARE(rejected.size(), 1);
        QCOMPARE(rejected.first().at(0).value<Game>(), kTarget.game);
        QCOMPARE(rejected.first().at(1).toString(), kTarget.league);
        QVERIFY(!s.lookupActive());
    }

    // 서버 응답 없음(5xx·시간 초과)이면 앱이 다른 서버로 다시 조회하도록 알림
    void unreachableServerIsReported()
    {
        FakePort port;
        PriceSession s(&port, nullptr, clock());
        Recorder rec(s);
        QSignalSpy unreachable(&s, &PriceSession::serverUnreachable);
        primeRates(s, port);
        s.startLookup(kTarget, requestFor());
        QCOMPARE(port.prices.size(), 1);

        TradePort::PriceProgress result;
        result.search.unreachable = true;
        port.prices[0].done(result, QStringLiteral("HTTP 524: error code: 524"));

        QCOMPARE(rec.idle, QStringList{QStringLiteral("시세 조회 실패 · 서버 오류 (HTTP 524)")});
        QCOMPARE(rec.idleDetail.first(), QStringLiteral("HTTP 524: error code: 524"));
        QCOMPARE(unreachable.size(), 1);
        QCOMPARE(unreachable.first().at(0).value<Game>(), kTarget.game);
        QCOMPARE(unreachable.first().at(1).value<Lang>(), port.prices[0].lang);
        QVERIFY(!s.lookupActive());
    }

    // 6. 추정이 안 되면(환산 못 하는 화폐) 분포 요약
    void estimateFallsBackToDistribution()
    {
        FakePort port;
        PriceSession s(&port, nullptr, clock());
        Recorder rec(s);
        primeRates(s, port);
        s.startLookup(kTarget, requestFor());
        QVector<Listing> ls;
        for (int i = 0; i < 5; ++i)
            ls << listing(3, QStringLiteral("weird-shard"), QStringLiteral("s%1").arg(i));
        answerPrice(port.prices[0], ls, 5, 5);
        QCOMPARE(rec.done.size(), 1);
        const QString dist = PriceSummary::summarize(ls, [](const QString& id) { return id; });
        QVERIFY(!dist.isEmpty());
        QCOMPARE(rec.done[0].summary, dist);
        QCOMPARE(rec.done[0].tooltip, QStringLiteral("분포: ") + dist);
        QVERIFY(!rec.done[0].note.valid());
        QVERIFY(rec.rows[0].conversionText.isEmpty());
    }

    // 7. 1분 캐시: 같은 조건 재조회는 요청 없음, 60초 지나면 다시 요청
    void oneMinuteCache()
    {
        FakePort port;
        PriceSession s(&port, nullptr, clock());
        Recorder rec(s);
        primeRates(s, port);

        s.startLookup(kTarget, requestFor(QStringLiteral("alch")));
        port.exchanges[port.lookupExchangeCalls()[0]].cb(exResult({offer(10, 1, QStringLiteral("a"))}));
        answerPrice(port.prices[0], chaosListings(5), 5, 5);
        QCOMPARE(rec.done.size(), 1);
        const int rowsFirst = static_cast<int>(rec.rows.size());

        m_now += 30'000;
        s.startLookup(kTarget, requestFor(QStringLiteral("alch")));
        QCOMPARE(port.prices.size(), 1);
        QCOMPARE(port.lookupExchangeCalls().size(), 1);
        QCOMPARE(rec.done.size(), 2); // 저장한 결과로 바로 끝
        QCOMPARE(rec.done[1].summary, rec.done[0].summary);
        QCOMPARE(rec.rows.size(), rowsFirst * 2);
        QVERIFY(!s.lookupActive());

        // 다른 조건은 캐시 안 씀
        s.startLookup(kTarget, requestFor(QStringLiteral("alch"), QStringLiteral("other")));
        QCOMPARE(port.prices.size(), 2);
        answerPrice(port.prices[1], chaosListings(5), 5, 5);

        m_now += 31'000; // 처음 결과에서 61초
        s.startLookup(kTarget, requestFor(QStringLiteral("alch")));
        QCOMPARE(port.lookupExchangeCalls().size(), 2);
        port.exchanges[port.lookupExchangeCalls()[1]].cb(exResult({offer(10, 1, QStringLiteral("a"))}));
        QCOMPARE(port.prices.size(), 3);

        // 오류 결과는 캐시하지 않음
        answerPrice(port.prices[2], {}, 0, 0, QStringLiteral("err"));
        s.startLookup(kTarget, requestFor(QStringLiteral("alch")));
        QCOMPARE(port.lookupExchangeCalls().size(), 2); // 교환은 캐시 (성공)
        QCOMPARE(port.prices.size(), 4);                // 일반은 다시 요청
    }

    // 8. 환율: 미리 받기 + 대기 합류, 오래된 환율이면 바로 조회 + 뒤에서 갱신, 부분 실패는 60초 재시도 + 마지막 값 보존
    void ratesLifecycle()
    {
        FakePort port;
        PriceSession s(&port, nullptr, clock());
        Recorder rec(s);

        s.prefetchRates({kTarget});
        QCOMPARE(port.rateCalls().size(), 2);
        QCOMPARE(port.exchanges[0].have, QStringLiteral("chaos"));
        QVERIFY(s.ratesLoading(kTarget));
        int waited = 0;
        s.ensureRates(kTarget, [&waited]() { ++waited; });
        s.ensureRates(kTarget, [&waited]() { ++waited; });
        s.startLookup(kTarget, requestFor()); // 환율이 없으므로 기다림
        QCOMPARE(port.rateCalls().size(), 2);   // 합류 (새 요청 없음)
        QVERIFY(port.prices.isEmpty());
        QCOMPARE(waited, 0);

        answerRates(port, 150, 10);
        QCOMPARE(waited, 2);
        QCOMPARE(port.prices.size(), 1); // 환율 오면 조회 시작
        QVERIFY(!s.ratesLoading(kTarget));
        Rates r = s.ratesFor(kTarget);
        QCOMPARE(r.base, QStringLiteral("chaos"));
        QCOMPARE(r.divine(), 150.0);
        QCOMPARE(r.toBase.value(QStringLiteral("exalted")), 10.0);
        answerPrice(port.prices[0], chaosListings(3), 3, 3);

        // 30분 안: 다시 안 받음 (주기 타이머 없음)
        m_now += 29 * 60 * 1000;
        s.prefetchRates({kTarget});
        QCOMPARE(port.rateCalls().size(), 2);

        // 30분 지남: 조회는 바로 시작하고 환율은 뒤에서
        m_now += 2 * 60 * 1000;
        s.startLookup(kTarget, requestFor(QString(), QStringLiteral("stale")));
        QCOMPARE(port.prices.size(), 2);
        QCOMPARE(port.rateCalls().size(), 4);
        // 부분 실패: divine 만 성공
        answerRates(port, 160, 0, true);
        r = s.ratesFor(kTarget);
        QCOMPARE(r.divine(), 160.0);
        QCOMPARE(r.toBase.value(QStringLiteral("exalted")), 10.0); // 마지막 성공 값 보존
        QVERIFY(!r.at.isValid());
        QVERIFY(r.valid());

        // 60초 안에는 다시 안 받고 기다리지도 않음
        m_now += 30'000;
        waited = 0;
        s.ensureRates(kTarget, [&waited]() { ++waited; });
        QCOMPARE(waited, 1);
        QCOMPARE(port.rateCalls().size(), 4);
        // 60초 지나면 재시도
        m_now += 31'000;
        s.prefetchRates({kTarget});
        QCOMPARE(port.rateCalls().size(), 6);
        answerRates(port, 170, 11);
        r = s.ratesFor(kTarget);
        QVERIFY(r.at.isValid());
        QCOMPARE(r.divine(), 170.0);

        // 전체 실패도 60초 재시도
        FakePort port2;
        PriceSession s2(&port2, nullptr, clock());
        s2.prefetchRates({kTarget});
        for (int i : port2.rateCalls())
            port2.exchanges[i].cb(exError());
        QVERIFY(s2.ratesFor(kTarget).toBase.isEmpty());
        s2.prefetchRates({kTarget});
        QCOMPARE(port2.rateCalls().size(), 2);
        m_now += 61'000;
        s2.prefetchRates({kTarget});
        QCOMPARE(port2.rateCalls().size(), 4);
    }

    // 9. 추가 조회: 다음 10개, 상태 줄, 요청 제한 안내
    void pagingLoadMore()
    {
        FakePort port;
        PriceSession s(&port, nullptr, clock());
        Recorder rec(s);
        primeRates(s, port);

        s.startLookup(kTarget, requestFor());
        port.throttle(5); // 첫 조회 중 요청 제한
        QCOMPARE(rec.status.last(), QStringLiteral("요청 제한 때문에 5초 대기 중..."));
        answerPrice(port.prices[0], chaosListings(20), 100, 30);
        QCOMPARE(rec.rows.size(), 20);
        QVERIFY(s.hasPages());
        QVERIFY(rec.pages.last().hasMore);
        QCOMPARE(rec.pages.last().loaded, 20);
        QCOMPARE(rec.pages.last().total, 100);
        QCOMPARE(rec.pages.last().exchangeCount, -1);

        s.loadMore();
        QCOMPARE(port.fetches.size(), 1);
        QCOMPARE(port.fetches[0].searchId, QStringLiteral("sid"));
        QCOMPARE(port.fetches[0].ids.size(), 10);
        QCOMPARE(port.fetches[0].ids.first(), QStringLiteral("id20"));
        QVERIFY(s.pageLoading());
        QCOMPARE(rec.pages.last().message, QStringLiteral("추가 조회 중..."));
        QVERIFY(!rec.pages.last().hasMore);
        s.loadMore(); // 받는 중엔 겹치지 않음
        QCOMPARE(port.fetches.size(), 1);

        port.throttle(7);
        QCOMPARE(rec.pages.last().message, QStringLiteral("요청 제한 · 7초 대기"));

        port.fetches[0].done(chaosListings(10, 20), QString());
        QCOMPARE(rec.rows.size(), 30);
        QVERIFY(!s.pageLoading());
        QCOMPARE(rec.pages.last().loaded, 30);
        QVERIFY(!rec.pages.last().hasMore); // ids 30개 다 받음
        QCOMPARE(rec.pages.last().message, QStringLiteral("거래소 제공 매물 끝"));
        s.loadMore();
        QCOMPARE(port.fetches.size(), 1);

        // 실패하면 안내하고 다시 시도 가능
        s.startLookup(kTarget, requestFor(QString(), QStringLiteral("p2")));
        answerPrice(port.prices.last(), chaosListings(20), 100, 40);
        s.loadMore();
        port.fetches.last().done({}, QStringLiteral("err"));
        QCOMPARE(rec.pages.last().message, QStringLiteral("추가 조회 실패"));
        QVERIFY(rec.pages.last().hasMore);
        s.loadMore();
        QCOMPARE(port.fetches.size(), 3);
        QCOMPARE(port.fetches.last().ids.first(), QStringLiteral("id20"));

        // 추가 조회 중 팝업을 닫으면 멈추고 위치는 유지
        s.onPopupHidden();
        QVERIFY(!s.pageLoading());
        QVERIFY(s.hasPages());
        QVERIFY(rec.pages.last().hasMore);
        port.fetches.last().done(chaosListings(10), QString()); // 취소된 응답 무시
        QCOMPARE(rec.pages.last().loaded, 20);
    }

    // 10. 즉시 구입 0건 시 fallbackQuery(직접 거래 포함)로 1회 자동 재조회 + 안내 플래그/페이지 상태 유지
    void fallbackToDirectTradeWhenInstantBuyEmpty()
    {
        FakePort port;
        PriceSession s(&port, nullptr, clock());
        Recorder rec(s);
        primeRates(s, port);

        auto reqWithFallback = [](const QString& tag) {
            return [tag]() -> std::optional<PriceSession::Request> {
                PriceSession::Request r;
                r.item.game = Game::Poe1;
                r.item.isGear = true;
                r.lang = Lang::Ko;
                r.query = QJsonObject{{QStringLiteral("status"), QStringLiteral("securable")}, {QStringLiteral("q"), tag}};
                r.fallbackQuery =
                    QJsonObject{{QStringLiteral("status"), QStringLiteral("available")}, {QStringLiteral("q"), tag}};
                r.count = 20;
                return r;
            };
        };

        // Case 1: 1차 0건 -> 2차(직접 거래 포함) 매물 있음
        s.startLookup(kTarget, reqWithFallback(QStringLiteral("item1")));
        QCOMPARE(port.prices.size(), 1);
        QCOMPARE(port.prices[0].query.value(QStringLiteral("status")).toString(), QStringLiteral("securable"));
        answerPrice(port.prices[0], {}, 0, 0);

        QVERIFY(s.lookupActive());
        QCOMPARE(rec.done.size(), 0);
        QCOMPARE(port.prices.size(), 2);
        QCOMPARE(port.prices[1].query.value(QStringLiteral("status")).toString(), QStringLiteral("available"));
        QVERIFY(rec.status.last().contains(QStringLiteral("직접 거래 포함")));

        answerPrice(port.prices[1], chaosListings(10), 40, 20);
        QVERIFY(!s.lookupActive());
        QCOMPARE(rec.done.size(), 1);
        QVERIFY(rec.done[0].fellBack);
        QCOMPARE(rec.done[0].total, 40);
        QVERIFY(rec.done[0].count.contains(QStringLiteral("직접 거래 포함")));
        QVERIFY(!rec.pages.isEmpty());
        QVERIFY(rec.pages.last().fellBack);

        // 추가 조회(loadMore) 후에도 fellBack 상태 유지
        s.loadMore();
        port.fetches.last().done(chaosListings(10, 10), QString());
        QVERIFY(rec.pages.last().fellBack);

        // Case 2: 1차에 매물이 있으면 fallback 실행 안 함
        s.startLookup(kTarget, reqWithFallback(QStringLiteral("item2")));
        QCOMPARE(port.prices.size(), 3);
        answerPrice(port.prices[2], chaosListings(5), 5, 5);
        QCOMPARE(port.prices.size(), 3);
        QCOMPARE(rec.done.size(), 2);
        QVERIFY(!rec.done[1].fellBack);
        QVERIFY(!rec.done[1].count.contains(QStringLiteral("직접 거래 포함")));

        // Case 3: 1차·2차 둘 다 0건 -> fellBack=true, total=0, 직접 거래 포함 안내 문구
        s.startLookup(kTarget, reqWithFallback(QStringLiteral("item3")));
        QCOMPARE(port.prices.size(), 4);
        answerPrice(port.prices[3], {}, 0, 0);
        QCOMPARE(port.prices.size(), 5);
        answerPrice(port.prices[4], {}, 0, 0);
        QCOMPARE(rec.done.size(), 3);
        QVERIFY(rec.done[2].fellBack);
        QCOMPARE(rec.done[2].total, 0);
        QCOMPARE(rec.done[2].summary, QStringLiteral("웹 매물이 없습니다 (직접 거래 포함)"));
    }
};

QTEST_GUILESS_MAIN(TestPriceSession)
#include "test_price_session.moc"
