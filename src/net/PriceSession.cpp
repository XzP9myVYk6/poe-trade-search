// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/PriceSession.h"

#include "core/ErrorText.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonDocument>
#include <QPointer>
#include <algorithm>
#include <memory>

namespace pts {

PriceSession::PriceSession(TradePort* port, QObject* parent, Clock clock)
    : QObject(parent), m_port(port), m_clock(clock ? std::move(clock) : Clock([]() { return QDateTime::currentMSecsSinceEpoch(); }))
{
    m_refresh.setSingleShot(true);
    m_refresh.setTimerType(Qt::PreciseTimer);
    m_refresh.setInterval(800);
    connect(&m_refresh, &QTimer::timeout, this, &PriceSession::refreshDue);
    // 포트와 세션 중 무엇이 먼저 사라져도 안전하게
    QPointer<PriceSession> self(this);
    m_port->setThrottleListener([self](int sec) {
        if (self)
            self->onThrottled(sec);
    });
}

// ------------------------------------------------------------ 환율

QString PriceSession::ratesKey(const Target& t)
{
    return QStringLiteral("%1|%2|%3").arg(gameKey(t.game), langKey(t.server), t.league);
}

bool PriceSession::ratesFresh(const Rates& r) const
{
    return r.valid() && r.at.isValid() && m_clock() - r.at.toMSecsSinceEpoch() < kRatesFreshMs;
}

Rates PriceSession::ratesFor(const Target& t) const
{
    return m_rates.value(ratesKey(t)).rates;
}

bool PriceSession::ratesLoading(const Target& t) const
{
    return m_rates.value(ratesKey(t)).loading;
}

void PriceSession::prefetchRates(const QVector<Target>& targets)
{
    for (const Target& t : targets)
        ensureRates(t, []() {});
}

void PriceSession::ensureRates(const Target& t, std::function<void()> then)
{
    const QString key = ratesKey(t);
    RateState& rs = m_rates[key];
    const qint64 now = m_clock();
    if (ratesFresh(rs.rates) || (rs.retryAfterMs > 0 && now < rs.retryAfterMs)) {
        if (then)
            then();
        return;
    }
    if (then)
        rs.waiters.push_back(std::move(then));
    if (rs.loading)
        return; // 이미 받는 중이면 그 요청에 합류
    rs.loading = true;

    // 기준 화폐로 디바인(과 보조 화폐)을 사는 일괄 교환 시세의 중앙값
    const QString base = Rates::baseFor(t.game);
    const QStringList targets = {QStringLiteral("divine"),
                                 t.game == Game::Poe1 ? QStringLiteral("exalted") : QStringLiteral("chaos")};
    auto fetched = std::make_shared<QHash<QString, double>>();
    auto remaining = std::make_shared<int>(static_cast<int>(targets.size()));
    const int targetCount = static_cast<int>(targets.size());
    for (const QString& cur : targets) {
        m_port->exchange(t.game, t.server, t.league, base, cur,
                         [this, key, base, cur, fetched, remaining, targetCount](const TradePort::ExchangeResult& r) {
                             const double ratio = medianRatio(r.listings); // 기준 화폐 몇 개 = cur 1개
                             if (ratio > 0)
                                 fetched->insert(cur, ratio);
                             if (--(*remaining) > 0)
                                 return;
                             RateState& st = m_rates[key];
                             st.rates.base = base;
                             // 화폐별 마지막 성공 환율은 보존하고 새로 성공한 화폐만 갱신
                             for (auto it = fetched->constBegin(); it != fetched->constEnd(); ++it)
                                 st.rates.toBase.insert(it.key(), it.value());
                             if (fetched->size() == targetCount) {
                                 st.rates.at = QDateTime::fromMSecsSinceEpoch(m_clock()).toUTC();
                                 st.retryAfterMs = 0;
                             } else {
                                 // 전체/부분 실패는 30분 캐시하지 않고 60초 뒤 재시도
                                 st.rates.at = QDateTime();
                                 st.retryAfterMs = m_clock() + kRatesRetryMs;
                             }
                             st.loading = false;
                             const auto waiters = st.waiters;
                             st.waiters.clear();
                             for (const auto& w : waiters)
                                 w();
                         });
    }
}

// ------------------------------------------------------------ 캐시

const PriceSession::Cached* PriceSession::cached(const QString& key)
{
    const qint64 now = m_clock();
    for (auto c = m_cache.begin(); c != m_cache.end();) {
        if (now - c->at > kCacheMs)
            c = m_cache.erase(c);
        else
            ++c;
    }
    const auto c = m_cache.constFind(key);
    return c != m_cache.constEnd() ? &c.value() : nullptr;
}

// ------------------------------------------------------------ 취소 / 초기화

void PriceSession::cancelActive()
{
    m_refresh.stop();
    if (m_token != 0)
        m_port->cancel(m_token);
    m_token = 0;
    m_lookupActive = false;
}

void PriceSession::onNewItem()
{
    cancelActive();
    ++m_revision;
    m_pages.reset();
}

void PriceSession::reset()
{
    cancelActive();
    ++m_revision;
    m_pages.reset();
}

void PriceSession::onPopupHidden()
{
    // 첫 조회 중에 닫으면 다시 열었을 때 "시세 확인중..." 에 멈춰 있지 않게
    const bool initial = m_lookupActive;
    cancelActive();
    if (initial)
        emit idle(QStringLiteral("조회가 취소되었습니다. 클릭하면 다시 조회합니다."));
    if (m_pages && m_pages->loading) {
        m_pages->loading = false; // 다음에 다시 불러올 수 있게 페이지 위치는 그대로
        emitPageStatus();
    }
}

void PriceSession::onFiltersChanged(bool autoRefresh, bool popupVisible)
{
    ++m_revision;
    // 진행 중 조회는 항상 취소 (예전 조건 결과가 새 조건 결과처럼 덮어쓰지 않게)
    const bool initial = m_lookupActive;
    cancelActive();
    // 자동 재검색이 켜져 있으면 잠시 뒤 다시 조회, 꺼져 있으면 안내만
    if (autoRefresh && popupVisible) {
        m_refresh.start();
    } else if (initial) {
        emit idle(QStringLiteral("조건이 변경되었습니다. 클릭하면 다시 조회합니다."));
        return;
    }
    if (!m_pages)
        return;
    // 이전 조건의 매물은 더 불러오지 않음
    emit pageStatus({false, m_pages->loaded, m_pages->search.total, {}, m_pages->exchangeCount, m_pages->fellBack});
    m_pages.reset();
}

// ------------------------------------------------------------ 조회

void PriceSession::startLookup(const Target& t, RequestFn build)
{
    cancelActive();
    m_pages.reset();
    m_token = m_port->newToken();
    m_lookupActive = true;
    const quint64 token = m_token;
    emit busy(QStringLiteral("시세 확인중..."));

    // 환율은 미리 받아 둠 (prefetchRates). 받아 둔 환율이 있으면 30분이 지났어도 기다리지 않고
    // 바로 검색하고, 오래된 환율은 뒤에서 새로 받음. 아직 한 번도 못 받았을 때만 환율을 기다림
    const Rates have = ratesFor(t);
    if (have.valid() && !have.toBase.isEmpty()) {
        ensureRates(t, {});
        begin(t, token, build);
    } else {
        ensureRates(t, [this, t, token, build]() { begin(t, token, build); });
    }
}

void PriceSession::begin(const Target& t, quint64 token, const RequestFn& build)
{
    if (token != m_token)
        return;
    std::optional<Request> req = build ? build() : std::nullopt;
    if (!req) {
        m_token = 0;
        m_lookupActive = false;
        return;
    }
    Run run;
    run.token = token;
    run.revision = m_revision;
    run.target = t;
    run.rates = ratesFor(t);
    run.withExchange = !req->exchangeId.isEmpty();
    run.req = std::move(*req);

    // 가격 / 환산 / ilvl / 퀄 / DPS / 구분 / 등록 / 판매자
    const ParsedItem& it = run.req.item;
    PriceColumns cols;
    cols.conversion = run.rates.valid() && !run.rates.toBase.isEmpty();
    cols.dps = it.isWeapon;
    cols.ilvl = it.isGear || it.isJewel || it.isFlask;
    cols.kind = run.withExchange;
    emit columns(cols);

    // 일괄 교환되는 아이템이면 교환 매물(화폐를 내고 이 아이템을 받는 판매)도 함께 조회해 한 목록에 "구분"으로 표시
    // 교환은 요청 1개로 매물까지 오므로 먼저 넣고, 일반 검색 매물(추가 조회 포함)은 그 아래로 붙임
    if (run.withExchange)
        runExchange(run);
    else
        runNormal(run, {});
}

void PriceSession::runExchange(const Run& run)
{
    const Target& t = run.target;
    const QString item = run.req.exchangeId;
    const QString want = Rates::exchangePayFor(t.game, item);
    const QString payName = name(t.game, t.server, want);
    const QString itemName = name(t.game, t.server, item);
    emit currenciesNeeded(t.game, t.server, {want});
    emit status(QStringLiteral("교환 시세 확인중..."));

    auto onResult = [this, run, want, payName, itemName](const TradePort::ExchangeResult& r) {
        if (!current(run))
            return;
        if (!r.error.isEmpty()) {
            runNormal(run, {QStringLiteral("교환 조회 실패"), 0, QString(), -1});
            return;
        }
        // 싼 순서 (1개당 내는 화폐). 중앙값 절반도 안 되는 미끼 매물은 흐리게
        QVector<Listing> rows = r.listings;
        for (Listing& l : rows)
            l.amount = l.payAmount / l.getAmount; // 아이템 1개당 내는 화폐 (TradeClient 가 0 인 건 걸러 줌)
        std::stable_sort(rows.begin(), rows.end(), [](const Listing& a, const Listing& b) { return a.amount < b.amount; });
        const double mid = rows.isEmpty() ? 0 : rows[rows.size() / 2].amount;
        const QDateTime now = QDateTime::fromMSecsSinceEpoch(m_clock()).toUTC();
        for (const Listing& l : rows) {
            PriceRow pr;
            pr.priceText = PriceSummary::formatAmount(l.amount) + QLatin1Char(' ') + payName;
            pr.conversionText = formatConversion(l.amount, want, run.rates);
            pr.kindText = QStringLiteral("교환");
            pr.agoText = PriceSummary::ago(l.indexed, now);
            pr.account = l.account;
            pr.tooltip = QStringLiteral("일괄 교환: %1 %2 → %3 %4 (재고 %5)")
                             .arg(PriceSummary::formatAmount(l.payAmount), payName, PriceSummary::formatAmount(l.getAmount),
                                  itemName)
                             .arg(l.stock);
            pr.amount = l.amount;
            pr.currency = want;
            pr.dim = l.amount < mid * 0.5;
            pr.online = l.online;
            pr.isExchange = true;
            emit row(pr);
        }
        if (rows.isEmpty()) {
            runNormal(run, {QString(), 0, QString(), r.total});
            return;
        }
        // 미끼 뺀 가장 싼 5개의 중앙값 (환율 계산과 같은 방식)
        const double med = medianRatio(rows);
        double conv = 0;
        QString summary = QStringLiteral("교환 1개 ≈ %1 %2").arg(PriceSummary::formatAmount(med), payName);
        if (run.rates.convert(med, want, &conv) && want != run.rates.base)
            summary += QStringLiteral(" (%1)").arg(formatValue(conv, run.rates));
        runNormal(run, {summary, med, want, r.total});
    };

    const QString key = QStringLiteral("exchange|%1|%2|%3|%4|%5").arg(gi(t.game)).arg(li(t.server)).arg(t.league, want, item);
    if (const Cached* c = cached(key)) {
        onResult(std::get<TradePort::ExchangeResult>(c->result));
        return;
    }
    m_port->exchange(t.game, t.server, t.league, want, item,
                     [this, key, onResult](const TradePort::ExchangeResult& r) {
                         if (r.error.isEmpty())
                             m_cache.insert(key, {m_clock(), r});
                         onResult(r);
                     },
                     run.token);
}

void PriceSession::runNormal(const Run& run, const ExchangePart& ex)
{
    const Target& t = run.target;
    const Lang lang = run.req.lang;
    if (!run.fellBack)
        emit status(QStringLiteral("시세 확인중..."));
    auto onProgress = [this, run, lang](const TradePort::PriceProgress& p) {
        if (!current(run))
            return;
        appendListings(run.target.game, lang, run.rates, p.listings);
        emit status(run.fellBack
                        ? QStringLiteral("직접 거래 포함 재조회 중... %1/%2").arg(p.fetched).arg(p.requested)
                        : QStringLiteral("시세 확인중... %1/%2").arg(p.fetched).arg(p.requested));
    };

    // 같은 조건을 1분 안에 다시 조회하면 요청 안 보내고 저장한 결과 (요청 제한 절약)
    const QString key = QStringLiteral("%1|%2|%3|%4|").arg(gi(t.game)).arg(li(lang)).arg(t.league).arg(run.req.count) +
                        QString::fromUtf8(QJsonDocument(run.req.query).toJson(QJsonDocument::Compact));
    if (const Cached* c = cached(key)) {
        const auto result = std::get<TradePort::PriceProgress>(c->result);
        onProgress(result);
        finishNormal(run, ex, result, QString());
        return;
    }
    m_port->priceCheck(
        t.game, lang, t.league, run.req.query, run.req.count, onProgress,
        [this, key, run, ex](const TradePort::PriceProgress& all, const QString& error) {
            if (error.isEmpty())
                m_cache.insert(key, {m_clock(), all});
            finishNormal(run, ex, all, error);
        },
        run.token);
}

void PriceSession::finishNormal(const Run& run, const ExchangePart& ex, const TradePort::PriceProgress& all,
                                const QString& error)
{
    if (run.token != m_token)
        return;
    if (run.revision != m_revision) {
        m_token = 0;
        m_lookupActive = false;
        return;
    }
    // 즉시 구입만 결과가 0건이면 직접 거래 포함 쿼리로 1회 자동 재조회
    if (error.isEmpty() && all.total == 0 && all.listings.isEmpty() && !run.fellBack &&
        !run.req.fallbackQuery.isEmpty()) {
        Run fb = run;
        fb.req.query = run.req.fallbackQuery;
        fb.req.fallbackQuery = {};
        fb.fellBack = true;
        emit status(QStringLiteral("즉시 구입 0건 · 직접 거래 포함 재조회 중..."));
        runNormal(fb, ex);
        return;
    }
    m_token = 0;
    m_lookupActive = false;
    const Game g = run.target.game;
    const Lang lang = run.req.lang;
    emit listingsForIcon(run.req.item, all.listings);
    if (!error.isEmpty() && all.listings.isEmpty() && ex.amount <= 0) {
        if (all.search.tooComplex) {
            emit idle(QStringLiteral("검색 조건이 복잡합니다. 거래소에 로그인해 다시 검색하세요."));
            emit searchTooComplex(g, lang, run.target.league, run.req.query);
        } else if (all.search.invalidQuery) {
            emit idle(QStringLiteral("시세 조회 실패 · 검색 거절, 리그 다시 확인 중"),
                      QStringLiteral("%1\n리그 '%2'이(가) 끝났을 수 있어 리그 목록을 다시 확인합니다.").arg(error, run.target.league));
            emit searchRejected(g, run.target.league);
        } else {
            emit idle(QStringLiteral("시세 조회 실패 · %1").arg(briefError(error)), error);
            if (all.search.unreachable)
                emit serverUnreachable(g, lang);
        }
        return;
    }
    const QString dist =
        PriceSummary::summarize(all.listings, [this, g, lang](const QString& id) { return name(g, lang, id); });
    PriceOutcome out;
    out.fellBack = run.fellBack;
    out.total = all.total;
    if (all.listings.isEmpty()) {
        if (!error.isEmpty())
            out.summary = QStringLiteral("일반 검색 실패");
        else if (all.total == 0)
            out.summary = run.fellBack ? QStringLiteral("웹 매물이 없습니다 (직접 거래 포함)")
                                       : QStringLiteral("웹 매물이 없습니다");
        else
            out.summary = QStringLiteral("가격이 붙은 매물이 없습니다");
    } else {
        const Estimate e = estimatePrice(all.listings, run.rates);
        if (e.ok) {
            out.summary = formatEstimate(e, run.rates, all.total);
            out.note = displayPrice(e.value, run.rates);
        } else {
            out.summary = dist; // 추정이 안 되면 분포 요약
        }
    }
    if (run.withExchange) {
        // 일반 매물이 없으면(즉시 구입 화폐 등) 교환 요약만, 있으면 뒤에 덧붙임
        if (all.listings.isEmpty() && ex.amount > 0)
            out.summary = ex.summary;
        else if (!ex.summary.isEmpty())
            out.summary += QStringLiteral(" · ") + ex.summary;
        if (out.note.amount <= 0 && ex.amount > 0)
            out.note = PriceTag{ex.amount, ex.currency};
    }
    const int loaded = static_cast<int>(all.listings.size());
    out.count = QStringLiteral("%1/%2 검색").arg(loaded).arg(all.total);
    if (run.withExchange && ex.count >= 0)
        out.count += QStringLiteral(" · 교환 %1건").arg(ex.count);
    if (run.fellBack)
        out.count += QStringLiteral(" · 직접 거래 포함");
    if (all.search.tooComplex)
        out.count += QStringLiteral(" · 일반 검색은 거래소 로그인 필요");
    if (!dist.isEmpty())
        out.tooltip = QStringLiteral("분포: ") + dist;
    emit done(out);
    if (all.search.tooComplex)
        emit searchTooComplex(g, lang, run.target.league, run.req.query);
    if (!all.search.ids.isEmpty() && all.fetched < all.total) {
        Pages p;
        p.game = g;
        p.server = lang;
        p.rates = run.rates;
        p.search = all.search;
        p.next = all.fetched;
        p.loaded = loaded;
        p.exchangeCount = run.withExchange ? ex.count : -1;
        p.fellBack = run.fellBack;
        m_pages = p;
        emitPageStatus(error.isEmpty() ? QString() : QStringLiteral("추가 조회 실패"));
    }
}

void PriceSession::appendListings(Game g, Lang server, const Rates& rates, const QVector<Listing>& listings)
{
    QStringList currencies;
    for (const Listing& l : listings) {
        if (!currencies.contains(l.currency))
            currencies << l.currency;
    }
    if (!currencies.isEmpty())
        emit currenciesNeeded(g, server, currencies);
    const QDateTime now = QDateTime::fromMSecsSinceEpoch(m_clock()).toUTC();
    for (const Listing& l : listings) {
        PriceRow pr;
        pr.priceText = PriceSummary::formatAmount(l.amount) + QLatin1Char(' ') +
                       shortCurrencyName(l.currency).replace(QLatin1Char('-'), QLatin1Char(' '));
        pr.conversionText = formatConversion(l.amount, l.currency, rates);
        pr.ilvlText = l.ilvl >= 0 ? QString::number(l.ilvl) : QString();
        pr.qualityText = l.quality >= 0 ? QString::number(l.quality) : QString();
        pr.dpsText = l.dps > 0 ? QString::number(l.dps, 'f', 1) : QString();
        pr.kindText = QStringLiteral("일반");
        pr.agoText = PriceSummary::ago(l.indexed, now);
        pr.account = l.account;
        pr.tooltip = PriceSummary::listingTooltip(l);
        if (pr.tooltip.isEmpty())
            pr.tooltip = name(g, server, l.currency);
        pr.amount = l.amount;
        pr.currency = l.currency;
        pr.dim = l.indexed.isValid() && l.indexed.daysTo(now) >= 3; // 오래된 매물
        pr.online = l.online;
        emit row(pr);
    }
}

// ------------------------------------------------------------ 추가 조회

void PriceSession::loadMore()
{
    if (!m_pages || m_pages->loading)
        return;
    Pages& page = *m_pages;
    const QStringList ids = page.search.ids.mid(page.next, kPageSize);
    if (ids.isEmpty())
        return;
    page.loading = true;
    emitPageStatus(QStringLiteral("추가 조회 중..."));
    m_token = m_port->newToken();
    const quint64 token = m_token;
    m_port->fetchListings(page.game, page.server, page.search.id, ids,
        [this, token, count = static_cast<int>(ids.size())](const QVector<Listing>& listings, const QString& error) {
            if (token != m_token || !m_pages)
                return;
            m_token = 0;
            Pages& p = *m_pages;
            p.loading = false;
            if (!error.isEmpty()) {
                qWarning().noquote() << "listing page fetch failed:" << error;
                emitPageStatus(QStringLiteral("추가 조회 실패"));
                return;
            }
            appendListings(p.game, p.server, p.rates, listings);
            p.next += count;
            p.loaded += static_cast<int>(listings.size());
            emitPageStatus();
        }, token);
}

void PriceSession::emitPageStatus(const QString& message)
{
    if (!m_pages)
        return;
    const Pages& page = *m_pages;
    const int ids = static_cast<int>(page.search.ids.size());
    PricePageStatus s;
    s.hasMore = !page.loading && page.next < ids;
    s.loaded = page.loaded;
    s.total = page.search.total;
    s.exchangeCount = page.exchangeCount;
    s.fellBack = page.fellBack;
    const bool reachedServerLimit = page.next == ids && page.next < page.search.total;
    s.message = message.isEmpty() && reachedServerLimit ? QStringLiteral("거래소 제공 매물 끝") : message;
    emit pageStatus(s);
}

void PriceSession::onThrottled(int sec)
{
    if (m_pages && m_pages->loading)
        emitPageStatus(QStringLiteral("요청 제한 · %1초 대기").arg(sec));
    else if (m_token != 0)
        emit status(QStringLiteral("요청 제한 때문에 %1초 대기 중...").arg(sec));
}

} // namespace pts
