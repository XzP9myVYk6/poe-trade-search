// SPDX-License-Identifier: GPL-3.0-or-later
//
// 코어 테스트. 파서 테스트는 실제 거래소 데이터가 필요함:
//   PTS_TEST_DATA=<dir>  (안에 cache/poe1/en/stats.json 등)
// 없으면 해당 테스트는 SKIP.
#include "core/CheckedStore.h"
#include "core/ErrorText.h"
#include "core/ItemNames.h"
#include "core/Config.h"
#include "core/SearchDefaults.h"
#include "core/ItemParser.h"
#include "core/JsonUtil.h"
#include "core/Keywords.h"
#include "core/PriceEstimate.h"
#include "core/PriceSummary.h"
#include "core/QueryBuilder.h"
#include "core/RewardOcr.h"
#include "core/TextUtil.h"
#include "net/CurrencyExchange.h"
#include "net/DataManager.h"
#include "net/Endpoints.h"
#include "net/NinjaPrices.h"
#include "net/RateLimiter.h"
#include "net/TradeClient.h"
#include "net/Updater.h"
#include "ui/FilterValueStep.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QUrlQuery>
#include <QtTest>
#include <limits>

using namespace pts;

namespace {
QString fixture(const QString& name)
{
    // 저장소는 LF 지만 Windows(core.autocrlf)는 CRLF 로 체크아웃함 -> 테스트의 "\n" 치환이 안 먹지 않게 LF 로 통일
    // (실제 CRLF 클립보드 파싱은 corruptedFoulbornDefaults 에서 따로 확인)
    QFile f(QStringLiteral(PTS_FIXTURE_DIR "/") + name);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll()).remove(QLatin1Char('\r'));
}

const ParsedMod* findMod(const ParsedItem& it, const QString& statKey)
{
    for (const auto& m : it.mods) {
        if (m.statKey == statKey)
            return &m;
    }
    return nullptr;
}

QJsonObject searchFilters(const QJsonObject& query, const char* group)
{
    return query.value(QStringLiteral("filters")).toObject().value(QLatin1String(group)).toObject()
        .value(QStringLiteral("filters")).toObject();
}

QJsonObject activeStat(const QJsonObject& query, const char* id)
{
    const auto groups = query.value(QStringLiteral("stats")).toArray();
    for (const auto& group : groups) {
        for (const auto& value : group.toObject().value(QStringLiteral("filters")).toArray()) {
            const QJsonObject f = value.toObject();
            if (f.value(QStringLiteral("id")).toString() == QLatin1String(id) && !f.value(QStringLiteral("disabled")).toBool())
                return f;
        }
    }
    return {};
}
} // namespace

class TestCore : public QObject {
    Q_OBJECT

private:
    Keywords kw;
    GameDb dbs[2];
    CheckedStore checked;
    bool haveData = false;

    std::optional<ParsedItem> parseText(const QString& text, Game g, ParseOptions opt = {})
    {
        ItemParser p(kw, dbs, &checked);
        QString err;
        auto r = p.parse(text, g, opt, &err);
        if (!r)
            qWarning() << "parse failed" << err;
        return r;
    }

    std::optional<ParsedItem> parse(const QString& fx, Game g, ParseOptions opt = {})
    {
        ItemParser p(kw, dbs, &checked);
        QString err;
        auto r = p.parse(fixture(fx), g, opt, &err);
        if (!r)
            qWarning() << "parse failed" << fx << err;
        return r;
    }

    QJsonObject searchQuery(const ParsedItem& item, const ItemFilterState& state, bool useDb = true)
    {
        RequestContext ctx;
        ctx.server = item.lang;
        ctx.league = item.game == Game::Poe1 ? QStringLiteral("Covens") : QStringLiteral("Standard");
        ctx.forBrowser = false;
        const GameDb& gameDb = dbs[gi(item.game)];
        return buildTradeQuery(item, state, kw, useDb ? &gameDb : nullptr, ctx).query
            .value(QStringLiteral("query")).toObject();
    }

private slots:
    void initTestCase()
    {
        Q_INIT_RESOURCE(resources);
        QString err;
        QVERIFY2(kw.load(QStringLiteral(":/data/parser.json"), &err), qPrintable(err));
        const QString dir = qEnvironmentVariable("PTS_TEST_DATA");
        if (!dir.isEmpty()) {
            DataManager dm(dir, nullptr);
            haveData = dm.load(Game::Poe1, &dbs[0], kw, &err) && dm.load(Game::Poe2, &dbs[1], kw, &err);
        }
    }

    // ---------------- 데이터 없이 도는 테스트
    void currencyExchangeQuotes()
    {
        const auto hour = QDateTime::fromSecsSinceEpoch(3600, QTimeZone::utc());
        const QString thread = QStringLiteral("Metadata/Items/Threads/ThreadLegion");
        const QString chaos = QStringLiteral("Metadata/Items/Currency/CurrencyRerollRare");
        const QString divine = QStringLiteral("Metadata/Items/Currency/CurrencyModValues");
        const QString covens = QStringLiteral("Covens");
        const QString legion = QStringLiteral("legion-thread");
        auto market = [](const QString& league, QJsonObject volume) {
            return QJsonObject{{QStringLiteral("league"), league}, {QStringLiteral("volume_traded"), volume}};
        };
        const QJsonArray markets{
            market(covens, {{thread, 8}, {chaos, 0}}),
            market(covens, {{thread, 20}, {divine, 2}}),
            market(covens, {{divine, 3}, {chaos, 375}}),
            market(QStringLiteral("Standard"), {{thread, 4}, {chaos, 9}}),
        };
        const auto snapshot = CurrencyExchange::Snapshot::parse(
            hour, QJsonDocument(QJsonObject{{QStringLiteral("next_change_id"), 7200},
                                          {QStringLiteral("markets"), markets}}).toJson());
        QVERIFY(snapshot);
        const auto converted = snapshot->quote(Game::Poe1, covens, legion);
        QVERIFY(converted);
        QCOMPARE(converted->chaos, 12.5);
        QCOMPARE(converted->volume, 20);
        QVERIFY(converted->converted);
        QCOMPARE(converted->hour, hour);

        const auto direct = snapshot->quote(Game::Poe1, QStringLiteral("Standard"), legion);
        QVERIFY(direct);
        QCOMPARE(direct->chaos, 2.25);
        QVERIFY(!direct->converted);
        QVERIFY(!snapshot->quote(Game::Poe1, QStringLiteral("Hardcore"), legion));
        QVERIFY(!snapshot->quote(Game::Poe2, covens, legion));
        QVERIFY(CurrencyExchange::supports(Game::Poe2, QStringLiteral("divine")));
        QVERIFY(!CurrencyExchange::Snapshot::parse(hour, R"({"next_change_id":3600,"markets":[]})"));
        QVERIFY(!CurrencyExchange::Snapshot::parse(hour, R"({"next_change_id":7200,"markets":{}})"));
    }

    void filterWheelSteps()
    {
        QCOMPARE(filterValueStep(26.0, 40.0, 1, false), 27.0);
        QCOMPARE(filterValueStep(26.0, 40.0, -2, true), 6.0);
        QCOMPARE(filterValueStep(std::nullopt, 40.0, -1, false), 39.0);
        QCOMPARE(filterValueStep(std::nullopt, 1.25, 1, false), 1.35);
        QCOMPARE(filterValueStep(2.0, 1.25, -1, true), 1.0);
        QCOMPARE(filterValueStep(1.25, 0.0, 1, true), 2.25);
        QCOMPARE(filterValueStep(-0.25, std::nullopt, -1, false), -0.35);
        QCOMPARE(filterValueStep(std::nullopt, std::nullopt, 1, false), 1.0);
    }

    void configAutoPriceRefresh()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("Config.txt"));
        QVERIFY(json::writeFile(path, QJsonDocument(QJsonObject{
                                          {QStringLiteral("config_version"), Config::kConfigVersion}}),
                                true, false, nullptr));
        Config config;
        QVERIFY(config.load(path));
        QVERIFY(config.autoPriceRefresh);
        QVERIFY(config.exchangeSearch);
        QVERIFY(!config.migrated);

        config.autoPriceRefresh = false;
        config.exchangeSearch = false;
        QVERIFY(config.save(path));
        Config reloaded;
        QVERIFY(reloaded.load(path));
        QVERIFY(!reloaded.autoPriceRefresh);
        QVERIFY(!reloaded.exchangeSearch);
    }

    // 일괄 교환 시세에서 낼 화폐: 기준 화폐, 기준 화폐 자신이면 신성
    void exchangePayCurrency()
    {
        QCOMPARE(Rates::exchangePayFor(Game::Poe1, QStringLiteral("alch")), QStringLiteral("chaos"));
        QCOMPARE(Rates::exchangePayFor(Game::Poe1, QStringLiteral("screaming-invitation")), QStringLiteral("chaos"));
        QCOMPARE(Rates::exchangePayFor(Game::Poe1, QStringLiteral("chaos")), QStringLiteral("divine"));
        QCOMPARE(Rates::exchangePayFor(Game::Poe2, QStringLiteral("chaos")), QStringLiteral("exalted"));
        QCOMPARE(Rates::exchangePayFor(Game::Poe2, QStringLiteral("exalted")), QStringLiteral("divine"));
    }

    void normalize()
    {
        QCOMPARE(text::normalizeStat(QStringLiteral("+41 to maximum Life")), QStringLiteral("# to maximum life"));
        QCOMPARE(text::normalizeStat(QStringLiteral("+#% to Fire Resistance")), QStringLiteral("#% to fire resistance"));
        QCOMPARE(text::normalizeStat(QStringLiteral("Adds 10 to 20  Fire Damage")), QStringLiteral("adds # to # fire damage"));
        QCOMPARE(text::normalizeStat(QStringLiteral("a 1\nb  -2.5")), QStringLiteral("a #\nb #"));
        const auto t = text::tokens(QStringLiteral("Adds -5 to +10.5 #"));
        QCOMPARE(t.size(), 3);
        QCOMPARE(t[0].value, -5.0);
        QCOMPARE(t[1].value, 10.5);
        QVERIFY(t[2].hash);
        QCOMPARE(text::stripAdvancedRanges(QStringLiteral("+64(60-69) to maximum Life")), QStringLiteral("+64 to maximum Life"));
        QCOMPARE(text::stripAdvancedRanges(QStringLiteral("+38(36-41)% to Fire")), QStringLiteral("+38% to Fire"));
        QCOMPARE(text::stripDashSuffix(QStringLiteral("10% more Damage — Unscalable Value")), QStringLiteral("10% more Damage"));
        QCOMPARE(text::digitsOnly(QStringLiteral("+20% (augmented)")), QStringLiteral("20"));
        QCOMPARE(text::digitsOnly(QStringLiteral("20 (Max)")), QStringLiteral("20"));
    }

    void lenientJson()
    {
        const QByteArray in = "\xEF\xBB\xBF{\"a\": [1, 2,], // c\n \"b\": \"x,]\",}";
        QString err;
        const QJsonDocument d = json::parseLenient(in, &err);
        QVERIFY2(!d.isNull(), qPrintable(err));
        QCOMPARE(d.object().value(QStringLiteral("a")).toArray().size(), 2);
        QCOMPARE(d.object().value(QStringLiteral("b")).toString(), QStringLiteral("x,]"));
    }

    // 용병 소환장: 빌드 type, 기술 AND, 3등급 보조 AND, 1·2등급 보조는 count 그룹 하나
    void mercenaryWarrant()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        struct Case {
            const char* file;
            const char* build;
        };
        for (const Case c : {Case{"poe1_ko_warrant_bleed.txt", "PhysicalDuelistBleed"},
                             Case{"poe1_ko_warrant_abyss.txt", "AbyssalTemplar"},
                             Case{"poe1_ko_warrant_noble.txt", nullptr}}) {
            auto it = parse(QString::fromLatin1(c.file), Game::Poe1);
            QVERIFY2(it, c.file);
            QVERIFY2(it->isWarrant, c.file);
            QCOMPARE(it->disc, QStringLiteral("mercenary_warrant"));
            if (c.build)
                QCOMPARE(it->type, QString::fromLatin1(c.build));
            else
                QVERIFY2(it->type.endsWith(QStringLiteral("Noble")), qPrintable(it->type));
            int skills = 0;
            for (const ParsedMod& m : it->mods) {
                QVERIFY2(!m.unmatched, qPrintable(m.raw));
                QCOMPARE(m.checked, m.tier == 0); // 기본은 기술만, 보조 기술은 꺼 둠
                if (m.tier == 0)
                    ++skills;
            }
            QCOMPARE(skills, 6);

            QCOMPARE(searchQuery(*it, defaultFilterState(*it)).value(QStringLiteral("stats")).toArray().size(), 1);
            ParsedItem on = *it; // 보조 기술을 다 켠 경우
            for (ParsedMod& m : on.mods)
                m.checked = true;
            const ItemFilterState st = defaultFilterState(on);
            const QJsonObject q = searchQuery(on, st);
            const QJsonObject type = q.value(QStringLiteral("type")).toObject();
            QCOMPARE(type.value(QStringLiteral("option")).toString(), on.type);
            QCOMPARE(type.value(QStringLiteral("discriminator")).toString(), QStringLiteral("mercenary_warrant"));
            const QJsonArray groups = q.value(QStringLiteral("stats")).toArray();
            QVERIFY(groups.size() <= 2); // 비로그인 한도 안
            QSet<QString> andIds;
            for (const QJsonValue f : groups.at(0).toObject().value(QStringLiteral("filters")).toArray()) {
                const QString id = f.toObject().value(QStringLiteral("id")).toString();
                QVERIFY2(!andIds.contains(id), qPrintable(id));
                andIds.insert(id);
            }
            QVERIFY(andIds.size() >= 6);
            if (groups.size() == 2) {
                const QJsonObject cg = groups.at(1).toObject();
                QCOMPARE(cg.value(QStringLiteral("type")).toString(), QStringLiteral("count"));
                const int min = cg.value(QStringLiteral("value")).toObject().value(QStringLiteral("min")).toInt();
                const QJsonArray fs = cg.value(QStringLiteral("filters")).toArray();
                QVERIFY(min >= 1 && min <= fs.size());
                QSet<QString> ids;
                for (const QJsonValue f : fs) {
                    const QString id = f.toObject().value(QStringLiteral("id")).toString();
                    QVERIFY2(!ids.contains(id) && !andIds.contains(id), qPrintable(id));
                    ids.insert(id);
                }
            }
        }

        // 사혈자: 2등급 보조를 하나 끄면 count 최소값이 줄어듦 (같은 보조가 두 기술에 있으면 하나로 셈)
        auto b = parse(QStringLiteral("poe1_ko_warrant_bleed.txt"), Game::Poe1);
        QVERIFY(b);
        for (ParsedMod& m : b->mods)
            m.checked = true;
        auto countMin = [&](const ParsedItem& item) {
            const QJsonArray g = searchQuery(item, defaultFilterState(item)).value(QStringLiteral("stats")).toArray();
            return g.size() < 2 ? 0 : g.at(1).toObject().value(QStringLiteral("value")).toObject().value(QStringLiteral("min")).toInt();
        };
        const int before = countMin(*b);
        QVERIFY(before > 0);
        ParsedItem off = *b;
        for (ParsedMod& m : off.mods) {
            if (!m.anyOf.isEmpty() && m.text.startsWith(QStringLiteral("출혈 확률"))) {
                m.checked = false;
                break;
            }
        }
        QCOMPARE(countMin(off), before - 1);

        // 등급 모드: 0 정확히 / 1 이상 (기본) / 2 이상 + 2개까지 빠져도 됨. 셋 다 같은 개수를 세고 1·2 는 후보 id 가 더 많음
        auto countGroup = [&](int mode) {
            ParsedItem item = *b;
            applyWarrantTier(item, static_cast<WarrantTier>(mode));
            if (item.warrantMode != mode)
                return QJsonObject();
            const QJsonArray g = searchQuery(item, defaultFilterState(item)).value(QStringLiteral("stats")).toArray();
            return g.size() < 2 ? QJsonObject() : g.at(1).toObject();
        };
        auto minOf = [](const QJsonObject& g) { return g.value(QStringLiteral("value")).toObject().value(QStringLiteral("min")).toInt(); };
        const QJsonObject exact = countGroup(0), atLeast = countGroup(1), wide = countGroup(2);
        QCOMPARE(b->warrantMode, 1);
        QCOMPARE(minOf(atLeast), before);
        QCOMPARE(minOf(atLeast), 11); // 사혈자: 서로 다른 보조 기술 11개 (거래소 실측: 매물 4)
        QCOMPARE(minOf(exact), 11);
        QCOMPARE(minOf(wide), 9);
        QVERIFY(exact.value(QStringLiteral("filters")).toArray().size()
                < atLeast.value(QStringLiteral("filters")).toArray().size());

        // 영문 문구: 빌드 / 레벨 / 기술마다 구분선 / 보조 기술은 "(Tier: N)"
        QCOMPARE(b->mercenaryLevel, 83);
        const QString en = warrantEnglishText(*b, dbs[0][Lang::En]);
        QVERIFY2(en.startsWith(QStringLiteral("Item Class: Map Fragments\nRarity: Normal\nMercenary Warrant\n--------\n"
                                              "Build: Bloodletter\nMercenary Level: 83\n--------\nBloodthirst\n")),
                 qPrintable(en));
        QCOMPARE(en.count(QStringLiteral("--------")), 7);
        QCOMPARE(en.count(QStringLiteral("(Tier: ")), b->mods.size() - 6);
        QVERIFY(!en.contains(QStringLiteral("(Tier ")));
        QVERIFY(warrantEnglishText(*parse(QStringLiteral("poe1_ko_unique_claw.txt"), Game::Poe1), dbs[0][Lang::En]).isEmpty());
    }

    // 코드 점검(v0.0.48)에서 찾은 코어 버그 회귀 테스트
    void auditCoreFixes()
    {
        // 끝 콤마 뒤 주석
        QString err;
        const QJsonDocument lj = json::parseLenient("{ \"x\": true, // c\n}", &err);
        QVERIFY2(!lj.isNull(), qPrintable(err));
        QVERIFY(lj.object().value(QStringLiteral("x")).toBool());

        // 희귀도를 꺼도 고유 아이템 이름은 보냄
        ParsedItem u;
        u.name = QStringLiteral("Headhunter");
        u.type = QStringLiteral("Leather Belt");
        u.rarityId = QStringLiteral("unique");
        QCOMPARE(searchQuery(u, {}, false).value(QStringLiteral("name")).toString(), QStringLiteral("Headhunter"));
        u.rarityId = QStringLiteral("rare");
        QVERIFY(!searchQuery(u, {}, false).contains(QStringLiteral("name")));

        // 베이스 기준 레벨: 부분 문자열(Silk Gloves ⊂ Fingerless Silk Gloves)로 맞추지 않음
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString cp = tmp.filePath(QStringLiteral("checked.json"));
        {
            QFile f(cp);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{\"bases\":[{\"id\":\"all\",\"key\":\"Fingerless Silk Gloves(84)/Silk Slippers(80)/\"}]}");
        }
        CheckedStore cs;
        QVERIFY(cs.load(cp));
        QCOMPARE(cs.baseMinLevel(QStringLiteral("Silk Gloves"), {}), -1);
        QCOMPARE(cs.baseMinLevel(QStringLiteral("Fingerless Silk Gloves"), {}), 84);
        QCOMPARE(cs.baseMinLevel(QStringLiteral("Silk Slippers"), {}), 80);

        // 한국어 경로석은 PoE2
        const QString way = QStringLiteral("아이템 종류: 경로석\n아이템 희귀도: 일반\n경로석 (15등급)\n--------\n경로석 등급: 15\n--------\n아이템 레벨: 79\n--------\n");
        ItemParser gp(kw, dbs, &checked);
        QCOMPARE(gp.guessGame(way, Game::Poe1), Game::Poe2);

        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        // 분류 검색(이름·베이스 안 보냄)이면 번역 실패로 서버를 바꾸지 않음
        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::Ko;
        it.rarityId = QStringLiteral("rare");
        it.type = QStringLiteral("없는 베이스");
        it.category = QStringLiteral("armour.gloves");
        it.isGear = true;
        ItemFilterState st = defaultFilterState(it);
        st.byCategory = true;
        RequestContext ctx;
        ctx.server = Lang::En;
        QCOMPARE(buildTradeQuery(it, st, kw, &dbs[0], ctx).server, Lang::En);
        st.byCategory = false;
        st.useType = true;
        QCOMPARE(buildTradeQuery(it, st, kw, &dbs[0], ctx).server, Lang::Ko); // 베이스를 보내야 하면 그대로 아이템 언어로

        // 정확 프리셋에서도 분열 속성 없음 줄을 끄면 분열 제외 안 넣음
        auto gl = parse(QStringLiteral("poe1_ko_rare_gloves_q30.txt"), Game::Poe1);
        QVERIFY(gl);
        ItemFilterState es;
        const ParsedItem ex = applyPreset(*gl, Preset::Exact, 0, &es);
        QVERIFY(es.exact);
        ctx.server = Lang::Ko;
        QVERIFY(searchFilters(searchQuery(ex, es), "misc_filters").contains(QStringLiteral("fractured_item")));
        es.notFractured = false;
        QVERIFY(!searchFilters(searchQuery(ex, es), "misc_filters").contains(QStringLiteral("fractured_item")));

        // 경로석: 아이템 레벨 줄이 하나만
        auto w = parseText(way, Game::Poe2);
        QVERIFY(w);
        QVERIFY(w->isWaystone);
        int ilvlRows = 0;
        for (const auto& pr : w->props)
            ilvlRows += pr.key == QStringLiteral("ilvl");
        QCOMPARE(ilvlRows, 0);
    }

    // 감사(Neon) 지적: 교환 응답 검증, fetch 이름 태그, 브라우저 리다이렉트 인코딩
    void auditNetFixes()
    {
        const auto html = TradeClient::parseExchangeReply(QByteArray("<html>Cloudflare</html>"));
        QVERIFY(!html.error.isEmpty());
        const auto noResult = TradeClient::parseExchangeReply(QByteArray("{\"id\":\"x\"}"));
        QVERIFY(!noResult.error.isEmpty());
        const auto ok = TradeClient::parseExchangeReply(QByteArray("{\"id\":\"abc\",\"result\":{},\"total\":0}"));
        QVERIFY2(ok.error.isEmpty(), qPrintable(ok.error));
        QCOMPARE(ok.id, QStringLiteral("abc"));

        QJsonObject price{{QStringLiteral("amount"), 1}, {QStringLiteral("currency"), QStringLiteral("chaos")}};
        QJsonObject listing{{QStringLiteral("price"), price}};
        QJsonObject item{{QStringLiteral("name"), QStringLiteral("<<set:MS>><<set:M>><<set:S>>공포의 손아귀")},
                         {QStringLiteral("baseType"), QStringLiteral("<<set:MS>>거미줄 장갑")}};
        const QJsonArray arr{QJsonObject{{QStringLiteral("listing"), listing}, {QStringLiteral("item"), item}}};
        const auto ls = TradeClient::parseFetchListings(arr);
        QCOMPARE(ls.size(), 1);
        QCOMPARE(ls[0].itemName, QStringLiteral("공포의 손아귀"));
        QCOMPARE(ls[0].baseType, QStringLiteral("거미줄 장갑"));

        const QUrl u = endpoints::redirectSearch(Game::Poe1, Lang::En, QStringLiteral("Standard"),
                                                 QByteArray("{\"a\":\"1+1 50%\"}"));
        const QString q = u.toString(QUrl::FullyEncoded);
        QVERIFY2(q.contains(QStringLiteral("%2B")), qPrintable(q));
        QVERIFY2(q.contains(QStringLiteral("%25")), qPrintable(q));
        QVERIFY2(!q.contains(QLatin1Char('+')), qPrintable(q));
        QCOMPARE(QUrlQuery(u).queryItemValue(QStringLiteral("q"), QUrl::FullyDecoded),
                 QStringLiteral("{\"a\":\"1+1 50%\"}"));

        const auto exchange = TradeClient::exchangeQuery(QStringLiteral("exalted"), QStringLiteral("divine"));
        const auto exchangeUrl = endpoints::redirectExchange(Game::Poe2, Lang::Ko, QStringLiteral("Conquerors of Wraeclast"),
                                                              QJsonDocument(exchange).toJson(QJsonDocument::Compact));
        QCOMPARE(exchangeUrl.host(), QStringLiteral("poe.kakaogames.com"));
        QCOMPARE(exchangeUrl.path(), QStringLiteral("/trade2/exchange/poe2/Conquerors of Wraeclast"));
        QCOMPARE(QJsonDocument::fromJson(QUrlQuery(exchangeUrl).queryItemValue(QStringLiteral("q"), QUrl::FullyDecoded).toUtf8())
                     .object(), exchange);
    }

    void searchComplexityError()
    {
        const QByteArray body =
            R"({"error":{"code":2,"message":"Query is too complex. Please reduce the amount of filters used.\nLogging in will increase this limit."}})";
        const QString error = QStringLiteral("Search failed");
        QVERIFY(TradeClient::parseSearchReply(400, body, error).tooComplex);
        QVERIFY(!TradeClient::parseSearchReply(429, body, error).tooComplex);
        QVERIFY(!TradeClient::parseSearchReply(400, R"({"error":{"code":2,"message":"Invalid query"}})", error)
                     .tooComplex);
    }

    // 한/영 거래소 목록 크기가 달라 순번 매칭이 안 될 때(카카오 데이터만 못 받은 경우 등)
    // APT/EE2 ko/items.ndjson 의 refName 으로 이름을 바꿈. 바꾼 이름이 대상 목록에 있어야 함
    void translateItemFallsBackToNameMap()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        auto write = [&](const QString& sub, const QByteArray& items) {
            QDir d(tmp.filePath(sub));
            QVERIFY(d.mkpath(QStringLiteral(".")));
            QVERIFY(json::writeRaw(d.filePath(QStringLiteral("stats.json")),
                                   "{\"result\":[{\"id\":\"explicit\",\"label\":\"E\",\"entries\":[{\"id\":\"explicit.stat_1\",\"text\":\"+# to Life\"}]}]}"));
            QVERIFY(json::writeRaw(d.filePath(QStringLiteral("items.json")), items));
        };
        // 영문(새 리그)에만 고유가 하나 더 있음 -> armour 그룹 크기가 달라 순번 매칭 포기
        write(QStringLiteral("ko"), "{\"result\":[{\"id\":\"armour\",\"entries\":["
                                    "{\"type\":\"방울 문양 방패\",\"text\":\"방울 문양 방패\"},"
                                    "{\"type\":\"방울 문양 방패\",\"name\":\"아르듀라의 문양\",\"flags\":{\"unique\":true}}]}]}");
        write(QStringLiteral("en"), "{\"result\":[{\"id\":\"armour\",\"entries\":["
                                    "{\"type\":\"Jingling Crest Shield\",\"text\":\"Jingling Crest Shield\"},"
                                    "{\"type\":\"Hardwood Targe\",\"name\":\"New Unique\",\"flags\":{\"unique\":true}},"
                                    "{\"type\":\"Jingling Crest Shield\",\"name\":\"Crest of Ardura\",\"flags\":{\"unique\":true}}]}]}");
        GameDb db;
        QVERIFY(db[Lang::Ko].load(tmp.filePath(QStringLiteral("ko"))));
        QVERIFY(db[Lang::En].load(tmp.filePath(QStringLiteral("en"))));
        QString t, n;
        QVERIFY(!db.translateItem(Lang::Ko, Lang::En, QStringLiteral("방울 문양 방패"), QStringLiteral("아르듀라의 문양"), &t, &n));

        const QString nf = tmp.filePath(QStringLiteral("names-ko.ndjson"));
        QVERIFY(json::writeRaw(nf,
            "{\"name\": \"방울 문양 방패\", \"refName\": \"Jingling Crest Shield\", \"namespace\": \"ITEM\"}\n"
            "{\"name\": \"아르듀라의 문양\", \"refName\": \"Crest of Ardura\", \"namespace\": \"UNIQUE\", \"unique\": {\"base\": \"Jingling Crest Shield\"}}\n"
            "{\"name\": \"없는 고유\", \"refName\": \"Missing Unique\", \"namespace\": \"UNIQUE\"}\n"));
        QVERIFY(db.koNames.load(nf));
        QVERIFY(db.translateItem(Lang::Ko, Lang::En, QStringLiteral("방울 문양 방패"), QStringLiteral("아르듀라의 문양"), &t, &n));
        QCOMPARE(t, QStringLiteral("Jingling Crest Shield"));
        QCOMPARE(n, QStringLiteral("Crest of Ardura"));
        QVERIFY(db.translateItem(Lang::Ko, Lang::En, QStringLiteral("방울 문양 방패"), QString(), &t, &n));
        QCOMPARE(t, QStringLiteral("Jingling Crest Shield"));
        QVERIFY(n.isEmpty());
        // 반대 방향 (영문 아이템 -> 카카오)
        QVERIFY(db.translateItem(Lang::En, Lang::Ko, QStringLiteral("Jingling Crest Shield"), QStringLiteral("Crest of Ardura"), &t, &n));
        QCOMPARE(t, QStringLiteral("방울 문양 방패"));
        QCOMPARE(n, QStringLiteral("아르듀라의 문양"));
        // 대상 목록에 없는 이름이면 실패 (거래소가 모르는 이름으로 검색하지 않게)
        QVERIFY(!db.translateItem(Lang::Ko, Lang::En, QStringLiteral("방울 문양 방패"), QStringLiteral("없는 고유"), &t, &n));
    }

    // 팝업 아래 줄이 길어지지 않게 오류는 짧은 이유로 (원문은 툴팁)
    void briefErrorIsShort()
    {
        QCOMPARE(briefError(QStringLiteral("카카오 거래소가 응답하지 않습니다")), QStringLiteral("카카오 거래소 응답 없음"));
        QCOMPARE(briefError(QStringLiteral("HTTP 502: Error 502: Bad gateway")), QStringLiteral("서버 오류 (HTTP 502)"));
        QCOMPARE(briefError(QStringLiteral("HTTP 524: error code: 524")), QStringLiteral("서버 오류 (HTTP 524)"));
        QCOMPARE(briefError(QStringLiteral("HTTP 403")), QStringLiteral("요청 거절 (HTTP 403)"));
        QCOMPARE(briefError(QStringLiteral("Operation canceled")), QStringLiteral("응답 시간 초과"));
        QCOMPARE(briefError(QStringLiteral("Socket operation timed out")), QStringLiteral("응답 시간 초과"));
        QCOMPARE(briefError(QStringLiteral("Host poe.kakaogames.com not found")), QStringLiteral("연결 실패 (인터넷 확인)"));
        QCOMPARE(briefError(QStringLiteral("Connection refused")), QStringLiteral("연결 실패 (인터넷 확인)"));
        QCOMPARE(briefError(QStringLiteral("Error transferring https://poe.kakaogames.com/api/trade2/search/poe2/Conquerors of Wraeclast - server replied: ")),
                 QStringLiteral("서버 오류"));
        QCOMPARE(briefError(QStringLiteral("Error transferring https://x/y - server replied: Not Found")), QStringLiteral("서버 오류 (Not Found)"));
        QCOMPARE(briefError(QStringLiteral("요청이 너무 많습니다 (요청 제한)")), QStringLiteral("요청 제한 (잠시 후 다시)"));
        QCOMPARE(briefError(QStringLiteral("Invalid query")), QStringLiteral("검색 거절 (Invalid query)"));
        const QString longMsg = QString(80, QLatin1Char('x'));
        QCOMPARE(briefError(longMsg).size(), 41);
        QVERIFY(briefError(longMsg).endsWith(QChar(0x2026)));
    }

    void httpErrorTextShowsStatus()
    {
        const QString qt = QStringLiteral("Error transferring https://x - server replied: ");
        QCOMPARE(TradeClient::httpErrorText(0, {}, QStringLiteral("Connection timed out")), QStringLiteral("Connection timed out"));
        QCOMPARE(TradeClient::httpErrorText(404, {}, qt), QStringLiteral("HTTP 404"));
        QCOMPARE(TradeClient::httpErrorText(503, "<html><head><title> Service\n Unavailable </title></head><body>x</body></html>", qt),
                 QStringLiteral("HTTP 503: Service Unavailable"));
        QCOMPARE(TradeClient::httpErrorText(403, "<html><body>blocked</body></html>", qt), QStringLiteral("HTTP 403"));
        QCOMPARE(TradeClient::httpErrorText(400, "bad league", qt), QStringLiteral("HTTP 400: bad league"));
        const QByteArray cloudflare = "{\"type\":\"https://developers.cloudflare.com/x\",\"title\":\"Error 502: Bad gateway\",\"status\":502}";
        QCOMPARE(TradeClient::httpErrorText(502, cloudflare, qt),
                 QStringLiteral("HTTP 502: Error 502: Bad gateway"));
        QCOMPARE(TradeClient::httpErrorText(524, "error code: 524", qt), QStringLiteral("HTTP 524: error code: 524"));
    }

    // 서버가 죽었을 때(5xx, 연결 실패·시간 초과)만 '응답 없음'으로 봄. 카카오/GGG 호스트만 추적
    void serverUnreachableDetection()
    {
        const QString err = QStringLiteral("x");
        QVERIFY(TradeClient::parseSearchReply(524, "error code: 524", err).unreachable);
        QVERIFY(TradeClient::parseSearchReply(503, {}, err).unreachable);
        QVERIFY(TradeClient::parseSearchReply(0, {}, QStringLiteral("Operation canceled")).unreachable);
        QVERIFY(!TradeClient::parseSearchReply(400, R"({"error":{"code":2,"message":"Invalid query"}})", err).unreachable);
        const auto blocked = TradeClient::parseSearchReply(429, {}, err);
        QVERIFY(blocked.rateLimited);
        QVERIFY(!blocked.unreachable);
        QVERIFY(!TradeClient::parseSearchReply(503, {}, err).rateLimited);
        QVERIFY(!TradeClient::parseSearchReply(200, R"({"id":"a","total":0,"result":[]})", QString()).unreachable);

        QCOMPARE(TradeClient::serverOf(endpoints::search(Game::Poe2, Lang::Ko, QStringLiteral("Standard"))), std::optional<Lang>(Lang::Ko));
        QCOMPARE(TradeClient::serverOf(endpoints::search(Game::Poe2, Lang::En, QStringLiteral("Standard"))), std::optional<Lang>(Lang::En));
        QVERIFY(!TradeClient::serverOf(QUrl(QStringLiteral("https://raw.githubusercontent.com/a/b"))).has_value());
    }

    // 카카오를 '응답 없음'으로 본 동안엔 카카오 요청을 네트워크로 보내지 않고 바로 실패시킴 (취소한 건 콜백 없음)
    void downServerRequestsFailFast()
    {
        TradeClient client;
        QVERIFY(!client.isServerDown(Lang::Ko));
        client.markServerDown(Lang::Ko);
        QVERIFY(client.isServerDown(Lang::Ko));
        QVERIFY(!client.isServerDown(Lang::En));

        int status = -1;
        QString error;
        bool called = false;
        client.post(TradeClient::Policy::Search, endpoints::search(Game::Poe2, Lang::Ko, QStringLiteral("Standard")), "{}",
                    [&](int s, const QByteArray&, const QString& e) { called = true; status = s; error = e; }, client.newToken());
        bool cancelledCalled = false;
        const quint64 cancelled = client.newToken();
        client.post(TradeClient::Policy::Search, endpoints::search(Game::Poe2, Lang::Ko, QStringLiteral("Standard")), "{}",
                    [&](int, const QByteArray&, const QString&) { cancelledCalled = true; }, cancelled);
        client.cancel(cancelled);
        QVERIFY(!called); // 콜백은 비동기
        QTRY_VERIFY_WITH_TIMEOUT(called, 1000);
        QCOMPARE(status, 0);
        QVERIFY2(error.contains(QStringLiteral("카카오")), qPrintable(error));
        QVERIFY(TradeClient::parseSearchReply(status, {}, error).unreachable);
        QTest::qWait(50);
        QVERIFY(!cancelledCalled);
    }

    // 끝난 리그로 검색하면 거래소가 400 {"code":2,"message":"Invalid query"} 를 줌 -> 리그 재확인 대상
    void searchInvalidQueryError()
    {
        const QString error = QStringLiteral("Invalid query");
        const QByteArray invalid = R"({"error":{"code":2,"message":"Invalid query"}})";
        QVERIFY(TradeClient::parseSearchReply(400, invalid, error).invalidQuery);
        QVERIFY(!TradeClient::parseSearchReply(429, invalid, error).invalidQuery);
        QVERIFY(!TradeClient::parseSearchReply(400, R"({"error":{"code":1,"message":"Resource not found"}})", error)
                     .invalidQuery);
        // 복잡한 쿼리도 code 2 지만 따로 처리
        const QByteArray complex = R"({"error":{"code":2,"message":"Query is too complex. Please reduce the amount of filters used."}})";
        QVERIFY(!TradeClient::parseSearchReply(400, complex, error).invalidQuery);
    }

    void rateLimiter()
    {
        RateLimiter rl;
        const auto P = RateLimiter::Policy::Search;
        qint64 t = 1000000;
        for (int i = 0; i < 5; ++i) {
            QCOMPARE(rl.waitMs(P, t), qint64(0));
            rl.record(P, t);
            t += 100;
        }
        QVERIFY(rl.waitMs(P, t) > 9000); // 5:10 꽉 참
        QHash<QByteArray, QByteArray> h{{"X-Rate-Limit-Rules", "Ip"},
                                        {"X-Rate-Limit-Ip", "8:10:60"},
                                        {"X-Rate-Limit-Ip-State", "1:10:0"}};
        RateLimiter r2;
        r2.update(P, [&](const QByteArray& k) { return h.value(k); }, t);
        for (int i = 0; i < 8; ++i)
            r2.record(P, t + i);
        QVERIFY(r2.waitMs(P, t + 10) > 0);
        QHash<QByteArray, QByteArray> h3{{"X-Rate-Limit-Rules", "Ip"},
                                         {"X-Rate-Limit-Ip", "8:10:60"},
                                         {"X-Rate-Limit-Ip-State", "9:10:60"}};
        RateLimiter r3;
        r3.update(P, [&](const QByteArray& k) { return h3.value(k); }, t);
        QVERIFY(r3.waitMs(P, t) >= 59000);
    }

    void updaterVersions()
    {
        QVERIFY(Updater::isNewer(QStringLiteral("0.2.0"), QStringLiteral("v0.2.1")));
        QVERIFY(Updater::isNewer(QStringLiteral("0.2.0-ci.15"), QStringLiteral("v0.3.0")));
        QVERIFY(!Updater::isNewer(QStringLiteral("0.2.0"), QStringLiteral("v0.2.0")));
        QVERIFY(Updater::isNewer(QStringLiteral("0.0.9"), QStringLiteral("v0.0.10"))); // 문자열 비교면 거꾸로 됨
        QVERIFY(!Updater::isNewer(QStringLiteral("0.2.0-ci.15"), QStringLiteral("v0.2.0")));
        QVERIFY(!Updater::isNewer(QStringLiteral("0.10.0"), QStringLiteral("v0.9.9")));
        QVERIFY(!Updater::isNewer(QStringLiteral("0.2.0"), QStringLiteral("nightly")));

        // CI: 빌드에 박힌 버전이 태그 버전과 같아야 함 (pwsh 인자 쪼개짐 사고 방지)
        const QString expect = qEnvironmentVariable("PTS_EXPECT_VERSION");
        qInfo() << "built version" << Updater::currentVersion();
        if (!expect.isEmpty())
            QCOMPARE(Updater::currentVersion(), expect);
    }

    void endpointsUrls()
    {
        QCOMPARE(endpoints::search(Game::Poe1, Lang::En, QStringLiteral("Hardcore Covens")).toEncoded(),
                 QByteArray("https://www.pathofexile.com/api/trade/search/Hardcore%20Covens"));
        QCOMPARE(endpoints::search(Game::Poe2, Lang::Ko, QStringLiteral("Standard")).toString(),
                 QStringLiteral("https://poe.kakaogames.com/api/trade2/search/poe2/Standard"));
        QCOMPARE(endpoints::fetch(Game::Poe2, Lang::En, {QStringLiteral("a"), QStringLiteral("b")}, QStringLiteral("Q")).toString(),
                 QStringLiteral("https://www.pathofexile.com/api/trade2/fetch/a,b?query=Q&realm=poe2"));
        QCOMPARE(endpoints::webSearch(Game::Poe1, Lang::Ko, QStringLiteral("Standard"), QStringLiteral("abc")).toString(),
                 QStringLiteral("https://poe.kakaogames.com/trade/search/Standard/abc"));
    }

    void priceSummary()
    {
        QVector<Listing> v;
        for (double a : {1.0, 1.0, 2.0, 2.0, 2.0, 5.0}) {
            Listing l;
            l.amount = a;
            l.currency = QStringLiteral("chaos");
            v.push_back(l);
        }
        const QString s = PriceSummary::summarize(v, [](const QString&) { return QStringLiteral("카오스"); });
        QCOMPARE(s, QStringLiteral("1 카오스 ~ 5 카오스 = 2 카오스[3], 1 카오스[2]"));
        const QDateTime now = QDateTime::fromString(QStringLiteral("2026-11-26T12:00:00Z"), Qt::ISODate);
        QCOMPARE(PriceSummary::ago(now.addSecs(-300), now), QStringLiteral("5분 전"));
        QCOMPARE(PriceSummary::ago(QDateTime::fromString(QStringLiteral("2026-11-26T09:00:00+00:00"), Qt::ISODate), now),
                 QStringLiteral("3시간 전"));
    }

    void priceNoteAndDisplayPrice()
    {
        QCOMPARE(PriceSummary::formatAmount(13.0), QStringLiteral("13"));
        QCOMPARE(PriceSummary::formatAmount(1.5), QStringLiteral("1.5"));
        QCOMPARE(PriceSummary::formatAmount(10.04), QStringLiteral("10"));
        QCOMPARE(PriceSummary::formatAmount(0.25), QStringLiteral("0.25"));

        QCOMPARE(PriceSummary::priceNote(13, QStringLiteral("divine")), QStringLiteral("~b/o 13 divine"));
        QCOMPARE(PriceSummary::priceNote(1.5, QStringLiteral("chaos")), QStringLiteral("~b/o 1.5 chaos"));
        QCOMPARE(PriceSummary::priceNote(10.04, QStringLiteral("chaos")), QStringLiteral("~b/o 10.04 chaos"));
        QCOMPARE(PriceSummary::priceNote(12.25, QStringLiteral("divine")), QStringLiteral("~b/o 12.25 divine")); // 반올림 금지
        QCOMPARE(PriceSummary::priceNote(0.25, QStringLiteral("exalted")), QStringLiteral("~b/o 0.25 exalted"));
        QCOMPARE(PriceSummary::priceNote(12, QStringLiteral(" divine ")), QStringLiteral("~b/o 12 divine"));
        QVERIFY(PriceSummary::priceNote(0, QStringLiteral("chaos")).isEmpty());
        QVERIFY(PriceSummary::priceNote(-3, QStringLiteral("chaos")).isEmpty());
        QVERIFY(PriceSummary::priceNote(5, QString()).isEmpty());
        QVERIFY(PriceSummary::priceNote(5, QStringLiteral("   ")).isEmpty());
        QVERIFY(PriceSummary::priceNote(std::numeric_limits<double>::quiet_NaN(), QStringLiteral("chaos")).isEmpty());

        Rates r;
        r.base = QStringLiteral("chaos");
        r.toBase.insert(QStringLiteral("divine"), 200);
        const PriceTag pDiv = displayPrice(260, r);
        QVERIFY(pDiv.valid());
        QCOMPARE(pDiv.currency, QStringLiteral("divine"));
        QCOMPARE(PriceSummary::priceNote(pDiv.amount, pDiv.currency), QStringLiteral("~b/o 1.3 divine"));
        const PriceTag pChaos = displayPrice(34.6, r);
        QCOMPARE(PriceSummary::priceNote(pChaos.amount, pChaos.currency), QStringLiteral("~b/o 35 chaos"));
        const PriceTag pSmall = displayPrice(3.46, r);
        QCOMPARE(PriceSummary::priceNote(pSmall.amount, pSmall.currency), QStringLiteral("~b/o 3.5 chaos"));
        QVERIFY(!displayPrice(0, r).valid());
        QVERIFY(!displayPrice(10, Rates{}).valid());

        Rates poe2;
        poe2.base = QStringLiteral("exalted");
        poe2.toBase.insert(QStringLiteral("divine"), 150);
        const PriceTag pEx = displayPrice(45, poe2);
        QCOMPARE(PriceSummary::priceNote(pEx.amount, pEx.currency), QStringLiteral("~b/o 45 exalted"));
    }

    void listingFetchAndTooltip()
    {
        const QByteArray raw = R"JSON([
            {
                "listing": {
                    "indexed": "2026-11-26T10:00:00Z",
                    "account": { "name": "sellerA", "online": { "status": "afk" } },
                    "price": { "amount": 13, "currency": "divine" }
                },
                "item": {
                    "name": "<<set:MS>>공포의 손아귀",
                    "typeLine": "거미줄 장갑",
                    "baseType": "거미줄 장갑",
                    "frameType": 2,
                    "ilvl": 85,
                    "corrupted": true,
                    "fractured": true,
                    "properties": [
                        { "name": "퀄리티", "type": 6, "values": [["+30%", 1]] }
                    ],
                    "enchantMods": ["명중 시 칙령 발동"],
                    "implicitMods": ["총주교 고정 옵션"],
                    "fracturedMods": ["생명력 최대치 +119"],
                    "explicitMods": ["냉기 저항 +42%", "공격 속도 14% 증가"],
                    "craftedMods": ["화염 및 번개 저항 +15%"]
                }
            },
            {
                "listing": {
                    "indexed": "2026-11-26T11:00:00Z",
                    "account": { "name": "sellerB" },
                    "price": { "amount": 1.5, "currency": "chaos" }
                },
                "item": {
                    "typeLine": "Two-Stone Ring",
                    "baseType": "Two-Stone Ring",
                    "frameType": 1,
                    "ilvl": 78,
                    "duplicated": true,
                    "identified": false,
                    "explicitMods": ["+10 <Test> & Fire"]
                }
            }
        ])JSON";
        const QJsonArray arr = QJsonDocument::fromJson(raw).array();
        const QVector<Listing> ls = TradeClient::parseFetchListings(arr);
        QCOMPARE(ls.size(), 2);

        const Listing& a = ls[0];
        QCOMPARE(a.amount, 13.0);
        QCOMPARE(a.currency, QStringLiteral("divine"));
        QCOMPARE(a.ilvl, 85);
        QCOMPARE(a.quality, 30);
        QCOMPARE(a.online, 2);
        QCOMPARE(a.frameType, 2);
        QVERIFY(a.corrupted && a.fractured && a.identified);
        QCOMPARE(a.enchantMods, QStringList{QStringLiteral("명중 시 칙령 발동")});
        QCOMPARE(a.implicitMods, QStringList{QStringLiteral("총주교 고정 옵션")});
        QCOMPARE(a.fracturedMods, QStringList{QStringLiteral("생명력 최대치 +119")});
        QCOMPARE(a.explicitMods.size(), 2);
        QCOMPARE(a.craftedMods, QStringList{QStringLiteral("화염 및 번개 저항 +15%")});

        const QString tipA = PriceSummary::listingTooltip(a);
        QVERIFY(tipA.startsWith(QStringLiteral("<div>")));
        QVERIFY(!tipA.contains(QStringLiteral("<<set:")));
        QVERIFY(tipA.contains(QStringLiteral("공포의 손아귀")));
        QVERIFY(tipA.contains(QStringLiteral("거미줄 장갑")));
        QVERIFY(tipA.contains(QStringLiteral("아이템 레벨: 85")));
        QVERIFY(tipA.contains(QStringLiteral("퀄리티: +30%")));
        QVERIFY(tipA.contains(QStringLiteral("타락")));
        QVERIFY(tipA.contains(QStringLiteral("분열")));
        QVERIFY(tipA.contains(QStringLiteral("#a29162"))); // 분열 색
        QVERIFY(tipA.contains(QStringLiteral("#b4b4ff"))); // 제작/인챈트 색
        QVERIFY(tipA.contains(QStringLiteral("#8888ff"))); // 일반/고정 색
        QVERIFY(tipA.contains(QStringLiteral("생명력 최대치 +119")));
        QVERIFY(tipA.contains(QStringLiteral("화염 및 번개 저항 +15%")));

        const Listing& b = ls[1];
        QVERIFY(b.mirrored && !b.identified);
        const QString tipB = PriceSummary::listingTooltip(b);
        QVERIFY(tipB.contains(QStringLiteral("복제")));
        QVERIFY(tipB.contains(QStringLiteral("미확인")));
        QVERIFY(tipB.contains(QStringLiteral("&lt;Test&gt; &amp; Fire")));

        QVERIFY(PriceSummary::listingTooltip(Listing{}).isEmpty());
    }

    void searchRangeAndWarrantTier()
    {
        ParsedItem parsed;
        ParsedMod mod;
        mod.value = 100;
        mod.resistance = true;
        mod.cands = {{-1, QStringLiteral("explicit"), {}, QStringLiteral("explicit.stat_1"), {}},
                     {-1, QStringLiteral("pseudo"), {}, QStringLiteral("pseudo.stat_1"), {}}};
        parsed.mods = {mod};

        ItemFilterState state;
        ParsedItem edited = applyPreset(parsed, Preset::Default, 10, &state);
        QCOMPARE(edited.mods.first().min.value_or(-1), 90.0);
        edited.mods[0].selected = 1;
        edited.mods[0].checked = true;
        edited.mods[0].totalRes = true;
        edited.mods[0].autoChecked = true;
        edited.mods[0].max = 123;
        applyRange(edited, 20);
        const ParsedMod& ranged = edited.mods.constFirst();
        QCOMPARE(ranged.min.value_or(-1), 80.0);
        QVERIFY(!ranged.max);
        QCOMPARE(ranged.selected, 1);
        QVERIFY(ranged.checked && ranged.totalRes && ranged.autoChecked);

        applyWarrantTier(edited, WarrantTier::Broad);
        QCOMPARE(edited.warrantMode, static_cast<int>(WarrantTier::AtLeast));
        edited.isWarrant = true;
        for (WarrantTier tier : {WarrantTier::Exact, WarrantTier::Broad, WarrantTier::AtLeast}) {
            applyWarrantTier(edited, tier);
            applyRange(edited, 10);
            QCOMPARE(edited.warrantMode, static_cast<int>(tier));
            QCOMPARE(edited.mods.constFirst().min.value_or(-1), 80.0);
            QVERIFY(edited.mods.constFirst().checked);
        }
        const ParsedItem warrant = applyPreset(edited, Preset::Default, 0, &state);
        QCOMPARE(warrant.warrantMode, static_cast<int>(WarrantTier::AtLeast));
    }

    void unifiedQueryResolution()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        GameDb data;
        const auto write = [](const QDir& dir, const char* name, const QByteArray& content) {
            QFile f(dir.filePath(QLatin1String(name)));
            return f.open(QIODevice::WriteOnly) && f.write(content) == content.size();
        };
        for (Lang lang : {Lang::En, Lang::Ko}) {
            const bool korean = lang == Lang::Ko;
            const QString locale = korean ? QStringLiteral("ko") : QStringLiteral("en");
            QVERIFY(QDir(tmp.path()).mkdir(locale));
            const QDir dir(tmp.filePath(locale));
            QVERIFY(write(dir, "stats.json", R"({"result":[{"id":"explicit","entries":[{"id":"explicit.stat_1","text":"+# Life"}]}]})"));
            QVERIFY(write(dir, "items.json", korean
                ? R"({"result":[{"id":"bases","entries":[{"type":"Known KO"}]}]})"
                : R"({"result":[{"id":"bases","entries":[{"type":"Known EN"}]}]})"));
            const QByteArray group = korean ? "ko_filters" : "en_filters";
            QVERIFY(write(dir, "filters.json",
                          "{\"result\":[{\"id\":\"" + group + "\",\"filters\":[{\"id\":\"category\"},{\"id\":\"rarity\"}]}]}"));
            QVERIFY(data[lang].load(dir.path()));
        }

        ParsedItem item;
        item.lang = Lang::Ko;
        item.type = QStringLiteral("Unknown KO");
        item.name = QStringLiteral("Rare Name");
        item.rarityId = QStringLiteral("rare");
        item.category = QStringLiteral("accessory.ring");
        item.isGear = true;
        ItemFilterState state = defaultFilterState(item);
        state.rarity = QStringLiteral("rare");
        state.useType = false;
        QVERIFY(state.useName);
        RequestContext ctx;
        ctx.league = QStringLiteral("Covens");
        const auto resolve = [&] { return buildTradeQuery(item, state, kw, &data, ctx); };
        const auto queryOf = [](const TradeQuery& result) { return result.query.value(QStringLiteral("query")).toObject(); };

        const TradeQuery category = resolve();
        QCOMPARE(category.server, Lang::En);
        QVERIFY(category.warning.isEmpty());
        QVERIFY(!queryOf(category).contains(QStringLiteral("name")));
        QVERIFY(!queryOf(category).contains(QStringLiteral("type")));
        QVERIFY(searchFilters(queryOf(category), "en_filters").contains(QStringLiteral("category")));
        QVERIFY(searchFilters(queryOf(category), "misc_filters").contains(QStringLiteral("split")));

        state.useType = true;
        const TradeQuery fallback = resolve();
        QCOMPARE(fallback.server, Lang::Ko);
        QVERIFY(!fallback.warning.isEmpty());
        QCOMPARE(queryOf(fallback).value(QStringLiteral("type")).toString(), item.type);
        QVERIFY(searchFilters(queryOf(fallback), "ko_filters").contains(QStringLiteral("rarity")));
        QVERIFY(searchFilters(queryOf(fallback), "en_filters").isEmpty());

        ctx.league = QStringLiteral("Hardcore Standard");
        item.type = QStringLiteral("Known KO");
        const TradeQuery translated = resolve();
        QCOMPARE(translated.server, Lang::En);
        QVERIFY(translated.warning.isEmpty());
        QCOMPARE(queryOf(translated).value(QStringLiteral("type")).toString(), QStringLiteral("Known EN"));
        QVERIFY(!searchFilters(queryOf(translated), "misc_filters").contains(QStringLiteral("split")));
        state.exact = true;
        QVERIFY(searchFilters(queryOf(resolve()), "misc_filters").contains(QStringLiteral("split")));

        item.rarityId = QStringLiteral("unique");
        item.foil = true;
        state.rarity = QStringLiteral("uniquefoil");
        ctx.server = Lang::Ko;
        const QJsonObject foil = queryOf(resolve());
        QCOMPARE(foil.value(QStringLiteral("name")).toString(), item.name);
        QVERIFY(!searchFilters(foil, "misc_filters").contains(QStringLiteral("foil_variation")));
        QCOMPARE(searchFilters(foil, "ko_filters").value(QStringLiteral("rarity")).toObject()
                     .value(QStringLiteral("option")).toString(), QStringLiteral("uniquefoil"));

        state.byCategory = true;
        ctx.server = Lang::En;
        const TradeQuery categoryOnly = resolve();
        QCOMPARE(categoryOnly.server, Lang::En);
        QVERIFY(categoryOnly.warning.isEmpty());
        QVERIFY(!queryOf(categoryOnly).contains(QStringLiteral("name")));
        QVERIFY(!queryOf(categoryOnly).contains(QStringLiteral("type")));
        QVERIFY(searchFilters(queryOf(categoryOnly), "en_filters").contains(QStringLiteral("category")));

        state.byCategory = false;
        item.isWarrant = true;
        item.disc = QStringLiteral("mercenary_warrant");
        const TradeQuery warrant = resolve();
        QCOMPARE(warrant.server, Lang::En);
        QVERIFY(warrant.warning.isEmpty());
        QVERIFY(!queryOf(warrant).contains(QStringLiteral("name")));
        QCOMPARE(queryOf(warrant).value(QStringLiteral("type")).toObject()
                     .value(QStringLiteral("option")).toString(), item.type);
    }

    void queryBuilderNoDb()
    {
        ParsedItem item;
        item.game = Game::Poe2;
        item.type = QStringLiteral("Conqueror Plate");
        ItemFilterState state;
        state.rarity = QStringLiteral("nonunique");
        state.useQuality = true;
        state.qualityMin = 20;
        state.corrupted = 2;
        ParsedMod enabled;
        enabled.cands.push_back({-1, QStringLiteral("explicit"), {}, QStringLiteral("explicit.stat_3299347043"), {}});
        enabled.min = 80;
        enabled.checked = true;
        ParsedMod disabled;
        disabled.cands.push_back({-1, QStringLiteral("explicit"), {}, QStringLiteral("explicit.stat_1"), {}});
        item.mods = {enabled, disabled};
        const QJsonObject q = searchQuery(item, state, false);
        QCOMPARE(q.value(QStringLiteral("type")).toString(), QStringLiteral("Conqueror Plate"));
        const QJsonObject tf = q.value(QStringLiteral("filters")).toObject().value(QStringLiteral("type_filters")).toObject();
        QCOMPARE(tf.value(QStringLiteral("filters")).toObject().value(QStringLiteral("quality")).toObject().value(QStringLiteral("min")).toDouble(), 20.0);
        const QJsonObject mf = q.value(QStringLiteral("filters")).toObject().value(QStringLiteral("misc_filters")).toObject();
        QCOMPARE(mf.value(QStringLiteral("filters")).toObject().value(QStringLiteral("corrupted")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("false"));
        const QJsonArray sf = q.value(QStringLiteral("stats")).toArray()[0].toObject().value(QStringLiteral("filters")).toArray();
        QCOMPARE(sf.size(), 1);
        QVERIFY(!q.contains(QStringLiteral("name")));
    }

    void queryInfluenceSelection()
    {
        ParsedItem item;
        item.game = Game::Poe1;
        item.isGear = true;
        item.type = QStringLiteral("Eternal Sword");
        item.influences = {0, 1, 2};
        ItemFilterState state = defaultFilterState(item);

        const QJsonObject shaper{{QStringLiteral("id"), QStringLiteral("pseudo.pseudo_has_shaper_influence")}};
        const QJsonObject elder{{QStringLiteral("id"), QStringLiteral("pseudo.pseudo_has_elder_influence")}};
        const QJsonObject crusader{{QStringLiteral("id"), QStringLiteral("pseudo.pseudo_has_crusader_influence")}};
        auto checkInfluences = [&](const QJsonArray& expected) {
            const auto query = searchQuery(item, state, false);
            const QJsonObject andGroup{{QStringLiteral("type"), QStringLiteral("and")},
                                       {QStringLiteral("filters"), expected}};
            QCOMPARE(query.value(QStringLiteral("stats")).toArray(), QJsonArray{andGroup});
            const auto misc = searchFilters(query, "misc_filters");
            for (const auto& influence : kw.influences())
                QVERIFY(!misc.contains(influence.flag));
        };

        checkInfluences({shaper, elder, crusader});
        state.influences.clear();
        checkInfluences({});
        state.influences = {1};
        checkInfluences({elder});
        state.influences = {0, 2};
        checkInfluences({shaper, crusader});
    }

    void queryCorruptMutatedAll()
    {
        for (Game game : {Game::Poe1, Game::Poe2}) {
            ParsedItem item;
            item.game = game;
            item.type = QStringLiteral("Eternal Sword");
            item.corruptDefault = 1;
            item.twiceCorruptDefault = 1;
            item.mutatedDefault = 1;
            ItemFilterState state = defaultFilterState(item);
            state.corrupted = 0;
            state.twiceCorrupted = 0;
            state.mutated = 0;

            const auto misc = searchFilters(searchQuery(item, state, false), "misc_filters");
            QVERIFY(!misc.contains(QStringLiteral("corrupted")));
            QVERIFY(!misc.contains(QStringLiteral("twice_corrupted")));
            QVERIFY(!misc.contains(QStringLiteral("foulborn")));
            QVERIFY(!misc.contains(QStringLiteral("mutated")));
        }
    }

    void queryCorruptMutated()
    {
        auto opt = [](const QJsonObject& o, const char* k) {
            return o.value(QLatin1String(k)).toObject().value(QStringLiteral("option")).toString();
        };
        ParsedItem item;
        ItemFilterState state;
        item.type = QStringLiteral("Eternal Sword");
        state.corrupted = 1;
        state.twiceCorrupted = 1;
        state.mutated = 2;
        QJsonObject m = searchFilters(searchQuery(item, state, false), "misc_filters");
        QCOMPARE(opt(m, "corrupted"), QStringLiteral("true"));
        QCOMPARE(opt(m, "twice_corrupted"), QStringLiteral("true"));
        QCOMPARE(opt(m, "mutated"), QStringLiteral("false"));
        item.game = Game::Poe2;
        state.twiceCorrupted = 2;
        state.mutated = 0;
        m = searchFilters(searchQuery(item, state, false), "misc_filters");
        QCOMPARE(opt(m, "twice_corrupted"), QStringLiteral("false"));
        QVERIFY(!m.contains(QStringLiteral("mutated")));

        // 등록 기간
        QCOMPARE(QueryBuilder::indexedFromDays(0), QString());
        QCOMPARE(QueryBuilder::indexedFromDays(7), QStringLiteral("1week"));
        QCOMPARE(QueryBuilder::indexedFromDays(30), QStringLiteral("1month"));
        for (int d : {0, 1, 3, 7, 14, 30, 60}) {
            bool found = false;
            for (const TradeChoice& c : indexedChoices())
                found = found || c.id == QueryBuilder::indexedFromDays(d);
            QVERIFY(found);
        }
    }

    void corruptedFoulbornDefaults()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        const QString ring = fixture(QStringLiteral("poe1_en_rare_ring.txt"));
        QVERIFY(ring.contains(QStringLiteral("\nCorrupted")));
        auto once = parseText(ring, Game::Poe1);
        QVERIFY(once);
        QVERIFY(once->corrupted && !once->twiceCorrupted);
        QCOMPARE(once->corruptDefault, 1);
        QCOMPARE(once->twiceCorruptDefault, 2); // 한 번 타락 -> 두 번 타락 제외
        QCOMPARE(once->mutatedDefault, 0);      // 고유 아님
        // 게임 클립보드는 CRLF: 줄 끝만 다르고 결과는 같아야 함
        auto crlf = parseText(QString(ring).replace(QLatin1Char('\n'), QStringLiteral("\r\n")), Game::Poe1);
        QVERIFY(crlf);
        QCOMPARE(crlf->type, once->type);
        QCOMPARE(crlf->mods.size(), once->mods.size());
        QVERIFY(crlf->corrupted && !crlf->twiceCorrupted);
        QCOMPARE(crlf->corruptDefault, 1);

        QString t = ring;
        t.replace(QStringLiteral("\nCorrupted"), QStringLiteral("\nTwice Corrupted"));
        auto twice = parseText(t, Game::Poe1);
        QVERIFY(twice);
        QVERIFY(twice->corrupted && twice->twiceCorrupted);
        QCOMPARE(twice->twiceCorruptDefault, 1);

        t = ring;
        t.remove(QStringLiteral("\n--------\nCorrupted"));
        auto clean = parseText(t, Game::Poe1);
        QVERIFY(clean);
        QVERIFY(!clean->corrupted);
        QCOMPARE(clean->corruptDefault, 2); // 타락 아님 -> 타락 제외
        QCOMPARE(clean->twiceCorruptDefault, 0);

        const QString uni = fixture(QStringLiteral("poe1_en_unique.txt"));
        auto u = parseText(uni, Game::Poe1);
        QVERIFY(u);
        QVERIFY(!u->foulborn);
        QCOMPARE(u->mutatedDefault, 2);
        const QString name = u->rawName;
        QVERIFY(!name.isEmpty());
        t = uni;
        t.replace(name, QStringLiteral("Foulborn ") + name);
        auto fb = parseText(t, Game::Poe1);
        QVERIFY(fb);
        QVERIFY(fb->foulborn);
        QCOMPARE(fb->name, name);
        QCOMPARE(fb->mutatedDefault, 1);
    }

    void queryUseNameType()
    {
        ParsedItem item;
        ItemFilterState state;
        state.rarity = QStringLiteral("unique");
        item.name = QStringLiteral("꿈의 깃털");
        item.type = QStringLiteral("영원의 검");
        item.category = QStringLiteral("weapon.onesword");
        auto q = [&]() { return searchQuery(item, state, false); };
        auto cat = [&]() {
            return q().value(QStringLiteral("filters")).toObject().value(QStringLiteral("type_filters")).toObject()
                .value(QStringLiteral("filters")).toObject().value(QStringLiteral("category")).toObject()
                .value(QStringLiteral("option")).toString();
        };
        QCOMPARE(q().value(QStringLiteral("name")).toString(), item.name);
        QCOMPARE(q().value(QStringLiteral("type")).toString(), item.type);
        QVERIFY(cat().isEmpty());
        state.useType = false; // 베이스 끄면 유형으로
        QVERIFY(!q().contains(QStringLiteral("type")));
        QCOMPARE(cat(), item.category);
        QCOMPARE(q().value(QStringLiteral("name")).toString(), item.name);
        state.useName = false;
        QVERIFY(!q().contains(QStringLiteral("name")));
        item.category.clear(); // 유형 모르면 베이스 유지
        QCOMPARE(q().value(QStringLiteral("type")).toString(), item.type);
    }

    void poe1KoreanTwiceCorruptedWeapon()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto it = parse(QStringLiteral("poe1_ko_unique_twice_corrupted.txt"), Game::Poe1);
        QVERIFY(it);
        QCOMPARE(it->name, QStringLiteral("꿈의 깃털"));
        QVERIFY(it->corrupted && it->twiceCorrupted);
        QCOMPARE(it->twiceCorruptDefault, 1);
        QCOMPARE(it->mutatedDefault, 2);
        // 무기에 붙은 회피는 전역 stat (로컬 회피는 방어구 전용) -> 로컬로 잡으면 매물 0개
        QVERIFY2(findMod(*it, QStringLiteral("stat_2144192055")), "회피 +# 전역");
        QVERIFY(!findMod(*it, QStringLiteral("stat_53045048")));
        // 무기 로컬은 그대로
        QVERIFY(findMod(*it, QStringLiteral("stat_210067635"))); // 공격 속도 (특정)
        QVERIFY(findMod(*it, QStringLiteral("stat_691932474"))); // 정확도 (특정)
        QVERIFY(findMod(*it, QStringLiteral("stat_1940865751"))); // 물리 피해 추가 (특정)
    }

    void itemPropsAndAffix()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto propOf = [](const ParsedItem& it, const char* k) {
            for (const ItemProp& p : it.props) {
                if (p.key == QLatin1String(k))
                    return p.value;
            }
            return -1.0;
        };
        // 퀄 20: 표시값 그대로
        const QString gull = fixture(QStringLiteral("poe1_ko_unique_gull.txt"));
        auto g = parseText(gull, Game::Poe1);
        QVERIFY(g);
        QCOMPARE(propOf(*g, "ev"), 301.0);
        QCOMPARE(propOf(*g, "es"), 150.0);
        QCOMPARE(propOf(*g, "ar"), -1.0);
        // "적 처치 시 1레벨 하위 성소 창조 발동 — 변경이 불가능한 값" 도 매칭
        QVERIFY(findMod(*g, QStringLiteral("stat_1010340836")));
        // 품질은 로컬 141% 증가와 별도로 곱연산.
        QString q10 = gull;
        q10.replace(QStringLiteral("퀄리티: +20%"), QStringLiteral("퀄리티: +10%"));
        auto g10 = parseText(q10, Game::Poe1);
        QVERIFY(g10);
        QVERIFY(qAbs(propOf(*g10, "ev") - 301.0 * 120.0 / 110.0) < 0.01);
        QVERIFY(qAbs(propOf(*g10, "es") - 150.0 * 120.0 / 110.0) < 0.01);
        // 쿼리: 켠 속성만 armour_filters 로
        ItemFilterState st = defaultFilterState(*g);
        QCOMPARE(st.props.size(), 2);
        st.props[0].use = true;
        RequestContext ctx;
        ctx.server = Lang::Ko;
        const QJsonObject af = buildTradeQuery(*g, st, kw, nullptr, ctx).query.value(QStringLiteral("query")).toObject()
                                   .value(QStringLiteral("filters")).toObject()
                                   .value(QStringLiteral("armour_filters")).toObject()
                                   .value(QStringLiteral("filters")).toObject();
        QCOMPARE(af.value(QStringLiteral("ev")).toObject().value(QStringLiteral("min")).toDouble(), 301.0);
        QVERIFY(!af.contains(QStringLiteral("es")));

        // 고급 설명: 접두/접미 + 화면용 문구(수치 포함, 범위 제거)
        auto adv = parse(QStringLiteral("poe1_en_advanced.txt"), Game::Poe1);
        QVERIFY(adv);
        int pre = 0, suf = 0;
        for (const ParsedMod& m : adv->mods) {
            pre += m.affix == QStringLiteral("prefix");
            suf += m.affix == QStringLiteral("suffix");
            if (!m.unmatched) {
                QVERIFY2(!m.shown.isEmpty() && !m.shown.contains(QLatin1Char('#')), qPrintable(m.shown));
                QVERIFY2(!m.shown.contains(QLatin1Char('(')), qPrintable(m.shown)); // "35(30-35)" 범위 제거
            }
        }
        QVERIFY(pre >= 2);
        QVERIFY(suf >= 1);
    }

    void listedDefaultAndExclusions()
    {
        // 등록일 자동: 즉시 구입만 -> 언제든, 직접 거래 포함 -> 3일, 직접 지정은 그대로
        QCOMPARE(QueryBuilder::indexedDefault(-1, QStringLiteral("securable")), QString());
        QCOMPARE(QueryBuilder::indexedDefault(-1, QStringLiteral("available")), QStringLiteral("3days"));
        QCOMPARE(QueryBuilder::indexedDefault(7, QStringLiteral("securable")), QStringLiteral("1week"));
        QCOMPARE(Config::defaults().searchBeforeDay, -1);

        // 기본 제외 필터
        ParsedItem item;
        item.type = QStringLiteral("Two-Stone Ring");
        item.isGear = true;
        const ItemFilterState state = defaultFilterState(item);
        const QJsonObject mf = searchFilters(searchQuery(item, state, false), "misc_filters");
        for (const char* k : {"mirrored", "split", "fractured_item"})
            QCOMPARE(mf.value(QLatin1String(k)).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("false"));
        item.game = Game::Poe2;
        QVERIFY(!searchFilters(searchQuery(item, state, false), "misc_filters").contains(QStringLiteral("split")));

        // 설정 v5 마이그레이션: 예전 기본값 7일 -> 자동, 직접 고른 3일은 그대로
        const QString path = QDir::temp().filePath(QStringLiteral("pts_cfg_v5.txt"));
        for (int days : {7, 3}) {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(QStringLiteral("{\"config_version\":4,\"options\":{\"search_before_day\":%1}}").arg(days).toUtf8());
            f.close();
            Config c;
            QVERIFY(c.load(path));
            QCOMPARE(c.searchBeforeDay, days == 7 ? -1 : 3);
        }
        QFile::remove(path);
    }

    void aptRules()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto propUse = [](const ParsedItem& it, const char* k) {
            for (const ItemProp& p : it.props) {
                if (p.key == QLatin1String(k))
                    return p.use ? 1 : 0;
            }
            return -1;
        };
        // 분열 옵션: 분열 id 그대로 + 분열된 아이템이면 기본으로 켬 (일반 id 로 찾으면 분열 안 된 매물까지 섞임)
        const QString gl = fixture(QStringLiteral("poe1_ko_rare_gloves_synthetic.txt"));
        auto g = parseText(gl, Game::Poe1);
        QVERIFY(g);
        const ParsedMod* fr = nullptr;
        for (const ParsedMod& m : g->mods) {
            if (m.modType == QStringLiteral("fractured"))
                fr = &m;
        }
        QVERIFY(fr && fr->current());
        QVERIFY2(fr->current()->id.startsWith(QStringLiteral("fractured.")), qPrintable(fr->current()->id));
        QVERIFY(fr->checked);
        ItemFilterState st;
        const ParsedItem ex = applyPreset(*g, Preset::Exact, 0, &st);
        for (const ParsedMod& m : ex.mods) {
            if (m.modType == QStringLiteral("fractured"))
                QVERIFY2(m.current()->id.startsWith(QStringLiteral("fractured.")), qPrintable(m.current()->id));
        }
        QVERIFY(st.exact);
        RequestContext ctx;
        ctx.server = Lang::Ko;
        ctx.league = QStringLiteral("Covens");
        auto misc = [&](const ParsedItem& item, const ItemFilterState& filters) {
            return searchFilters(buildTradeQuery(item, filters, kw, &dbs[0], ctx).query
                                     .value(QStringLiteral("query")).toObject(), "misc_filters");
        };
        const QJsonObject challenge = misc(ex, st);
        QCOMPARE(challenge.value(QStringLiteral("mirrored")).toObject().value(QStringLiteral("option")).toString(),
                 QStringLiteral("false"));
        QVERIFY(challenge.contains(QStringLiteral("split")));
        QVERIFY(g->fractured);
        QVERIFY(!challenge.contains(QStringLiteral("fractured_item")));
        ctx.league = QStringLiteral("Standard");
        const QJsonObject standard = misc(*g, defaultFilterState(*g));
        QCOMPARE(standard.value(QStringLiteral("mirrored")).toObject(), challenge.value(QStringLiteral("mirrored")).toObject());
        QVERIFY(!standard.contains(QStringLiteral("split")));

        // 방어 종류가 둘(회피+에보)이면 속성 자동 체크 안 함
        QCOMPARE(propUse(*g, "ev"), 0);
        QCOMPARE(propUse(*g, "es"), 0);
        // 실제 분열 갑옷 (마법, 분열 "방어도 및 회피 % 증가"): 분열 id + 기본 켬
        auto fa = parse(QStringLiteral("poe1_ko_magic_armour_fractured.txt"), Game::Poe1);
        QVERIFY(fa && fa->fractured);
        const ParsedMod* fam = findMod(*fa, QStringLiteral("stat_2451402625"));
        QVERIFY(fam && fam->checked);
        QCOMPARE(fam->current()->id, QStringLiteral("fractured.stat_2451402625"));

        // 유사(pseudo) 후보가 있는 분열 옵션도 분열 그룹으로 (심연 주얼 "에너지 보호막 최대치 +31")
        auto aj = parse(QStringLiteral("poe1_ko_abyss_jewel_fractured.txt"), Game::Poe1);
        QVERIFY(aj && aj->fractured);
        // 주얼도 타락 아닌 아이템이면 타락 매물 제외 (빠져 있어서 타락된 싼 매물이 시세를 끌어내렸음)
        QCOMPARE(aj->corruptDefault, 2);
        QCOMPARE(defaultFilterState(*aj).corrupted, 2);
        const ParsedMod* ajm = findMod(*aj, QStringLiteral("stat_3489782002"));
        if (!ajm) {
            for (const ParsedMod& m : aj->mods) {
                if (m.modType == QStringLiteral("fractured"))
                    ajm = &m;
            }
        }
        QVERIFY(ajm && ajm->current());
        QVERIFY2(ajm->current()->id.startsWith(QStringLiteral("fractured.")), qPrintable(ajm->current()->id));
        QVERIFY(ajm->checked);
        const ParsedItem ajEx = applyPreset(*aj, Preset::Default, 0, nullptr); // 프리셋 다시 적용해도 그대로
        for (const ParsedMod& m : ajEx.mods) {
            if (m.modType == QStringLiteral("fractured"))
                QVERIFY2(m.current()->id.startsWith(QStringLiteral("fractured.")), qPrintable(m.current()->id));
        }

        // 하나뿐이어도 Q20 방어 수치는 켜지 않고, 로컬 방어 옵션은 다른 옵션처럼 그대로 둠
        QString evOnly = gl;
        evOnly.remove(QStringLiteral("에너지 보호막: 25 (augmented)\n"));
        evOnly.replace(QStringLiteral("생명력 최대치 +119(100-119)"), QStringLiteral("회피 +40(30-50)"));
        auto e = parseText(evOnly, Game::Poe1);
        QVERIFY(e);
        QCOMPARE(propUse(*e, "ev"), 0);
        const ParsedMod* evLocal = nullptr;
        for (const ParsedMod& m : e->mods) {
            if (m.statKey == QStringLiteral("stat_53045048"))
                evLocal = &m;
        }
        QVERIFY(evLocal); // 분열 아이템이라 기본 체크는 분열 옵션뿐, 속성 때문에 따로 끄지도 않음

        // 클러스터 주얼: 패시브 8개 -> 최대 8 (적을수록 노트 비중이 큼), 주얼 홈 수 해제, ilvl 84 구간
        auto cj = parse(QStringLiteral("poe1_en_cluster.txt"), Game::Poe1);
        QVERIFY(cj);
        const ParsedMod* passives = findMod(*cj, QStringLiteral("stat_3086156145"));
        QVERIFY(passives);
        QVERIFY(passives->checked && passives->rangeLocked);
        QVERIFY(!passives->min);
        QCOMPARE(*passives->max, 8.0);
        const ParsedMod* sockets = findMod(*cj, QStringLiteral("stat_4079888060"));
        QVERIFY(sockets && !sockets->checked);
        const ItemFilterState cs = defaultFilterState(*cj);
        QVERIFY(cs.useLevel);
        QCOMPARE(*cs.levelMin, 84.0);
        QVERIFY(!cs.levelMax);
        // 범위 완화(-10%)가 덮어쓰지 않음
        const ParsedItem cj10 = applyPreset(*cj, Preset::Default, 10, nullptr);
        QCOMPARE(*findMod(cj10, QStringLiteral("stat_3086156145"))->max, 8.0);

        // 젬: 변형 젬은 품질 20 이상일 때만 품질 체크
        auto gem = parse(QStringLiteral("poe1_en_gem_transfigured.txt"), Game::Poe1);
        QVERIFY(gem);
        QVERIFY(gem->checkQuality); // 20%

        // 고유: 범위 없는 고정 롤은 체크 안 함 (갈매기 "1레벨 하위 성소 창조")
        auto gull = parse(QStringLiteral("poe1_ko_unique_gull.txt"), Game::Poe1);
        QVERIFY(gull);
        const ParsedMod* shrine = findMod(*gull, QStringLiteral("stat_1010340836"));
        QVERIFY(shrine && !shrine->checked);
        QVERIFY(findMod(*gull, QStringLiteral("stat_1999113824"))->checked); // 범위 있는 건 체크
    }

    void emptyAffixes_data()
    {
        QTest::addColumn<QString>("itemText");
        QTest::addColumn<bool>("poe2");
        QTest::addColumn<int>("prefixes");
        QTest::addColumn<int>("suffixes");

        const QString armour = fixture(QStringLiteral("poe1_ko_magic_armour_fractured.txt"));
        const QString boots = fixture(QStringLiteral("poe1_en_advanced.txt"));
        QTest::newRow("rare-ko") << fixture(QStringLiteral("poe1_ko_rare_gloves_q30.txt")) << false << 1 << 0;
        QTest::newRow("magic-ko-full") << armour << false << 0 << 0;
        QTest::newRow("magic-ko-open-suffix") << QString(armour).remove(QRegularExpression(
            QStringLiteral("\\{ 접미어[^\\n]*\\n[^\\n]*\\n"))) << false << 0 << 1;
        QTest::newRow("rare-en") << boots << false << 1 << 2;
        QTest::newRow("rare-en-hybrid-unmatched") << QString(boots).replace(
            QStringLiteral("+64(60-69) to maximum Life"), QStringLiteral("Unknown modifier line\nSecond modifier line"))
                                                << false << 1 << 2;
        QTest::newRow("crafted-ko") << fixture(QStringLiteral("poe1_ko_rare_gloves_synthetic.txt")) << false << 0 << 1;
        QTest::newRow("abyss-jewel-ko") << fixture(QStringLiteral("poe1_ko_abyss_jewel_fractured.txt")) << false << 0 << 0;
        QTest::newRow("helical-ring-ko") << QStringLiteral(
            "아이템 종류: 반지\n아이템 희귀도: 희귀\n시험 반지\n나선형 반지\n--------\n아이템 레벨: 85\n--------\n"
            "{ 고정 속성 부여 }\n접두어 속성 부여의 최대 개수 -2개 (implicit)\n접미어 속성 부여의 최대 개수 +1개 (implicit)\n"
            "--------\n{ 접두어 속성 부여 }\n생명력 최대치 +40\n") << false << 0 << 4;
        QTest::newRow("map-ko") << fixture(QStringLiteral("poe1_ko_rare_map_t16.txt")) << false << -1 << -1;
        QTest::newRow("basic-en") << QString(boots).remove(QRegularExpression(QStringLiteral("\\{[^\\n]*\\n")))
                                 << false << -1 << -1;
        QTest::newRow("corrupted-en") << boots + QStringLiteral("\n--------\nCorrupted") << false << -1 << -1;
        QTest::newRow("unidentified-en") << boots + QStringLiteral("\n--------\nUnidentified") << false << -1 << -1;
        QTest::newRow("mirrored-ko") << fixture(QStringLiteral("poe1_ko_rare_ring_mirrored.txt")) << false << -1 << -1;

        QString poe2Armour = fixture(QStringLiteral("poe2_en_rare_armour.txt"));
        poe2Armour.remove(QStringLiteral("--------\nCorrupted"));
        poe2Armour.replace(QStringLiteral("+85 to maximum Life"), QStringLiteral("{ Prefix Modifier }\n+85 to maximum Life"));
        poe2Armour.replace(QStringLiteral("+35% to Fire Resistance"), QStringLiteral("{ Suffix Modifier }\n+35% to Fire Resistance"));
        poe2Armour.replace(QStringLiteral("42% increased Armour"), QStringLiteral("{ Prefix Modifier }\n42% increased Armour"));
        QTest::newRow("poe2-rare-en") << poe2Armour << true << 1 << 2;
        QTest::newRow("poe2-jewel-en") << QStringLiteral(
            "Item Class: Jewels\nRarity: Rare\nTest Jewel\nRuby\n--------\nItem Level: 80\n--------\n"
            "{ Prefix Modifier }\nUnknown modifier line\n{ Suffix Modifier }\nSecond modifier line\n") << true << 1 << 1;
        QTest::newRow("poe2-crafted-jewel-en") << QStringLiteral(
            "Item Class: Jewels\nRarity: Rare\nTest Jewel\nRuby\n--------\nItem Level: 80\n--------\n"
            "{ Crafted Prefix Modifier }\n+1 Suffix Modifier allowed (crafted)\n") << true << 1 << 3;
    }

    void emptyAffixes()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        QFETCH(QString, itemText);
        QFETCH(bool, poe2);
        QFETCH(int, prefixes);
        QFETCH(int, suffixes);
        const auto it = parseText(itemText, poe2 ? Game::Poe2 : Game::Poe1);
        QVERIFY(it);
        QCOMPARE(it->emptyPrefixes, prefixes);
        QCOMPARE(it->emptySuffixes, suffixes);

        ItemFilterState st;
        applyPreset(*it, Preset::Default, 10, &st);
        QVERIFY(!st.emptyPrefixes.use && !st.emptySuffixes.use);
        QCOMPARE(st.emptyPrefixes.min.value_or(-1), static_cast<double>(prefixes > 0 ? prefixes : -1));
        QCOMPARE(st.emptySuffixes.min.value_or(-1), static_cast<double>(suffixes > 0 ? suffixes : -1));

        const QString prefixId = QStringLiteral("pseudo.pseudo_number_of_empty_prefix_mods");
        const QString suffixId = QStringLiteral("pseudo.pseudo_number_of_empty_suffix_mods");
        const GameDb* gdb = &dbs[gi(it->game)];
        const TradeDb* db = &(*gdb)[it->lang];
        QVERIFY(db->findStat(prefixId) >= 0 && db->findStat(suffixId) >= 0);
        RequestContext ctx;
        ctx.server = it->lang;
        auto queryStat = [&](const QString& id) {
            const QJsonArray group = buildTradeQuery(*it, st, kw, gdb, ctx).query.value(QStringLiteral("query")).toObject()
                                         .value(QStringLiteral("stats")).toArray();
            const QJsonArray filters = group.first().toObject().value(QStringLiteral("filters")).toArray();
            for (const QJsonValue& filter : filters) {
                if (filter.toObject().value(QStringLiteral("id")).toString() == id)
                    return filter.toObject();
            }
            return QJsonObject{};
        };
        QVERIFY(queryStat(prefixId).isEmpty());
        QVERIFY(queryStat(suffixId).isEmpty());

        // 최소칸을 수정해 켰을 때 빈 칸이 있는 쪽만 활성 stat 으로 전송
        st.emptyPrefixes = {true, 2};
        st.emptySuffixes = {true, 1};
        for (bool browser : {false, true}) {
            ctx.forBrowser = browser;
            const QJsonObject prefixBound{{QStringLiteral("min"), 2}};
            const QJsonObject suffixBound{{QStringLiteral("min"), 1}};
            QCOMPARE(queryStat(prefixId), prefixes > 0 ? QJsonObject({
                {QStringLiteral("id"), prefixId}, {QStringLiteral("value"), prefixBound}}) : QJsonObject());
            QCOMPARE(queryStat(suffixId), suffixes > 0 ? QJsonObject({
                {QStringLiteral("id"), suffixId}, {QStringLiteral("value"), suffixBound}}) : QJsonObject());
        }
    }

    void estimatePerSellerCap()
    {
        // 한 판매자가 8카오스로 7개 도배 + 다른 판매자들 10카오스 6개.
        // 상한 없으면 싼 쪽 10개 중 7개가 도배라 추정가 8, 상한(판매자당 2개) 있으면 10
        Rates rates;
        rates.base = QStringLiteral("chaos");
        rates.toBase.insert(QStringLiteral("divine"), 200);
        QVector<Listing> ls;
        auto add = [&](double amount, const QString& account) {
            Listing l;
            l.amount = amount;
            l.currency = QStringLiteral("chaos");
            l.account = account;
            ls.push_back(l);
        };
        for (int i = 0; i < 7; ++i)
            add(8, QStringLiteral("spammer"));
        for (int i = 0; i < 6; ++i)
            add(10, QStringLiteral("seller%1").arg(i));
        const Estimate e = estimatePrice(ls, rates);
        QVERIFY(e.ok);
        QCOMPARE(e.used, 8); // spammer 2개 + 6개
        QVERIFY2(e.value >= 9.9, qPrintable(QString::number(e.value)));
    }

    void newMapSystem()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        // "지도 (16등급)": 베이스 "지도" + 구분자 map, 등급 16. 구분자 없으면 거래소가 0개를 돌려줌
        auto m = parse(QStringLiteral("poe1_ko_rare_map_t16.txt"), Game::Poe1);
        QVERIFY(m);
        QVERIFY(m->isMap);
        QCOMPARE(m->mapTier, 16);
        QCOMPARE(m->type, QStringLiteral("지도"));
        QCOMPARE(m->disc, QStringLiteral("map"));
        QHash<QString, double> pv;
        for (const ItemProp& p : m->props)
            pv.insert(p.key, p.value);
        QCOMPARE(pv.value(QStringLiteral("map_iir")), 124.0);
        QCOMPARE(pv.value(QStringLiteral("map_packsize")), 33.0);
        QCOMPARE(pv.value(QStringLiteral("map_bonus")), 87.0);
        QCOMPARE(pv.value(QStringLiteral("ilvl")), 84.0);
        for (const ParsedMod& x : m->mods)
            QVERIFY2(!x.raw.startsWith(QStringLiteral("몬스터 레벨")), qPrintable(x.raw)); // 속성 줄은 옵션 아님

        ItemFilterState st;
        const ParsedItem it = applyPreset(*m, Preset::Default, 10, &st);
        for (PropFilterState& p : st.props) {
            if (p.key == QStringLiteral("ilvl")) {
                QCOMPARE(*p.min, 84.0); // 아이템 레벨은 완화 안 함
                p.use = true;
            }
            if (p.key == QStringLiteral("map_iir")) {
                QCOMPARE(*p.min, 111.0); // 124 -10%
                p.use = true;
            }
        }
        RequestContext ctx;
        ctx.server = Lang::Ko;
        const QJsonObject q = buildTradeQuery(it, st, kw, &dbs[0], ctx).query
                                  .value(QStringLiteral("query")).toObject();
        const QJsonObject type = q.value(QStringLiteral("type")).toObject();
        QCOMPARE(type.value(QStringLiteral("option")).toString(), QStringLiteral("지도"));
        QCOMPARE(type.value(QStringLiteral("discriminator")).toString(), QStringLiteral("map"));
        const QJsonObject mf = q.value(QStringLiteral("filters")).toObject().value(QStringLiteral("map_filters")).toObject()
                                   .value(QStringLiteral("filters")).toObject();
        QCOMPARE(mf.value(QStringLiteral("map_tier")).toObject().value(QStringLiteral("min")).toDouble(), 16.0);
        QCOMPARE(mf.value(QStringLiteral("map_iir")).toObject().value(QStringLiteral("min")).toDouble(), 111.0);
        const QJsonObject misc = q.value(QStringLiteral("filters")).toObject().value(QStringLiteral("misc_filters")).toObject()
                                     .value(QStringLiteral("filters")).toObject();
        QCOMPARE(misc.value(QStringLiteral("ilvl")).toObject().value(QStringLiteral("min")).toDouble(), 84.0);

        // 변형 젬 구분자는 그대로, 일반 젬엔 구분자 안 붙음
        auto gem = parse(QStringLiteral("poe1_en_gem_transfigured.txt"), Game::Poe1);
        QVERIFY(gem && gem->transfigured && !gem->disc.isEmpty());
    }

    void mirroredAndExactDefault()
    {
        // 설정 v7: 예전 기본 10% -> 일치(0), 직접 고른 값은 그대로
        QCOMPARE(Config::defaults().searchStatRange, 0);
        const QString path = QDir::temp().filePath(QStringLiteral("pts_cfg_v7.txt"));
        for (int pct : {10, 20}) {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(QStringLiteral("{\"config_version\":6,\"options\":{\"search_stat_range\":%1}}").arg(pct).toUtf8());
            f.close();
            Config c;
            QVERIFY(c.load(path));
            QCOMPARE(c.searchStatRange, pct == 10 ? 0 : 20);
        }
        QFile::remove(path);

        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        // 한국어 "복제" 한 줄 -> 복제된 아이템, 기본은 복제된 매물만
        auto m = parse(QStringLiteral("poe1_ko_rare_ring_mirrored.txt"), Game::Poe1);
        QVERIFY(m);
        QVERIFY(m->mirrored);
        ItemFilterState st = defaultFilterState(*m);
        QCOMPARE(st.mirrored, 1);
        RequestContext ctx;
        ctx.server = Lang::Ko;
        auto misc = [&](const ItemFilterState& s) {
            return buildTradeQuery(*m, s, kw, nullptr, ctx).query
                .value(QStringLiteral("query")).toObject().value(QStringLiteral("filters")).toObject()
                .value(QStringLiteral("misc_filters")).toObject().value(QStringLiteral("filters")).toObject();
        };
        QCOMPARE(misc(st).value(QStringLiteral("mirrored")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("true"));
        st.mirrored = 0; // 복제 줄 끔 -> 조건 없음
        QVERIFY(!misc(st).contains(QStringLiteral("mirrored")));
    }

    void qualityOverTwentyAndNotFractured()
    {
        // 설정 v8: 창 위치 기본 화면 가운데
        QCOMPARE(Config::defaults().popupPosition, QStringLiteral("center"));
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        // 퀄 30 장갑: 퀄리티 기본 켬(최소 30), 분열 안 된 장비라 분열 매물 제외
        auto g = parse(QStringLiteral("poe1_ko_rare_gloves_q30.txt"), Game::Poe1);
        QVERIFY(g);
        QCOMPARE(g->quality, 30);
        QVERIFY(g->checkQuality);
        const ItemFilterState st = defaultFilterState(*g);
        QVERIFY(st.useQuality);
        QCOMPARE(*st.qualityMin, 30.0);
        QVERIFY(st.notFractured);
        RequestContext ctx;
        ctx.server = Lang::Ko;
        const QJsonObject f = buildTradeQuery(*g, st, kw, &dbs[0], ctx).query
                                  .value(QStringLiteral("query")).toObject().value(QStringLiteral("filters")).toObject();
        QCOMPARE(f.value(QStringLiteral("misc_filters")).toObject().value(QStringLiteral("filters")).toObject()
                     .value(QStringLiteral("fractured_item")).toObject().value(QStringLiteral("option")).toString(),
                 QStringLiteral("false"));
        QJsonObject qf;
        for (const QString& grp : f.keys()) {
            const QJsonObject gf = f.value(grp).toObject().value(QStringLiteral("filters")).toObject();
            if (gf.contains(QStringLiteral("quality")))
                qf = gf.value(QStringLiteral("quality")).toObject();
        }
        QCOMPARE(qf.value(QStringLiteral("min")).toDouble(), 30.0);
        // 분열된 아이템엔 분열 제외 안 넣음
        auto fa = parse(QStringLiteral("poe1_ko_magic_armour_fractured.txt"), Game::Poe1);
        QVERIFY(fa && !defaultFilterState(*fa).notFractured);
    }

    void leaguesPcOnlyNoDuplicates()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        // 거래소 리그 목록은 PC/Xbox/PlayStation 용 같은 이름을 3번 줌 -> PC 만, 중복 없이
        QStringList ids;
        for (const auto& l : dbs[0][Lang::En].leagues())
            ids << l.id;
        QVERIFY(!ids.isEmpty());
        QCOMPARE(ids.removeDuplicates(), qsizetype(0));
        QVERIFY(ids.contains(QStringLiteral("Standard")));

        // PoE2 는 realm 이 "poe2" -> 전부 남아야 함 (예전엔 "pc" 만 남겨서 비었음)
        QStringList ids2;
        for (const auto& l : dbs[1][Lang::En].leagues())
            ids2 << l.id;
        QVERIFY(ids2.contains(QStringLiteral("Standard")));
        QVERIFY(ids2.contains(QStringLiteral("Hardcore")));
        QVERIFY(ids2.size() >= 4);
        QCOMPARE(ids2.removeDuplicates(), qsizetype(0));
    }

    void mapCitadelOriginator()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        // "지도에 바란의 시타델(...) 등장": (...) 를 빼고 선택지 옵션(1=바란)으로, 태초자의 기억과 함께 기본 켬
        auto m = parse(QStringLiteral("poe1_ko_rare_map_citadel_originator.txt"), Game::Poe1);
        QVERIFY(m && m->isMap);
        const ParsedMod* cit = nullptr;
        const ParsedMod* org = nullptr;
        for (const ParsedMod& x : m->mods) {
            if (x.unmatched || !x.current())
                continue;
            if (x.current()->id.startsWith(QStringLiteral("implicit.stat_2563183002")))
                cit = &x;
            if (x.current()->id == QStringLiteral("implicit.stat_2696470877"))
                org = &x;
        }
        QVERIFY(cit && cit->checked && cit->optionStat);
        QVERIFY(org && org->checked);
        RequestContext ctx;
        ctx.server = Lang::Ko;
        const QJsonArray stats = buildTradeQuery(*m, defaultFilterState(*m), kw, &dbs[0], ctx).query
                                     .value(QStringLiteral("query")).toObject().value(QStringLiteral("stats")).toArray()
                                     .at(0).toObject().value(QStringLiteral("filters")).toArray();
        bool citOk = false, orgOk = false;
        for (const auto& v : stats) {
            const QJsonObject f = v.toObject();
            if (f.value(QStringLiteral("id")).toString() == QStringLiteral("implicit.stat_2563183002|1"))
                citOk = !f.contains(QStringLiteral("value"));
            if (f.value(QStringLiteral("id")).toString() == QStringLiteral("implicit.stat_2696470877"))
                orgOk = true;
        }
        QVERIFY(citOk && orgOk);
    }

    // APT(압축 JSON) / EE2(공백 있는 JSON, %NOT_FOUND%) 두 형식의 items.ndjson 에서 고유 그림과 베이스 칸 수를 읽음
    void uniqueArtParsing()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString path = tmp.filePath(QStringLiteral("unique-art.ndjson"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"({"name":"Leather Belt","refName":"Leather Belt","namespace":"ITEM","icon":"https://x/Belt3.png","w":2}
{"name":"Cobalt Jewel","refName":"Cobalt Jewel","namespace":"ITEM","icon":"https://x/Jewel.png"}
{"name": "Vaal Axe", "refName": "Vaal Axe", "namespace": "ITEM", "w": 2, "h": 4}
{"name":"Headhunter","refName":"Headhunter","namespace":"UNIQUE","unique":{"base":"Leather Belt"},"icon":"https://x/Headhunter.png"}
{"name":"Headhunter","refName":"Headhunter","namespace":"UNIQUE","unique":{"base":"Leather Belt"},"icon":"https://x/Variant.png"}
{"name": "Lost", "refName": "Lost", "namespace": "UNIQUE", "unique": {"base": "Cobalt Jewel"}, "icon": "%NOT_FOUND%"}

not json
)");
        f.close();
        UniqueArtDb art;
        QVERIFY(art.load(path));
        QCOMPARE(art.icon(QStringLiteral("Headhunter"), QStringLiteral("Leather Belt")), QStringLiteral("https://x/Headhunter.png"));
        QVERIFY(art.icon(QStringLiteral("Headhunter"), QStringLiteral("Heavy Belt")).isEmpty()); // 베이스까지 맞아야 함
        QVERIFY(art.icon(QStringLiteral("Lost"), QStringLiteral("Cobalt Jewel")).isEmpty());
        QCOMPARE(art.baseCells(QStringLiteral("Leather Belt")), QPoint(2, 1));
        QCOMPARE(art.baseCells(QStringLiteral("Cobalt Jewel")), QPoint(1, 1));
        QCOMPARE(art.baseCells(QStringLiteral("Vaal Axe")), QPoint(2, 4));
        QCOMPARE(art.baseCells(QStringLiteral("Unknown")), QPoint());
        QVERIFY(!UniqueArtDb().load(tmp.filePath(QStringLiteral("missing.ndjson"))));
    }

    // 분할됨: 분할 안 된 아이템은 시즌 리그에서 분할 매물 제외(자동), 분할된 아이템은 화면 콤보(기본 예)
    void splitItemFilter()
    {
        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::En;
        it.isGear = true;
        it.rarityId = QStringLiteral("rare");
        it.type = QStringLiteral("Assassin's Mitts");
        RequestContext ctx;
        ctx.server = Lang::En;
        ctx.league = QStringLiteral("Covens");
        auto split = [&](const ParsedItem& item, const ItemFilterState& st) {
            return searchFilters(buildTradeQuery(item, st, kw, nullptr, ctx).query.value(QStringLiteral("query")).toObject(),
                                 "misc_filters")
                .value(QStringLiteral("split")).toObject().value(QStringLiteral("option")).toString();
        };
        // 분할 안 된 아이템: 칸 없음(-1), 분할 매물 제외
        QCOMPARE(defaultFilterState(it).split, -1);
        QCOMPARE(split(it, defaultFilterState(it)), QStringLiteral("false"));
        // 분할된 아이템: 기본 예 -> 분할 매물만
        it.split = true;
        ItemFilterState st = defaultFilterState(it);
        QCOMPARE(st.split, 1);
        QCOMPARE(split(it, st), QStringLiteral("true"));
        st.split = 0; // 모두: 조건 없음
        QVERIFY(split(it, st).isEmpty());
        st.split = 2; // 아니요: 분할 안 된 매물만
        QCOMPARE(split(it, st), QStringLiteral("false"));
        // 영구 리그도 분할된 아이템은 화면 선택을 따름
        ctx.league = QStringLiteral("Standard");
        QCOMPARE(split(it, defaultFilterState(it)), QStringLiteral("true"));
        // PoE2 거래소엔 분할 필터가 없어서 분할 표시가 붙어도 칸·조건 없음
        ParsedItem poe2 = it;
        poe2.game = Game::Poe2;
        QCOMPARE(defaultFilterState(poe2).split, -1);
    }

    // 미감정 고유가 아니면 후보도 미확인 필터도 없음
    void unidentifiedNonUniqueDefaults()
    {
        ParsedItem rare;
        rare.rarityId = QStringLiteral("rare");
        rare.type = QStringLiteral("Leather Belt");
        rare.unidentified = true;
        QVERIFY(!needsUniquePick(rare));
        QCOMPARE(defaultFilterState(rare).identified, 0);
        ParsedItem known;
        known.rarityId = QStringLiteral("unique");
        known.type = QStringLiteral("Leather Belt");
        known.name = QStringLiteral("Headhunter");
        QVERIFY(!needsUniquePick(known));
        QCOMPARE(defaultFilterState(known).identified, 0);
        GameDb empty;
        ParsedItem unid = known;
        unid.name.clear();
        unid.unidentified = true;
        QVERIFY(needsUniquePick(unid));
        QCOMPARE(defaultFilterState(unid).identified, 2);
        QVERIFY(pts::unidentifiedUniqueCandidates(unid, empty).isEmpty()); // 데이터 없으면 베이스로 검색
        // 필터 데이터가 없어도 미확인 조건은 misc_filters 로 들어감
        RequestContext ctx;
        ctx.server = Lang::En;
        const QJsonObject q = buildTradeQuery(unid, defaultFilterState(unid), kw, nullptr, ctx).query
                                  .value(QStringLiteral("query")).toObject();
        QCOMPARE(searchFilters(q, "misc_filters").value(QStringLiteral("identified")).toObject()
                     .value(QStringLiteral("option")).toString(), QStringLiteral("false"));
        QVERIFY(!q.contains(QStringLiteral("name")));
    }

    // 미감정 고유: 같은 베이스 고유 후보(거래소 데이터 기준) + 그림, 고르면 이름과 미확인 매물로 검색
    void unidentifiedUniqueCandidates()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto ko = parse(QStringLiteral("poe1_ko_unique_unidentified_belt.txt"), Game::Poe1);
        auto en = parse(QStringLiteral("poe1_en_unique_unidentified_belt.txt"), Game::Poe1);
        QVERIFY(ko && en);
        for (const ParsedItem* it : {&*ko, &*en}) {
            QVERIFY(it->unidentified);
            QVERIFY(it->name.isEmpty());
            QVERIFY(needsUniquePick(*it));
        }
        QCOMPARE(ko->type, QStringLiteral("가죽 허리띠"));

        const QVector<UniqueCandidate> koCands = pts::unidentifiedUniqueCandidates(*ko, dbs[0]);
        const QVector<UniqueCandidate> enCands = pts::unidentifiedUniqueCandidates(*en, dbs[0]);
        QCOMPARE(koCands.size(), 12);
        QCOMPARE(enCands.size(), koCands.size());
        QStringList koNames, enNames;
        for (const auto& c : koCands)
            koNames << c.name;
        for (const auto& c : enCands)
            enNames << c.name;
        QCOMPARE(QSet<QString>(koNames.begin(), koNames.end()).size(), koNames.size()); // 같은 이름은 하나만
        QVERIFY(koNames.contains(QStringLiteral("헤드헌터")) && koNames.contains(QStringLiteral("헤드헌터 모조품")));
        QVERIFY(enNames.contains(QStringLiteral("Headhunter")) && enNames.contains(QStringLiteral("Replica Headhunter")));
        if (dbs[0].art.isLoaded()) {
            const UniqueCandidate& hh = koCands[koNames.indexOf(QStringLiteral("헤드헌터"))];
            const UniqueCandidate& replica = koCands[koNames.indexOf(QStringLiteral("헤드헌터 모조품"))];
            QVERIFY2(hh.icon.contains(QStringLiteral("Headhunter")), qPrintable(hh.icon));
            QCOMPARE(replica.icon, hh.icon); // 모조품은 그림이 같아서 이름으로 고름
            QCOMPARE(hh.cells, QPoint(2, 1));
            QCOMPARE(enCands[enNames.indexOf(QStringLiteral("Headhunter"))].icon, hh.icon);
        }

        // 고르기 전: 베이스 + 미확인 매물만
        const ItemFilterState st = defaultFilterState(*ko);
        QCOMPARE(st.identified, 2);
        QJsonObject q = searchQuery(*ko, st);
        QCOMPARE(searchFilters(q, "misc_filters").value(QStringLiteral("identified")).toObject()
                     .value(QStringLiteral("option")).toString(), QStringLiteral("false"));
        QVERIFY(!q.contains(QStringLiteral("name")));
        // 고른 뒤: 이름 + 베이스 + 미확인 매물, 글로벌 서버면 영문 이름
        ParsedItem picked = *ko;
        picked.name = QStringLiteral("헤드헌터");
        q = searchQuery(picked, defaultFilterState(picked));
        QCOMPARE(q.value(QStringLiteral("name")).toString(), QStringLiteral("헤드헌터"));
        QCOMPARE(q.value(QStringLiteral("type")).toString(), QStringLiteral("가죽 허리띠"));
        RequestContext ctx;
        ctx.server = Lang::En;
        ctx.league = QStringLiteral("Covens");
        const TradeQuery global = buildTradeQuery(picked, defaultFilterState(picked), kw, &dbs[0], ctx);
        QCOMPARE(global.server, Lang::En);
        const QJsonObject gq = global.query.value(QStringLiteral("query")).toObject();
        QCOMPARE(gq.value(QStringLiteral("name")).toString(), QStringLiteral("Headhunter"));
        QCOMPARE(gq.value(QStringLiteral("type")).toString(), QStringLiteral("Leather Belt"));
        QCOMPARE(searchFilters(gq, "misc_filters").value(QStringLiteral("identified")).toObject()
                     .value(QStringLiteral("option")).toString(), QStringLiteral("false"));
    }

    void foilUnique()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        RequestContext ctx;
        ctx.server = Lang::Ko;
        auto miscOf = [&](const ParsedItem& it) {
            const QJsonObject f = buildTradeQuery(it, defaultFilterState(it), kw, &dbs[0], ctx).query
                                      .value(QStringLiteral("query")).toObject().value(QStringLiteral("filters")).toObject();
            return f;
        };
        // 반짝이 버전 니미스: 반짝이 버전만 검색
        auto foil = parse(QStringLiteral("poe1_ko_unique_ring_foil.txt"), Game::Poe1);
        QVERIFY(foil && foil->foil);
        QCOMPARE(foil->rarityFilter, QStringLiteral("uniquefoil"));
        QJsonObject f = miscOf(*foil);
        QCOMPARE(f.value(QStringLiteral("type_filters")).toObject().value(QStringLiteral("filters")).toObject()
                     .value(QStringLiteral("rarity")).toObject().value(QStringLiteral("option")).toString(),
                 QStringLiteral("uniquefoil"));
        QVERIFY(!f.value(QStringLiteral("misc_filters")).toObject().value(QStringLiteral("filters")).toObject()
                     .contains(QStringLiteral("foil_variation")));
        // 일반 고유: 반짝이 버전 제외
        auto plain = parse(QStringLiteral("poe1_ko_unique_gull.txt"), Game::Poe1);
        QVERIFY(plain && !plain->foil);
        f = miscOf(*plain);
        QCOMPARE(f.value(QStringLiteral("misc_filters")).toObject().value(QStringLiteral("filters")).toObject()
                     .value(QStringLiteral("foil_variation")).toObject().value(QStringLiteral("option")).toString(),
                 QStringLiteral("none"));
    }

    void runHotkeyMigration()
    {
        // {Run} 키 없던 설정 -> Alt+D(v6) -> Alt+E(v10) -> PoE1 Alt+D / PoE2 Alt+E(v11) -> PoE2 Alt+V(v13) + Ctrl+C 감시 켬
        // 직접 지정한 설정 -> 그대로 + 감시 끔(예전 동작)
        const QString path = QDir::temp().filePath(QStringLiteral("pts_cfg_v6.txt"));
        for (int key : {0, 0x77}) {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(QStringLiteral("{\"config_version\":5,\"options\":{},\"shortcuts\":[{\"keycode\":%1,\"modifiers\":0,\"value\":\"{Run}\"}]}")
                        .arg(key).toUtf8());
            f.close();
            Config c;
            QVERIFY(c.load(path));
            if (key == 0) {
                QCOMPARE(c.shortcuts.size(), 3); // + v14 {OCR}
                QCOMPARE(c.shortcuts[0].keycode, 0x44);
                QCOMPARE(c.shortcuts[0].modifiers, 1);
                QCOMPARE(c.shortcuts[0].game, QStringLiteral("poe1"));
                QCOMPARE(c.shortcuts[1].keycode, 0x56);
                QCOMPARE(c.shortcuts[1].modifiers, 1);
                QCOMPARE(c.shortcuts[1].game, QStringLiteral("poe2"));
                QCOMPARE(c.shortcuts[2].keycode, 0x56);
                QCOMPARE(c.shortcuts[2].modifiers, 5);
                QVERIFY(c.shortcuts[2].value.startsWith(QStringLiteral("{OCR}")));
            } else {
                QCOMPARE(c.shortcuts.size(), 2); // + v14 {OCR}
                QCOMPARE(c.shortcuts[0].keycode, key);
                QCOMPARE(c.shortcuts[0].modifiers, 0);
                QVERIFY(c.shortcuts[0].game.isEmpty());
            }
            QCOMPARE(c.clipboardWatch, key == 0);
        }
        QFile::remove(path);

        const Config def = Config::defaults();
        QCOMPARE(def.shortcuts[0].keycode, 0x44);
        QCOMPARE(def.shortcuts[0].modifiers, 1);
        QCOMPARE(def.shortcuts[0].game, QStringLiteral("poe1"));
        QCOMPARE(def.shortcuts[1].keycode, 0x56);
        QCOMPARE(def.shortcuts[1].modifiers, 1);
        QCOMPARE(def.shortcuts[1].game, QStringLiteral("poe2"));
        QCOMPARE(def.runShortcutHint(), QStringLiteral("PoE1 Alt+D / PoE2 Alt+V (또는 Ctrl+C)"));
        QCOMPARE(def.shortcuts[2].keycode, 0x56); // PoE2 Alt+Shift+V {OCR}
        QCOMPARE(def.shortcuts[2].modifiers, 5);
        QCOMPARE(def.shortcuts[2].game, QStringLiteral("poe2"));
        QVERIFY(def.shortcuts[2].value.startsWith(QStringLiteral("{OCR}")));

        // v10 -> v11: 기본 Alt+E 단일 {Run} 은 PoE1 Alt+D + PoE2 Alt+E 로 분리, Alt+D 사용 중이거나 커스텀 키면 유지
        struct Case { int ver; int key; int mod; QString extra; int count; int firstKey; QString firstGame; };
        // (개수는 v14 {OCR} 포함)
        const QVector<Case> cases = {
            {9, 0x44, 1, QString(), 3, 0x44, QStringLiteral("poe1")},
            {9, 0x44, 1, QStringLiteral(",{\"keycode\":69,\"modifiers\":1,\"value\":\"{Pause}\"}"), 3, 0x44, QString()},
            {10, 0x45, 1, QString(), 3, 0x44, QStringLiteral("poe1")},
            {10, 0x45, 1, QStringLiteral(",{\"keycode\":68,\"modifiers\":1,\"value\":\"{Pause}\"}"), 3, 0x45, QString()},
            {10, 0x43, 2, QString(), 2, 0x43, QString()},
        };
        const QString path10 = QDir::temp().filePath(QStringLiteral("pts_cfg_v11.txt"));
        for (const Case& t : cases) {
            QFile f(path10);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(QStringLiteral("{\"config_version\":%1,\"options\":{},\"shortcuts\":["
                                   "{\"keycode\":%2,\"modifiers\":%3,\"value\":\"{Run}\"}%4]}")
                        .arg(t.ver).arg(t.key).arg(t.mod).arg(t.extra).toUtf8());
            f.close();
            Config c;
            QVERIFY(c.load(path10));
            QCOMPARE(c.shortcuts.size(), t.count);
            QCOMPARE(c.shortcuts[0].keycode, t.firstKey);
            QCOMPARE(c.shortcuts[0].modifiers, t.mod);
            QCOMPARE(c.shortcuts[0].game, t.firstGame);
        }
        QFile::remove(path10);

        // v12 -> v13: PoE2 전용 {Run} 기본값 Alt+E 만 Alt+V 로. PoE2 에서 Alt+V 를 이미 쓰거나 공통/커스텀 키면 유지
        struct Case13 { QString runGame; int key; QString extra; int expectKey; };
        const QVector<Case13> cases13 = {
            {QStringLiteral("poe2"), 0x45, QString(), 0x56},
            {QStringLiteral("poe2"), 0x45, QStringLiteral(",{\"keycode\":86,\"modifiers\":1,\"value\":\"{Pause}\"}"), 0x45},
            {QStringLiteral("poe2"), 0x45, QStringLiteral(",{\"keycode\":86,\"modifiers\":1,\"value\":\"{Pause}\",\"game\":\"poe2\"}"), 0x45},
            {QStringLiteral("poe2"), 0x45, QStringLiteral(",{\"keycode\":86,\"modifiers\":1,\"value\":\"{Pause}\",\"game\":\"poe1\"}"), 0x56},
            {QString(), 0x45, QString(), 0x45},
            {QStringLiteral("poe2"), 0x52, QString(), 0x52},
        };
        const QString path13 = QDir::temp().filePath(QStringLiteral("pts_cfg_v13.txt"));
        for (const Case13& t : cases13) {
            QFile f(path13);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(QStringLiteral("{\"config_version\":12,\"options\":{},\"shortcuts\":["
                                   "{\"keycode\":%1,\"modifiers\":1,\"value\":\"{Run}\",\"game\":\"%2\"}%3]}")
                        .arg(t.key).arg(t.runGame, t.extra).toUtf8());
            f.close();
            Config c;
            QVERIFY(c.load(path13));
            QCOMPARE(c.shortcuts[0].keycode, t.expectKey);
            QCOMPARE(c.shortcuts[0].modifiers, 1);
            QCOMPARE(c.shortcuts[0].game, t.runGame);
        }
        QFile::remove(path13);

        // v13 -> v14: {OCR} Alt+Shift+V(PoE2) 추가. 이미 {OCR} 이 있거나 PoE2 에서 Alt+Shift+V 를 쓰면 안 넣음
        struct Case14 { QString extra; bool added; };
        const QVector<Case14> cases14 = {
            {QString(), true},
            {QStringLiteral(",{\"keycode\":79,\"modifiers\":2,\"value\":\"{ocr} 내 설정\"}"), false},
            {QStringLiteral(",{\"keycode\":86,\"modifiers\":5,\"value\":\"{Pause}\"}"), false},
            {QStringLiteral(",{\"keycode\":86,\"modifiers\":5,\"value\":\"{Pause}\",\"game\":\"poe2\"}"), false},
            {QStringLiteral(",{\"keycode\":86,\"modifiers\":5,\"value\":\"{Pause}\",\"game\":\"poe1\"}"), true},
        };
        const QString path14 = QDir::temp().filePath(QStringLiteral("pts_cfg_v14.txt"));
        for (const Case14& t : cases14) {
            QFile f(path14);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(QStringLiteral("{\"config_version\":13,\"options\":{},\"shortcuts\":["
                                   "{\"keycode\":68,\"modifiers\":1,\"value\":\"{Run}\",\"game\":\"poe1\"},"
                                   "{\"keycode\":86,\"modifiers\":1,\"value\":\"{Run}\",\"game\":\"poe2\"}%1]}")
                        .arg(t.extra).toUtf8());
            f.close();
            Config c;
            QVERIFY(c.load(path14));
            int ocr = 0;
            for (const Shortcut& sc : c.shortcuts)
                ocr += sc.value.startsWith(QStringLiteral("{OCR}")) ? 1 : 0;
            QCOMPARE(ocr, t.added ? 1 : 0);
            if (t.added) {
                QVERIFY(c.shortcuts[2].value.startsWith(QStringLiteral("{OCR}"))); // {Run} 바로 뒤
                QCOMPARE(c.shortcuts[2].keycode, 0x56);
                QCOMPARE(c.shortcuts[2].modifiers, 5);
                QCOMPARE(c.shortcuts[2].game, QStringLiteral("poe2"));
            }
        }
        QFile::remove(path14);

        // 게임별 단축키·팝업 위치 저장/복원 + 시작 안내 문구
        const QString pathSave = QDir::temp().filePath(QStringLiteral("pts_cfg_pos_game.txt"));
        Config saved = Config::defaults();
        saved.popupPosition = QStringLiteral("last");
        saved.popupPos = QPoint(320, 180);
        saved.game = QStringLiteral("poe2");
        saved.clipboardWatch = false;
        QVERIFY(!saved.runAsAdmin); // 기본은 꺼짐 (켜면 실행마다 UAC 창)
        saved.runAsAdmin = true;
        QCOMPARE(saved.runShortcutHint(), QStringLiteral("Alt+V"));
        QVERIFY(saved.save(pathSave));
        Config loaded;
        QVERIFY(loaded.load(pathSave));
        QVERIFY(loaded.runAsAdmin);
        QCOMPARE(loaded.popupPosition, QStringLiteral("last"));
        QVERIFY(loaded.popupPos.has_value());
        QCOMPARE(*loaded.popupPos, QPoint(320, 180));
        QCOMPARE(loaded.shortcuts[0].game, QStringLiteral("poe1"));
        QCOMPARE(loaded.shortcuts[1].game, QStringLiteral("poe2"));
        QVERIFY(loaded.shortcuts[0].matchesGame(Game::Poe1));
        QVERIFY(!loaded.shortcuts[0].matchesGame(Game::Poe2));
        QVERIFY(loaded.shortcuts[1].matchesGame(Game::Poe2));
        QVERIFY(!loaded.shortcuts[1].matchesGame(Game::Poe1));
        QFile::remove(pathSave);
    }

    void hideoutHotkeyMigration()
    {
        // v9: 은신처가 예전 기본값 F2 면 F5 로, F5 를 이미 쓰거나 다른 키로 바꾼 설정은 그대로
        const QString path = QDir::temp().filePath(QStringLiteral("pts_cfg_v9.txt"));
        struct Case { QString extra; int hideoutKey; int expected; };
        const QVector<Case> cases = {
            {QString(), 113, 116},
            {QStringLiteral(",{\"keycode\":116,\"modifiers\":0,\"value\":\"{Pause}\"}"), 113, 113},
            {QString(), 120, 120},
        };
        for (const Case& t : cases) {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(QStringLiteral("{\"config_version\":8,\"options\":{},\"shortcuts\":["
                                   "{\"keycode\":%1,\"modifiers\":0,\"value\":\"{Enter}/hideout{Enter}\"},"
                                   "{\"keycode\":115,\"modifiers\":0,\"value\":\"{Enter}/exit{Enter}\"}%2]}")
                        .arg(t.hideoutKey).arg(t.extra).toUtf8());
            f.close();
            Config c;
            QVERIFY(c.load(path));
            QCOMPARE(c.shortcuts[0].keycode, t.expected);
            QCOMPARE(c.shortcuts[1].keycode, 115);
        }
        QFile::remove(path);
        const Config d = Config::defaults();
        for (const Shortcut& s : d.shortcuts) {
            if (s.value.contains(QStringLiteral("/hideout")))
                QCOMPARE(s.keycode, 116);
            if (s.value.contains(QStringLiteral("/exit")))
                QCOMPARE(s.keycode, 115);
        }
    }

    void queryPriceCurrency()
    {
        ParsedItem item;
        item.type = QStringLiteral("Two-Stone Ring");
        RequestContext ctx;
        auto priceOf = [&] {
            return searchFilters(buildTradeQuery(item, {}, kw, nullptr, ctx).query
                                     .value(QStringLiteral("query")).toObject(), "trade_filters")
                .value(QStringLiteral("price")).toObject();
        };
        QVERIFY(priceOf().isEmpty()); // 등가물 = 필터 없음
        ctx.priceOption = QStringLiteral("chaos_divine");
        QCOMPARE(priceOf(), QJsonObject({{QStringLiteral("option"), QStringLiteral("chaos_divine")}}));
        ctx.priceMin = 5;
        QCOMPARE(priceOf().value(QStringLiteral("option")).toString(), QStringLiteral("chaos_divine"));
        QCOMPARE(priceOf().value(QStringLiteral("min")).toDouble(), 5.0);

        const Config d = Config::defaults();
        QCOMPARE(d.tradeStatus, QStringLiteral("securable"));
        QCOMPARE(d.priceCurrencyFor(Game::Poe1), QStringLiteral("chaos_divine"));
        QCOMPARE(d.priceCurrencyFor(Game::Poe2), QStringLiteral("exalted_chaos_divine"));
        for (Game g : {Game::Poe1, Game::Poe2}) {
            bool found = false;
            for (const TradeChoice& pc : priceCurrencies(g))
                found = found || pc.id == d.priceCurrencyFor(g);
            QVERIFY(found);
        }
        for (const TradeChoice& pc : priceCurrencies(Game::Poe1))
            QVERIFY(pc.id != QStringLiteral("exalted_chaos_divine")); // PoE1 거래소는 거절함

        // v14 -> v15: PoE2 예전 기본값만 새 기본값으로. 직접 고른 값, 등가물, v15 에서 다시 고른 값은 유지
        struct Case { int ver; QString options; QString poe2; };
        const QVector<Case> cases = {
            {14, QStringLiteral("\"price_currency_poe2\":\"exalted_divine\""), QStringLiteral("exalted_chaos_divine")},
            {14, QString(), QStringLiteral("exalted_chaos_divine")},
            {14, QStringLiteral("\"price_currency_poe2\":\"divine\""), QStringLiteral("divine")},
            {14, QStringLiteral("\"price_currency_poe2\":\"\""), QString()},
            {15, QStringLiteral("\"price_currency_poe2\":\"exalted_divine\""), QStringLiteral("exalted_divine")},
        };
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString path = tmp.filePath(QStringLiteral("config.txt"));
        for (const Case& t : cases) {
            QVERIFY(json::writeRaw(path, QStringLiteral("{\"config_version\":%1,\"options\":{%2},\"shortcuts\":[]}")
                                             .arg(t.ver).arg(t.options).toUtf8()));
            Config c;
            QVERIFY(c.load(path));
            QCOMPARE(c.priceCurrencyPoe2, t.poe2);
            QCOMPARE(c.priceCurrency, QStringLiteral("chaos_divine"));
            QCOMPARE(c.configVersion, Config::kConfigVersion);
        }
    }

    // ---------------- 실데이터 테스트
    void poe1RareRing()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto it = parse(QStringLiteral("poe1_en_rare_ring.txt"), Game::Poe1);
        QVERIFY(it);
        QCOMPARE(it->lang, Lang::En);
        QCOMPARE(it->category, QStringLiteral("accessory.ring"));
        QCOMPARE(it->type, QStringLiteral("Two-Stone Ring"));
        QCOMPARE(it->rarityId, QStringLiteral("rare"));
        QCOMPARE(it->itemLevel, 81);
        QVERIFY(it->corrupted);
        QCOMPARE(it->mods.size(), 5);

        const ParsedMod* imp = findMod(*it, QStringLiteral("stat_4277795662"));
        QVERIFY(imp);
        QCOMPARE(imp->modType, QStringLiteral("implicit"));
        QCOMPARE(imp->current()->id, QStringLiteral("implicit.stat_4277795662"));
        QCOMPARE(*imp->min, 15.0);
        QVERIFY(imp->resistance);

        const ParsedMod* life = findMod(*it, QStringLiteral("stat_3299347043"));
        QVERIFY(life);
        QCOMPARE(life->current()->id, QStringLiteral("pseudo.pseudo_total_life"));
        QCOMPARE(*life->min, 41.0);
        QVERIFY(!life->max);

        const ParsedMod* fire = findMod(*it, QStringLiteral("stat_3372524247"));
        QVERIFY(fire && fire->resistance && fire->totalRes);
        QCOMPARE(*fire->min, 38.0);
        QVERIFY(it->unmatched.isEmpty());
    }

    void poe1RareSwordLocalAndDps()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto it = parse(QStringLiteral("poe1_en_rare_sword.txt"), Game::Poe1);
        QVERIFY(it);
        QCOMPARE(it->category, QStringLiteral("weapon.rapier"));
        QVERIFY(it->isWeapon);
        QCOMPARE(it->sockets, 4);
        QCOMPARE(it->links, 3);
        QCOMPARE(it->quality, 20);

        const ParsedMod* fire = findMod(*it, QStringLiteral("stat_709508406"));
        QVERIFY2(fire, "Adds # to # Fire Damage (Local) 로 잡혀야 함");
        QCOMPARE(fire->current()->id, QStringLiteral("explicit.stat_709508406"));
        QCOMPARE(*fire->min, 15.0); // (10+20)/2
        QVERIFY(!fire->max);

        const ParsedMod* as = findMod(*it, QStringLiteral("stat_210067635"));
        QVERIFY2(as, "공속은 로컬(stat_210067635)이어야 함");
        QCOMPARE(as->current()->id, QStringLiteral("explicit.stat_210067635"));

        QVERIFY(it->hasDps);
        QVERIFY(it->pdps > 100 && it->pdps < 200);
        QVERIFY(it->edps > 20 && it->edps < 40);
        // 물리+원소가 섞이면 전체 DPS 줄도 있음
        auto hasProp = [](const ParsedItem& x, const char* key) {
            return std::any_of(x.props.begin(), x.props.end(), [&](const ItemProp& p) { return p.key == QLatin1String(key); });
        };
        QVERIFY(hasProp(*it, "dps"));
        // 물리만 있는 무기는 전체 DPS = 물리 DPS 라 물리 DPS 한 줄만, 그게 자동 체크
        const auto crossbow = parseText(QStringLiteral(
            "Item Class: Crossbows\nRarity: Rare\nDoom Bolt\nSiege Crossbow\n--------\n"
            "Quality: +29% (augmented)\nPhysical Damage: 414-1,043 (augmented)\nAttacks per Second: 2.07 (augmented)\n"
            "--------\nItem Level: 82\n"), Game::Poe2);
        QVERIFY(crossbow && crossbow->hasDps);
        QVERIFY(!hasProp(*crossbow, "dps"));
        QVERIFY(hasProp(*crossbow, "pdps"));
        QVERIFY(std::any_of(crossbow->props.begin(), crossbow->props.end(),
                            [](const ItemProp& p) { return p.key == QLatin1String("pdps") && p.use; }));
    }

    void poe1ClusterJewel()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto it = parse(QStringLiteral("poe1_en_cluster.txt"), Game::Poe1);
        QVERIFY(it);
        QCOMPARE(it->category, QStringLiteral("jewel.cluster"));
        QCOMPARE(it->mods.size(), 4);
        const ParsedMod* passives = findMod(*it, QStringLiteral("stat_3086156145"));
        QVERIFY(passives);
        QCOMPARE(passives->current()->id, QStringLiteral("enchant.stat_3086156145"));
        QVERIFY(passives->checked);
        QCOMPARE(*passives->max, 8.0); // reverse 목록이라 min/max 뒤집힘 (원본 동작)

        const ParsedMod* ench = findMod(*it, QStringLiteral("stat_3948993189"));
        QVERIFY(ench);
        QVERIFY(ench->optionStat);
        QCOMPARE(ench->current()->id, QStringLiteral("enchant.stat_3948993189"));
        QCOMPARE(ench->current()->option.toInt(), 13);
        QVERIFY(ench->checked);

        QVERIFY(findMod(*it, QStringLiteral("stat_1705633890")));
    }

    void poe1TransfiguredGem()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto it = parse(QStringLiteral("poe1_en_gem_transfigured.txt"), Game::Poe1);
        QVERIFY(it);
        QVERIFY(it->isGem);
        QVERIFY(it->detail);
        QCOMPARE(it->type, QStringLiteral("Arc"));
        QCOMPARE(it->disc, QStringLiteral("alt_y"));
        QCOMPARE(it->level, 20);
        QVERIFY(it->levelMax && it->checkLevel && it->checkQuality);
        QCOMPARE(it->category, QStringLiteral("gem.activegem"));
    }

    void poe1VaalGemSkillSection()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto typeOf = [&](const ParsedItem& it, Lang server) {
            RequestContext ctx;
            ctx.server = server;
            const ItemFilterState st = defaultFilterState(it);
            return buildTradeQuery(it, st, kw, &dbs[0], ctx).query
                .value(QStringLiteral("query")).toObject().value(QStringLiteral("type"));
        };
        // 헤더는 기본 젬 이름, 바알 스킬 이름은 뒤쪽 한 줄 섹션 -> 바알 젬으로 검색
        struct Case {
            const char* fx;
            Lang lang;
            const char* base;
            const char* vaal;
        };
        const Case cases[] = {
            {"poe1_ko_gem_vaal_haste.txt", Lang::Ko, "가속", "바알 가속"},
            {"poe1_en_gem_vaal_haste.txt", Lang::En, "Haste", "Vaal Haste"},
        };
        for (const Case& c : cases) {
            auto it = parse(QString::fromUtf8(c.fx), Game::Poe1);
            QVERIFY2(it, c.fx);
            QVERIFY(it->isGem && it->vaalGem && it->corrupted && !it->transfigured);
            QCOMPARE(it->rawType, QString::fromUtf8(c.base));
            QCOMPARE(it->type, QString::fromUtf8(c.vaal));
            QVERIFY(it->disc.isEmpty());
            QCOMPARE(it->category, QStringLiteral("gem.activegem"));
            QCOMPARE(it->level, 20);
            QVERIFY(it->levelMax && it->checkLevel);
            QCOMPARE(defaultFilterState(*it).corrupted, 1);
            QCOMPARE(typeOf(*it, c.lang).toString(), QString::fromUtf8(c.vaal));
        }
        // 한국어 아이템을 영어 서버로 검색해도 바알 젬
        auto ko = parse(QStringLiteral("poe1_ko_gem_vaal_haste.txt"), Game::Poe1);
        QVERIFY(ko);
        QCOMPARE(typeOf(*ko, Lang::En).toString(), QStringLiteral("Vaal Haste"));

        // 헤더에 바알 이름이 바로 있는 형식은 그대로
        auto hdr = parseText(QStringLiteral("Item Class: Skill Gems\nRarity: Gem\nVaal Haste\n--------\n"
                                            "Aura, Spell, AoE, Duration, Vaal\nLevel: 20 (Max)\n--------\nCorrupted"),
                             Game::Poe1);
        QVERIFY(hdr && hdr->vaalGem);
        QCOMPARE(hdr->type, QStringLiteral("Vaal Haste"));

        // 바알 변형 젬: 헤더 변형 이름 먼저 풀고, 같은 구분자의 바알 젬으로
        auto gemText = [](const QString& cls, const QString& head, const QString& vaal, const QString& corrupt) {
            return cls + QStringLiteral("\n") + head + QStringLiteral("\n--------\nLevel: 20 (Max)\n--------\n") + vaal +
                   QStringLiteral("\n--------\n") + corrupt;
        };
        const QString enCls = QStringLiteral("Item Class: Skill Gems\nRarity: Gem");
        const QString koCls = QStringLiteral("아이템 종류: 스킬 젬\n아이템 희귀도: 젬");
        struct TfCase {
            const char* head;
            const char* vaal;
            const char* disc;
            bool ko;
        };
        const TfCase tf[] = {
            {"Arc of Oscillating", "Vaal Arc", "alt_y", false},
            {"Arc of Surging", "Vaal Arc", "alt_x", false},
            {"뇌동의 연쇄 번개", "바알 연쇄 번개", "alt_y", true},
            {"쇄도의 연쇄 번개", "바알 연쇄 번개", "alt_x", true},
        };
        for (const TfCase& c : tf) {
            auto g = parseText(gemText(c.ko ? koCls : enCls, QString::fromUtf8(c.head), QString::fromUtf8(c.vaal),
                                       c.ko ? QStringLiteral("타락") : QStringLiteral("Corrupted")),
                               Game::Poe1);
            QVERIFY2(g, c.head);
            QVERIFY2(g->vaalGem && g->transfigured, c.head);
            QCOMPARE(g->type, QString::fromUtf8(c.vaal));
            QCOMPARE(g->disc, QString::fromUtf8(c.disc));
            const QJsonObject t = typeOf(*g, c.ko ? Lang::Ko : Lang::En).toObject();
            QCOMPARE(t.value(QStringLiteral("option")).toString(), QString::fromUtf8(c.vaal));
            QCOMPARE(t.value(QStringLiteral("discriminator")).toString(), QString::fromUtf8(c.disc));
        }
        // 구분자가 안 맞는 바알 줄이면 안 바꿈 (변형 구분자 유지)
        auto mis = parseText(gemText(enCls, QStringLiteral("Arc of Oscillating"), QStringLiteral("Vaal Haste"),
                                     QStringLiteral("Corrupted")),
                             Game::Poe1);
        QVERIFY(mis && mis->transfigured && !mis->vaalGem);
        QCOMPARE(mis->type, QStringLiteral("Arc"));
        QCOMPARE(mis->disc, QStringLiteral("alt_y"));
        // 일반 기본 젬 + 바알 줄 -> 구분자 없는 바알 젬 (변형 바알 젬으로 안 감)
        auto base = parseText(gemText(enCls, QStringLiteral("Arc"), QStringLiteral("Vaal Arc"), QStringLiteral("Corrupted")),
                              Game::Poe1);
        QVERIFY(base && base->vaalGem && !base->transfigured);
        QCOMPARE(base->type, QStringLiteral("Vaal Arc"));
        QVERIFY(base->disc.isEmpty());

        // 바알 섹션 없는 일반 타락 젬은 기본 젬 그대로
        auto plain = parseText(QStringLiteral("아이템 종류: 스킬 젬\n아이템 희귀도: 젬\n가속\n--------\n"
                                              "오라, 주문, 효과 범위, 지속시간\n레벨: 20 (최대)\n--------\n"
                                              "아이템 홈에 장착하여 스킬을 획득하십시오. 제거하려면 홈을 우클릭하십시오.\n"
                                              "--------\n타락"),
                               Game::Poe1);
        QVERIFY(plain && plain->isGem && plain->corrupted && !plain->vaalGem);
        QCOMPARE(plain->type, QStringLiteral("가속"));
        QCOMPARE(typeOf(*plain, Lang::Ko).toString(), QStringLiteral("가속"));
    }

    void modifiableFilter()
    {
        // 데이터 없이: 수정 가능 = 타락 아님 + 복제 아님, 기존 타락/두 번 타락/복제 선택보다 우선
        ParsedItem it;
        it.game = Game::Poe1;
        it.rarityId = QStringLiteral("rare");
        it.isGear = true;
        it.top = QStringLiteral("armour");
        it.corrupted = true;
        it.mirrored = true;
        ItemFilterState st;
        QCOMPARE(defaultFilterState(it).modifiable, false); // 기본 꺼짐
        st.corrupted = 1;
        st.twiceCorrupted = 1;
        st.mirrored = 1;
        auto misc = [&](Game g) {
            it.game = g;
            RequestContext ctx;
            const QJsonObject f = buildTradeQuery(it, st, kw, nullptr, ctx).query
                                      .value(QStringLiteral("query")).toObject().value(QStringLiteral("filters")).toObject();
            QJsonObject out;
            for (const QString& grp : f.keys()) {
                const QJsonObject gf = f.value(grp).toObject().value(QStringLiteral("filters")).toObject();
                for (const QString& k : gf.keys())
                    out.insert(k, gf.value(k));
            }
            return out;
        };
        QJsonObject m = misc(Game::Poe1);
        QCOMPARE(m.value(QStringLiteral("corrupted")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("true"));
        QCOMPARE(m.value(QStringLiteral("mirrored")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("true"));
        st.modifiable = true;
        for (Game g : {Game::Poe1, Game::Poe2}) {
            m = misc(g);
            QCOMPARE(m.value(QStringLiteral("corrupted")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("false"));
            QCOMPARE(m.value(QStringLiteral("mirrored")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("false"));
            QVERIFY(!m.contains(QStringLiteral("twice_corrupted")));
        }
        if (!haveData)
            return;
        // 실제 아이템 (PoE1 두 번 타락 고유 / 복제 반지, PoE2 타락 갑옷), DB 필터 그룹으로도 같음
        struct Fx {
            const char* fx;
            Game g;
            Lang l;
        };
        for (const Fx& f : {Fx{"poe1_ko_unique_twice_corrupted.txt", Game::Poe1, Lang::Ko},
                            Fx{"poe1_ko_rare_ring_mirrored.txt", Game::Poe1, Lang::Ko},
                            Fx{"poe2_en_rare_armour.txt", Game::Poe2, Lang::En}}) {
            auto p = parse(QString::fromUtf8(f.fx), f.g);
            QVERIFY2(p, f.fx);
            ItemFilterState s = defaultFilterState(*p);
            s.modifiable = true;
            RequestContext ctx;
            ctx.server = f.l;
            const QJsonObject mf = buildTradeQuery(*p, s, kw, &dbs[gi(f.g)], ctx).query
                                       .value(QStringLiteral("query")).toObject().value(QStringLiteral("filters")).toObject()
                                       .value(QStringLiteral("misc_filters")).toObject().value(QStringLiteral("filters")).toObject();
            QCOMPARE(mf.value(QStringLiteral("corrupted")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("false"));
            QCOMPARE(mf.value(QStringLiteral("mirrored")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("false"));
            QVERIFY2(!mf.contains(QStringLiteral("twice_corrupted")), f.fx);
        }
    }

    void poe1MagicFracturedItemLevel()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto query = [&](const ParsedItem& it) {
            RequestContext ctx;
            ctx.server = Lang::En;
            return buildTradeQuery(it, defaultFilterState(it), kw, &dbs[0], ctx).query
                .value(QStringLiteral("query")).toObject();
        };
        auto ilvl = [](const QJsonObject& q) {
            return q.value(QStringLiteral("filters")).toObject().value(QStringLiteral("misc_filters")).toObject()
                .value(QStringLiteral("filters")).toObject().value(QStringLiteral("ilvl")).toObject();
        };
        // 마법 분열 바알 도끼 (ilvl 85, 분열 물리% + 명중): 아이템 레벨 최소 85 기본, 최대 없음, 분열 두 옵션 유지
        const QString txt = fixture(QStringLiteral("poe1_en_magic_axe_fractured.txt"));
        auto ax = parseText(txt, Game::Poe1);
        QVERIFY(ax && ax->fractured && ax->advanced && ax->rarityId == QStringLiteral("magic") && ax->isGear);
        QCOMPARE(ax->type, QStringLiteral("Vaal Axe"));
        QCOMPARE(ax->itemLevel, 85);
        QVERIFY(ax->checkLevel);
        const ItemFilterState st = defaultFilterState(*ax);
        QVERIFY(st.useLevel);
        QVERIFY(st.levelMin.has_value());
        QCOMPARE(*st.levelMin, 85.0);
        QVERIFY(!st.levelMax);
        const QJsonObject q = query(*ax);
        QCOMPARE(ilvl(q).value(QStringLiteral("min")).toDouble(), 85.0);
        QVERIFY(!ilvl(q).contains(QStringLiteral("max")));
        QStringList ids;
        for (const auto& f : q.value(QStringLiteral("stats")).toArray().first().toObject().value(QStringLiteral("filters")).toArray()) {
            if (!f.toObject().value(QStringLiteral("disabled")).toBool())
                ids << f.toObject().value(QStringLiteral("id")).toString();
        }
        QVERIFY2(ids.contains(QStringLiteral("fractured.stat_1509134228")), qPrintable(ids.join(QLatin1Char(','))));
        QVERIFY2(ids.contains(QStringLiteral("fractured.stat_691932474")), qPrintable(ids.join(QLatin1Char(','))));

        // 분열 없는 같은 마법 도끼 / 희귀 분열 도끼는 예전처럼 아이템 레벨 끔
        QString plain = txt;
        plain.replace(QStringLiteral("{ Fractured Prefix Modifier"), QStringLiteral("{ Prefix Modifier"));
        plain.remove(QStringLiteral("\n--------\nFractured Item"));
        QVERIFY(!plain.contains(QStringLiteral("Fractured")));
        auto p = parseText(plain, Game::Poe1);
        QVERIFY(p && !p->fractured && !p->checkLevel);
        for (const ParsedMod& m : p->mods)
            QVERIFY2(m.modType != QStringLiteral("fractured"), qPrintable(m.raw));
        QVERIFY(ilvl(query(*p)).isEmpty());
        QString rare = txt;
        rare.replace(QStringLiteral("Rarity: Magic\nChampion's Vaal Axe"), QStringLiteral("Rarity: Rare\nDoom Edge\nVaal Axe"));
        auto r = parseText(rare, Game::Poe1);
        QVERIFY(r && r->fractured && r->rarityId == QStringLiteral("rare") && !r->checkLevel);
    }

    void poe1TransfiguredGemImbued()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto query = [&](const ParsedItem& it, Lang server) {
            RequestContext ctx;
            ctx.server = server;
            return buildTradeQuery(it, defaultFilterState(it), kw, &dbs[0], ctx).query
                .value(QStringLiteral("query")).toObject();
        };
        auto filter = [](const QJsonObject& q, const char* key) {
            const QJsonObject f = q.value(QStringLiteral("filters")).toObject();
            for (const QString& grp : f.keys()) {
                const QJsonObject gf = f.value(grp).toObject().value(QStringLiteral("filters")).toObject();
                if (gf.contains(QLatin1String(key)))
                    return gf.value(QLatin1String(key)).toObject();
            }
            return QJsonObject();
        };
        // 사용자 클립보드 (Covens): 변성 + 타락, 부여 안 됨. "부여된" 매물(보조 젬 내장, 1 div)이 섞이지 않게 부여 제외
        struct Case {
            const char* fx;
            Lang lang;
            bool imbued;
        };
        const Case cases[] = {
            {"poe1_ko_gem_transfigured_massacre.txt", Lang::Ko, false},
            {"poe1_ko_gem_transfigured_imbued.txt", Lang::Ko, true},
            {"poe1_en_gem_transfigured_imbued.txt", Lang::En, true},
        };
        for (const Case& c : cases) {
            auto it = parse(QString::fromUtf8(c.fx), Game::Poe1);
            QVERIFY2(it, c.fx);
            QVERIFY(it->isGem && it->transfigured && it->corrupted && !it->vaalGem);
            QCOMPARE(it->imbued, c.imbued);
            QCOMPARE(it->type, c.lang == Lang::Ko ? QStringLiteral("천상의 단도") : QStringLiteral("Ethereal Knives"));
            QCOMPARE(it->disc, QStringLiteral("alt_y"));
            QCOMPARE(it->level, 20);
            QCOMPARE(it->quality, 20);
            QVERIFY(it->levelMax && it->checkLevel && it->checkQuality);
            QCOMPARE(it->corruptDefault, 1);
            for (Lang server : {Lang::Ko, Lang::En}) {
                const QJsonObject q = query(*it, server);
                const QJsonObject type = q.value(QStringLiteral("type")).toObject();
                QCOMPARE(type.value(QStringLiteral("option")).toString(),
                         server == Lang::Ko ? QStringLiteral("천상의 단도") : QStringLiteral("Ethereal Knives"));
                QCOMPARE(type.value(QStringLiteral("discriminator")).toString(), QStringLiteral("alt_y"));
                QCOMPARE(filter(q, "gem_level").value(QStringLiteral("min")).toDouble(), 20.0);
                QCOMPARE(filter(q, "quality").value(QStringLiteral("min")).toDouble(), 20.0);
                QCOMPARE(filter(q, "corrupted").value(QStringLiteral("option")).toString(), QStringLiteral("true"));
                QCOMPARE(filter(q, "gem_imbued").value(QStringLiteral("option")).toString(),
                         c.imbued ? QStringLiteral("true") : QStringLiteral("false"));
            }
        }
        // 젬이 아니면 부여 필터 안 넣음
        auto ring = parse(QStringLiteral("poe1_ko_rare_ring.txt"), Game::Poe1);
        QVERIFY(ring && !ring->imbued);
        QVERIFY(filter(query(*ring, Lang::Ko), "gem_imbued").isEmpty());
    }

    void poe1Unique()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto it = parse(QStringLiteral("poe1_en_unique.txt"), Game::Poe1);
        QVERIFY(it);
        QCOMPARE(it->name, QStringLiteral("Kaom's Heart"));
        QCOMPARE(it->type, QStringLiteral("Glorious Plate"));
        QCOMPARE(it->rarityFilter, QStringLiteral("unique"));
        const ParsedMod* life = findMod(*it, QStringLiteral("stat_3299347043"));
        QVERIFY(life && life->checked);

        const QJsonObject q = searchQuery(*it, defaultFilterState(*it));
        QCOMPARE(q.value(QStringLiteral("name")).toString(), QStringLiteral("Kaom's Heart"));
    }

    void poe1Currency()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto it = parse(QStringLiteral("poe1_en_currency.txt"), Game::Poe1);
        QVERIFY(it);
        QVERIFY(it->isCurrency && it->detail);
        QCOMPARE(it->exchangeId, QStringLiteral("divine"));
        QCOMPARE(it->stackSize, 3);
        QVERIFY(!it->detailText.contains(QStringLiteral("Shift click")));
    }

    void poe1KoreanRing()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto it = parse(QStringLiteral("poe1_ko_rare_ring.txt"), Game::Poe1);
        QVERIFY(it);
        QCOMPARE(it->lang, Lang::Ko);
        QCOMPARE(it->category, QStringLiteral("accessory.ring"));
        QCOMPARE(it->type, QStringLiteral("쌍보석 반지"));
        QCOMPARE(it->mods.size(), 5);
        const ParsedMod* life = findMod(*it, QStringLiteral("stat_3299347043"));
        QVERIFY(life);
        QCOMPARE(life->current()->id, QStringLiteral("pseudo.pseudo_total_life"));
        QCOMPARE(life->current()->label, QStringLiteral("유사"));

        QString t, n;
        QVERIFY(dbs[0].translateItem(Lang::Ko, Lang::En, it->type, QString(), &t, &n));
        QCOMPARE(t, QStringLiteral("Two-Stone Ring"));
    }

    void poe1AdvancedTiers()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto it = parse(QStringLiteral("poe1_en_advanced.txt"), Game::Poe1);
        QVERIFY(it);
        QCOMPARE(it->category, QStringLiteral("armour.boots"));
        QCOMPARE(it->mods.size(), 4);
        QCOMPARE(it->mods[0].modType, QStringLiteral("implicit"));
        const ParsedMod* ms = findMod(*it, QStringLiteral("stat_2250533757"));
        QVERIFY(ms);
        QCOMPARE(ms->tier, 1);
        const ParsedMod* life = findMod(*it, QStringLiteral("stat_3299347043"));
        QVERIFY(life);
        QCOMPARE(life->tier, 5);
        QCOMPARE(*life->min, 64.0);
        QVERIFY(life->text.startsWith(QStringLiteral("T5 ")));
    }

    // ---------------- 보상 목록 OCR (탐험 룬 조합)
    void rewardOcrQuantityAndPrice()
    {
        QString rest;
        QCOMPARE(reward::splitQuantity(QStringLiteral("1x Cadigan's Epiphany"), &rest), 1);
        QCOMPARE(rest, QStringLiteral("Cadigan's Epiphany"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("lx Aldur's Saga"), &rest), 1); // 1 을 l 로 읽음
        QCOMPARE(rest, QStringLiteral("Aldur's Saga"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("12x 룬 합금"), &rest), 12);
        QCOMPARE(rest, QStringLiteral("룬 합금"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("四 2x 알두르의 영웅담"), &rest), 2); // 룬 아이콘 잡음
        QCOMPARE(rest, QStringLiteral("알두르의 영웅담"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("룬 합금 x3"), &rest), 3);
        QCOMPARE(rest, QStringLiteral("룬 합금"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("무작위 화폐 5개"), &rest), 5);
        QCOMPARE(rest, QStringLiteral("무작위 화폐"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("신성한 오브 12개"), &rest), 12);
        QCOMPARE(rest, QStringLiteral("신성한 오브"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("신성한 오브 123개"), &rest), 123);
        QCOMPARE(rest, QStringLiteral("신성한 오브"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("엑잘티드 오브 30개"), &rest), 30);
        QCOMPARE(rest, QStringLiteral("엑잘티드 오브"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("신성한 오브12개"), &rest), 12);
        QCOMPARE(rest, QStringLiteral("신성한 오브"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("신성한 오브 x12"), &rest), 12);
        QCOMPARE(rest, QStringLiteral("신성한 오브"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("신성한 오브 1000개"), &rest), 1);
        QCOMPARE(rest, QStringLiteral("신성한 오브 1000개"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("완벽한 카오스 오브 x3"), &rest), 3);
        QCOMPARE(rest, QStringLiteral("완벽한 카오스 오브"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("3)( 제왕의 오브"), &rest), 3); // Windows OCR: x 를 ")(" 로 읽음
        QCOMPARE(rest, QStringLiteral("제왕의 오브"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("1)( 마석학 유동체 (16레벨)"), &rest), 1);
        QCOMPARE(rest, QStringLiteral("마석학 유동체 (16레벨)"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("마석학 유동체 (20레벨)"), &rest), 1); // (20 은 수량 아님
        QCOMPARE(rest, QStringLiteral("마석학 유동체 (20레벨)"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("Void Flux"), &rest), 1); // Flux 의 x 는 수량 아님
        QCOMPARE(rest, QStringLiteral("Void Flux"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("Void Flux 18"), &rest), 1); // Flux 뒤 숫자도 수량 아님
        QCOMPARE(rest, QStringLiteral("Void Flux 18"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("Void Flux x2"), &rest), 2);
        QCOMPARE(rest, QStringLiteral("Void Flux"));
        QCOMPARE(reward::splitQuantity(QStringLiteral("Thaumaturgic Flux (Level 18)"), &rest), 1);
        QCOMPARE(rest, QStringLiteral("Thaumaturgic Flux (Level 18)"));

        QCOMPARE(reward::nameKey(QStringLiteral("Cadigan's Epiphany")), QStringLiteral("cadigansepiphany"));
        QCOMPARE(reward::nameKey(QStringLiteral("룬 합금")), QStringLiteral("룬합금"));
        QCOMPARE(reward::similarity(QStringLiteral("abcd"), QStringLiteral("abcd")), 1.0);
        QCOMPARE(reward::similarity(QStringLiteral("abcd"), QStringLiteral("abed")), 0.75);

        QCOMPARE(reward::formatPrice(1.25, 200), QStringLiteral("1.25 div"));
        QCOMPARE(reward::formatPrice(12.34, 200), QStringLiteral("12.3 div"));
        QCOMPARE(reward::formatPrice(0.08, 195.7), QStringLiteral("16 ex"));
        QCOMPARE(reward::formatPrice(0.005, 200), QStringLiteral("1.0 ex"));
        QCOMPARE(reward::formatPrice(0.001, 200), QStringLiteral("0.20 ex"));
        QCOMPARE(reward::formatPrice(0.5, 0), QStringLiteral("0.500 div"));
        QCOMPARE(reward::formatPrice(0, 200), QStringLiteral("-"));

        // 영역은 게임 창 기준 (창 높이 단위) -> 창을 옮기거나 크기를 바꿔도 따라감
        const QRect client(100, 50, 1600, 900);
        const QRect sel(120, 230, 400, 300);
        const QRectF units = reward::toClientUnits(sel, client);
        QCOMPARE(reward::fromClientUnits(units, client), sel);
        QCOMPARE(reward::fromClientUnits(units, QRect(300, 80, 1600, 900)), QRect(320, 260, 400, 300));
        QCOMPARE(reward::fromClientUnits(units, QRect(0, 0, 1920, 1080)), QRect(24, 216, 480, 360));
    }

    void rewardOcrMatchesStaticNames()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString stats = QStringLiteral(
            "{\"result\":[{\"id\":\"explicit\",\"label\":\"Explicit\",\"entries\":"
            "[{\"id\":\"explicit.stat_1\",\"text\":\"+# to maximum Life\",\"type\":\"explicit\"}]}]}");
        struct E { const char* group; const char* id; QString ko; QString en; };
        const QVector<E> entries = {
            {"Verisium", "runic-alloy", QStringLiteral("룬 합금"), QStringLiteral("Runic Alloy")},
            {"Verisium", "verisium", QStringLiteral("베리시움"), QStringLiteral("Verisium")},
            {"Verisium", "exceptional-verisium", QStringLiteral("특출난 베리시움"), QStringLiteral("Exceptional Verisium")},
            {"Runes", "cadigans-epiphany", QStringLiteral("캐디건의 통찰"), QStringLiteral("Cadigan's Epiphany")},
            {"Runes", "astrids-creativity", QStringLiteral("아스트리드의 창의성"), QStringLiteral("Astrid's Creativity")},
            {"Runes", "lesser-desert-rune", QStringLiteral("하위 사막 룬"), QStringLiteral("Lesser Desert Rune")},
            {"Runes", "lesser-glacial-rune", QStringLiteral("하위 빙하 룬"), QStringLiteral("Lesser Glacial Rune")},
            {"Expedition", "sep", QStringLiteral("미가공 스킬 젬"), QStringLiteral("Flux")}, // 거래소 목록 구분선
            {"Expedition", "aldurs-saga", QStringLiteral("알두르의 영웅담"), QStringLiteral("Aldur's Saga")},
            {"Expedition", "thaumaturgic-flux-8", QStringLiteral("마석학 유동체 (8레벨)"), QStringLiteral("Thaumaturgic Flux (Level 8)")},
            {"Expedition", "thaumaturgic-flux-18", QStringLiteral("마석학 유동체 (18레벨)"), QStringLiteral("Thaumaturgic Flux (Level 18)")},
            {"Fragments", "runic-splinter", QStringLiteral("룬 파편"), QStringLiteral("Runic Splinter")},
            {"Runes", "iron-rune", QStringLiteral("철 룬"), QStringLiteral("Iron Rune")},
            {"Ritual", "ox-idol", QStringLiteral("소 우상"), QStringLiteral("Ox Idol")},
        };
        GameDb db;
        for (Lang l : {Lang::Ko, Lang::En}) {
            QMap<QString, QJsonArray> groups;
            for (const E& e : entries)
                groups[QString::fromLatin1(e.group)].append(QJsonObject{{QStringLiteral("id"), QString::fromLatin1(e.id)},
                                                                        {QStringLiteral("text"), l == Lang::Ko ? e.ko : e.en}});
            QJsonArray result;
            for (auto it = groups.cbegin(); it != groups.cend(); ++it)
                result.append(QJsonObject{{QStringLiteral("id"), it.key()}, {QStringLiteral("label"), it.key()},
                                          {QStringLiteral("entries"), it.value()}});
            const QString dir = tmp.filePath(l == Lang::Ko ? QStringLiteral("ko") : QStringLiteral("en"));
            QVERIFY(QDir().mkpath(dir));
            QFile sf(dir + QStringLiteral("/stats.json"));
            QVERIFY(sf.open(QIODevice::WriteOnly));
            sf.write(stats.toUtf8());
            sf.close();
            QFile tf(dir + QStringLiteral("/static.json"));
            QVERIFY(tf.open(QIODevice::WriteOnly));
            tf.write(QJsonDocument(QJsonObject{{QStringLiteral("result"), result}}).toJson());
            tf.close();
            QString err;
            QVERIFY2(db[l].load(dir, &err), qPrintable(err));
        }

        const QStringList texts = {
            QStringLiteral("Runeshape Combinations"),        // 제목: 못 맞춤
            QStringLiteral("1x Cadigan's Epiphany"),
            QStringLiteral("lx Astrid's Creativlty"),        // OCR 오타 (l/i)
            QStringLiteral("四 2x Aldur's Saga"),
            QStringLiteral("1x 룬 합금"),
            QStringLiteral("3x 특출난 베리시움"),            // "베리시움" 이 아니라 더 긴 이름
            QStringLiteral("1x 하위 사먁 룬"),               // 한 글자 틀려도 형제 이름(빙하 룬)과 구분
            QStringLiteral("1x Thaumaturgic Flux (Level 18)"), // 8 이 아니라 18
            QStringLiteral("Flux"),                          // 구분선 이름에 맞으면 안 됨
            QStringLiteral("1x 룬 파편"),
        };
        QVector<OcrLine> lines;
        for (int i = 0; i < texts.size(); ++i)
            lines.push_back({texts[i], QRectF(0, i * 20, 200, 16)});
        QStringList unmatched;
        const QVector<RewardHit> hits = reward::match(lines, db, &unmatched);
        QStringList got;
        for (const RewardHit& h : hits)
            got << QStringLiteral("%1:%2:%3").arg(h.id).arg(h.qty).arg(h.lang == Lang::Ko ? QStringLiteral("ko") : QStringLiteral("en"));
        QCOMPARE(got, (QStringList{QStringLiteral("cadigans-epiphany:1:en"), QStringLiteral("astrids-creativity:1:en"),
                                   QStringLiteral("aldurs-saga:2:en"), QStringLiteral("runic-alloy:1:ko"),
                                   QStringLiteral("exceptional-verisium:3:ko"), QStringLiteral("lesser-desert-rune:1:ko"),
                                   QStringLiteral("thaumaturgic-flux-18:1:en"), QStringLiteral("runic-splinter:1:ko")}));
        QCOMPARE(hits[0].group, QStringLiteral("Runes"));
        QCOMPARE(hits[0].name, QStringLiteral("Cadigan's Epiphany"));
        QCOMPARE(hits[3].name, QStringLiteral("룬 합금"));
        QVERIFY(hits[1].score < 1.0);
        QVERIFY(!hits[1].partial);

        // 이름이 줄 안에 들어 있기만 하면 대략값으로 표시
        QStringList um2;
        const QVector<RewardHit> pile = reward::match({{QStringLiteral("1x 베리시움 더미"), {}}}, db, &um2);
        QCOMPARE(pile.size(), 1);
        QCOMPARE(pile[0].id, QStringLiteral("verisium"));
        QVERIFY(pile[0].partial);
        QCOMPARE(unmatched, (QStringList{QStringLiteral("Runeshape Combinations"), QStringLiteral("Flux")}));

        // Windows 한국어 OCR: x 를 ")(" 로 읽고, 룬 아이콘을 한자로 읽음 -> 수량은 살리고 아이콘 줄은 못 맞춘 줄에도 안 넣음
        QStringList um3;
        const QVector<RewardHit> win =
            reward::match({{QStringLiteral("3)( 룬 합금"), {}}, {QStringLiteral("囹변囹圄"), {}}, {QStringLiteral("㉧표晷目되"), {}}}, db, &um3);
        QCOMPARE(win.size(), 1);
        QCOMPARE(win[0].id, QStringLiteral("runic-alloy"));
        QCOMPARE(win[0].qty, 3);
        QVERIFY2(um3.isEmpty(), qPrintable(um3.join(QLatin1Char('|'))));

        // 짧은 한글 이름: 3글자 이하("철 룬", "소 우상")는 자모 유사도로 헷갈리지 않게 정확 일치만 허용, 4글자 이상("배리시움")은 퍼지 허용
        QStringList um4;
        const QVector<RewardHit> shortHits = reward::match(
            {{QStringLiteral("1x 철 룬"), {}}, {QStringLiteral("1x 절 룬"), {}}, {QStringLiteral("1x 손 우상"), {}},
             {QStringLiteral("2x 배리시움"), {}}},
            db, &um4);
        QCOMPARE(shortHits.size(), 2);
        QCOMPARE(shortHits[0].id, QStringLiteral("iron-rune"));
        QCOMPARE(shortHits[1].id, QStringLiteral("verisium"));
        QCOMPARE(shortHits[1].qty, 2);
        QCOMPARE(um4, QStringList{QStringLiteral("1x 손 우상")});

        // searchReward 가상 아이템 텍스트 파싱: stackSize > 0 과 exchangeId 설정 확인
        GameDb dbs2[2];
        dbs2[gi(Game::Poe2)] = db;
        ItemParser parser2(kw, dbs2, &checked);
        const auto synKo = parser2.parse(
            QStringLiteral("아이템 종류: 재화\n아이템 희귀도: 화폐\n룬 합금\n--------\n중첩 개수: 1/10\n"), Game::Poe2, {});
        QVERIFY(synKo);
        QCOMPARE(synKo->stackSize, 1);
        QCOMPARE(synKo->exchangeId, QStringLiteral("runic-alloy"));
        const auto synEn = parser2.parse(
            QStringLiteral("Item Class: Stackable Currency\nRarity: Currency\nRunic Alloy\n--------\nStack Size: 1/10\n"),
            Game::Poe2, {});
        QVERIFY(synEn);
        QCOMPARE(synEn->stackSize, 1);
        QCOMPARE(synEn->exchangeId, QStringLiteral("runic-alloy"));
    }

    void ninjaOverviewParse()
    {
        const QByteArray body = R"({"core":{"items":[],"rates":{"exalted":195.7,"chaos":32.15},"primary":"divine","secondary":"chaos"},
            "lines":[{"id":"blazing-flux","primaryValue":0.08149},{"id":"runic-alloy","primaryValue":0.0052},{"id":"zero","primaryValue":0}]})";
        const auto o = NinjaPrices::parse(body);
        QVERIFY(o);
        QCOMPARE(o->exaltedPerDivine, 195.7);
        QCOMPARE(o->chaosPerDivine, 32.15);
        QCOMPARE(o->divine.value(QStringLiteral("blazing-flux")), 0.08149);
        QCOMPARE(o->divine.value(QStringLiteral("divine")), 1.0);
        QVERIFY(!o->divine.contains(QStringLiteral("zero")));
        QVERIFY(!NinjaPrices::parse(R"({"core":{"primary":"exalted"},"lines":[]})")); // 단위 모름
        QVERIFY(!NinjaPrices::parse("not json"));

        // 거래소 static 그룹과 poe.ninja 분류가 다른 항목 확장 및 ID 기준 조회 + 15분 만료
        QCOMPARE(NinjaPrices::typesForGroup(QStringLiteral("Expedition")),
                 (QStringList{QStringLiteral("Expedition"), QStringLiteral("Ritual"), QStringLiteral("Runes"),
                              QStringLiteral("Idols")}));
        QCOMPARE(NinjaPrices::typesForGroup(QStringLiteral("Vaal")),
                 (QStringList{QStringLiteral("Currency"), QStringLiteral("SoulCores")}));
        QCOMPARE(NinjaPrices::expandTypes({QStringLiteral("Expedition"), QStringLiteral("Runes")}),
                 (QStringList{QStringLiteral("Expedition"), QStringLiteral("Ritual"), QStringLiteral("Runes"),
                              QStringLiteral("Idols")}));

        NinjaPrices np;
        const QDateTime t0 = QDateTime::fromSecsSinceEpoch(1000000, QTimeZone::utc());
        NinjaPrices::Overview ritual;
        ritual.exaltedPerDivine = 200.0;
        ritual.divine.insert(QStringLiteral("uhtreds-saga"), 0.16);
        ritual.divine.insert(QStringLiteral("voranas-saga"), 0.09);
        NinjaPrices::Overview runes;
        runes.exaltedPerDivine = 210.0;
        runes.divine.insert(QStringLiteral("emergent-vigour"), 0.25);
        NinjaPrices::Overview idols;
        idols.exaltedPerDivine = 205.0;
        idols.divine.insert(QStringLiteral("carved-majesty"), 7.78);
        np.seedCache(QStringLiteral("LeagueA"), QStringLiteral("Ritual"), ritual, t0);
        np.seedCache(QStringLiteral("LeagueA"), QStringLiteral("Runes"), runes, t0.addSecs(60));
        np.seedCache(QStringLiteral("LeagueA"), QStringLiteral("Idols"), idols, t0);

        // 거래소 그룹은 Expedition 이지만 poe.ninja 의 Ritual / Runes / Idols 에서 ID 로 찾음
        const QDateTime fresh = t0.addSecs(14 * 60 + 59);
        QCOMPARE(np.divine(QStringLiteral("LeagueA"), QStringLiteral("Expedition"), QStringLiteral("uhtreds-saga"), fresh),
                 std::optional<double>(0.16));
        QCOMPARE(np.divine(QStringLiteral("LeagueA"), QStringLiteral("Expedition"), QStringLiteral("emergent-vigour"), fresh),
                 std::optional<double>(0.25));
        QCOMPARE(np.divine(QStringLiteral("LeagueA"), QStringLiteral("Expedition"), QStringLiteral("carved-majesty"), fresh),
                 std::optional<double>(7.78));
        QCOMPARE(np.divine(QStringLiteral("LeagueA"), QStringLiteral("OtherGroup"), QStringLiteral("carved-majesty"), fresh),
                 std::optional<double>(7.78));
        QCOMPARE(np.exaltedPerDivine(QStringLiteral("LeagueA"), fresh), 210.0); // 가장 최근 fresh 캐시 환율

        // 15분 경과 시 만료된 가격과 환율은 사용하지 않음 (Runes 는 60초 늦게 받아서 아직 유효)
        const QDateTime at15 = t0.addSecs(15 * 60);
        QVERIFY(!np.divine(QStringLiteral("LeagueA"), QStringLiteral("Expedition"), QStringLiteral("uhtreds-saga"), at15));
        QVERIFY(!np.divine(QStringLiteral("LeagueA"), QStringLiteral("Expedition"), QStringLiteral("carved-majesty"), at15));
        QCOMPARE(np.divine(QStringLiteral("LeagueA"), QStringLiteral("Expedition"), QStringLiteral("emergent-vigour"), at15),
                 std::optional<double>(0.25));
        QCOMPARE(np.exaltedPerDivine(QStringLiteral("LeagueA"), at15), 210.0);

        const QDateTime allExpired = t0.addSecs(16 * 60);
        QVERIFY(!np.divine(QStringLiteral("LeagueA"), QStringLiteral("Expedition"), QStringLiteral("emergent-vigour"), allExpired));
        QCOMPARE(np.exaltedPerDivine(QStringLiteral("LeagueA"), allExpired), 0.0);

        // 갱신 시각(fetchedAt) 및 조회 실패(hasError) 상태 구분
        QCOMPARE(np.fetchedAt(QStringLiteral("LeagueA"), {QStringLiteral("Expedition")}, fresh), std::optional<QDateTime>(t0));
        QVERIFY(!np.hasError(QStringLiteral("LeagueA"), {QStringLiteral("Expedition")}, fresh));
        np.seedFailure(QStringLiteral("LeagueA"), QStringLiteral("Expedition"), fresh);
        // Ritual/Runes/Idols 는 아직 fresh 지만 Expedition 타입 자체는 실패 상태
        QVERIFY(np.hasError(QStringLiteral("LeagueA"), {QStringLiteral("Expedition")}, fresh));
        QVERIFY(!np.fetchedAt(QStringLiteral("LeagueA"), {QStringLiteral("Expedition")}, allExpired).has_value());
        np.seedFailure(QStringLiteral("LeagueA"), QStringLiteral("Ritual"), allExpired);
        QVERIFY(np.hasError(QStringLiteral("LeagueA"), {QStringLiteral("Ritual")}, allExpired));
    }

    void ninjaUniqueBest()
    {
        // stash item overview: 고유 줄은 uniques 로, static id 맵에는 안 넣음
        const QByteArray body = R"({"core":{"rates":{"exalted":256.1,"chaos":20.13},"primary":"divine"},"lines":[
            {"id":1,"name":"Mageblood","baseType":"Heavy Belt","category":"Belt","primaryValue":400,"listingCount":1100},
            {"id":2,"name":"The Gnashing Sash","baseType":"Rawhide Belt","category":"Belt","primaryValue":360,"listingCount":5},
            {"id":3,"name":"Waistgate","baseType":"Runemastered Plate Belt","category":"Belt","primaryValue":900,"listingCount":12},
            {"id":4,"name":"Kalandra\u0027s Touch","baseType":"Ring","category":"Ring","primaryValue":36.4,"listingCount":64},
            {"id":5,"name":"Thin Ring","baseType":"Iron Ring","category":"Ring","primaryValue":99,"listingCount":2},
            {"id":6,"name":"Zero","baseType":"Iron Ring","category":"Ring","primaryValue":0,"listingCount":50}]})";
        const auto o = NinjaPrices::parse(body);
        QVERIFY(o);
        QCOMPARE(o->exaltedPerDivine, 256.1);
        QCOMPARE(o->uniques.size(), 5);
        QCOMPARE(o->divine.size(), 1); // "divine" 만
        QVERIFY(NinjaPrices::isUniqueType(QStringLiteral("UniqueAccessories")));
        QVERIFY(!NinjaPrices::isUniqueType(QStringLiteral("Currency")));

        const auto restricted = NinjaPrices::parseRestricted(
            "{\"cargoquery\":[{\"title\":{\"name\":\"The Gnashing Sash\"}},{\"title\":{\"name\":\"Ako&#039;s Answer\"}}]}");
        QVERIFY(restricted);
        QVERIFY(restricted->contains(QStringLiteral("Ako's Answer")));
        QVERIFY(!NinjaPrices::parseRestricted("{}"));

        // 모루 강화본(Waistgate Runemastered), 드롭 제한(Gnashing Sash), 매물 5개 미만(Thin Ring) 제외
        auto best = NinjaPrices::pickBestUnique(o->uniques, {QStringLiteral("Belt")}, *restricted);
        QVERIFY(best);
        QCOMPARE(best->name, QStringLiteral("Mageblood"));
        best = NinjaPrices::pickBestUnique(o->uniques, {QStringLiteral("Ring")}, *restricted);
        QVERIFY(best);
        QCOMPARE(best->name, QStringLiteral("Kalandra's Touch"));
        best = NinjaPrices::pickBestUnique(o->uniques, {}, *restricted);
        QCOMPARE(best->name, QStringLiteral("Mageblood"));
        QVERIFY(!NinjaPrices::pickBestUnique(o->uniques, {QStringLiteral("Amulet")}, *restricted));

        // 캐시 + 드롭 제한 목록: 목록을 아직 못 받았으면 거르지 않음
        NinjaPrices np;
        const QDateTime t0 = QDateTime::fromSecsSinceEpoch(1000000, QTimeZone::utc());
        np.seedCache(QStringLiteral("L"), QStringLiteral("UniqueAccessories"), *o, t0);
        const QStringList belt{QStringLiteral("Belt")};
        const QStringList ring{QStringLiteral("Ring")};
        QCOMPARE(np.bestUnique(QStringLiteral("L"), QStringLiteral("UniqueAccessories"), belt, t0)->name,
                 QStringLiteral("Mageblood"));
        np.seedCache(QStringLiteral("L"), QStringLiteral("UniqueAccessories"),
                     *NinjaPrices::parse(R"({"core":{"primary":"divine"},"lines":[
                         {"name":"The Gnashing Sash","baseType":"Rawhide Belt","category":"Belt","primaryValue":360,"listingCount":5}]})"),
                     t0);
        QCOMPARE(np.bestUnique(QStringLiteral("L"), QStringLiteral("UniqueAccessories"), belt, t0)->name,
                 QStringLiteral("The Gnashing Sash"));
        np.seedRestricted(*restricted, t0);
        QVERIFY(!np.bestUnique(QStringLiteral("L"), QStringLiteral("UniqueAccessories"), belt, t0));
        QVERIFY(!np.bestUnique(QStringLiteral("L"), QStringLiteral("UniqueAccessories"), ring, t0));
        QVERIFY(!np.bestUnique(QStringLiteral("L"), QStringLiteral("UniqueAccessories"), belt, t0.addSecs(16 * 60)));
    }

    void rewardOcrUniqueCategories()
    {
        // "고유 반지" 같은 줄은 데이터 없이도 고유 종류로 맞춤
        const GameDb db;
        QStringList unmatched;
        const QVector<RewardHit> hits = reward::match(
            {{QStringLiteral("고유 반지"), {}}, {QStringLiteral("1x 고유 허리띠"), {}}, {QStringLiteral("고유 목걸0l"), {}},
             {QStringLiteral("Unique Belt"), {}}, {QStringLiteral("고유 한손 철퇴"), {}}, {QStringLiteral("고유 장화"), {}}},
            db, &unmatched);
        QCOMPARE(hits.size(), 6);
        for (const RewardHit& h : hits)
            QVERIFY(h.unique);
        QCOMPARE(hits[0].id, QStringLiteral("accessory.ring"));
        QCOMPARE(hits[0].group, QStringLiteral("UniqueAccessories"));
        QCOMPARE(hits[0].lang, Lang::Ko);
        QCOMPARE(hits[1].id, QStringLiteral("accessory.belt"));
        QCOMPARE(hits[2].id, QStringLiteral("accessory.amulet"));
        QVERIFY(reward::isLowConfidence(hits[2]));
        QCOMPARE(hits[3].id, QStringLiteral("accessory.belt"));
        QCOMPARE(hits[3].lang, Lang::En);
        QCOMPARE(hits[4].id, QStringLiteral("weapon.onemace"));
        QCOMPARE(hits[4].group, QStringLiteral("UniqueWeapons"));
        QCOMPARE(hits[5].id, QStringLiteral("armour.boots"));
        QVERIFY(unmatched.isEmpty());
        const auto* boots = reward::uniqueCategory(QStringLiteral("armour.boots"));
        QVERIFY(boots);
        QVERIFY(boots->ninjaCategories.contains(QStringLiteral("Socketless Boots")));

        QCOMPARE(reward::uniqueItemText(QStringLiteral("Mageblood"), QStringLiteral("Heavy Belt"), QStringLiteral("Belt")),
                 QStringLiteral("Item Class: Belts\nRarity: Unique\nMageblood\nHeavy Belt\n--------\n"));
        QVERIFY(reward::uniqueItemText(QStringLiteral("Makoto"), QStringLiteral("Cursed Blade"),
                                       QStringLiteral("[Sword|Two Hand Sword]"))
                    .startsWith(QStringLiteral("Item Class: Two Hand Swords\n")));
        QVERIFY(reward::uniqueItemText(QStringLiteral("X"), QStringLiteral("Y"), QStringLiteral("[Staff]"))
                    .startsWith(QStringLiteral("Item Class: Staves\n")));

        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        // 클릭 검색용 영문 고유 텍스트가 실제로 고유 아이템으로 파싱되는지
        struct U { const char* name; const char* base; const char* cat; const char* expect; };
        for (const U& u : {U{"Mageblood", "Utility Belt", "Belt", "accessory.belt"},
                           U{"Kalandra's Touch", "Ring", "Ring", "accessory.ring"},
                           U{"The Fallen Formation", "Lamellar Mail", "Body Armour", "armour.chest"}}) {
            const auto it = parseText(reward::uniqueItemText(QString::fromUtf8(u.name), QString::fromUtf8(u.base),
                                                             QString::fromUtf8(u.cat)),
                                      Game::Poe2);
            QVERIFY2(it, u.name);
            QCOMPARE(it->rarityId, QStringLiteral("unique"));
            QCOMPARE(it->name, QString::fromUtf8(u.name));
            QCOMPARE(it->category, QString::fromUtf8(u.expect));
        }
        // 한국어 화면 표시용 번역
        QString koType, koName;
        QVERIFY(dbs[gi(Game::Poe2)].translateItem(Lang::En, Lang::Ko, QStringLiteral("Utility Belt"),
                                                  QStringLiteral("Mageblood"), &koType, &koName));
        QVERIFY(!koName.isEmpty());
        QVERIFY(koName != QStringLiteral("Mageblood"));
    }

    void rewardOcrGemSearch()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QVERIFY(json::writeRaw(tmp.filePath(QStringLiteral("stats.json")), QByteArrayLiteral(R"json(
            {"result":[{"id":"explicit","entries":[{"id":"explicit.stat_1","text":"# to maximum Life"}]}]}
        )json")));
        QVERIFY(json::writeRaw(tmp.filePath(QStringLiteral("items.json")), QByteArrayLiteral(R"json(
            {"result":[{"id":"gem","entries":[
                {"type":"베리시움 현신"}, {"type":"베리시움 동력 공급"}, {"type":"칼구르의 잔류물"},
                {"type":"으스스한 기둥"}, {"type":"원통한 망자"}, {"type":"정제의 불길"},
                {"type":"룬벼림 칼날"}
            ]}]}
        )json")));
        GameDb gemDbs[2];
        GameDb& db = gemDbs[gi(Game::Poe2)];
        QVERIFY(db[Lang::Ko].load(tmp.path()));
        QStringList unmatched;
        const auto hits = reward::match(
            {{QStringLiteral("스킬레벨 20:베리시움 현신"), {}},
             {QStringLiteral("스킬 레벨 20: 베리시움 동력 공급"), {}},
             {QStringLiteral("스킬 레벨 20: 칼구르의 잔류물"), {}},
             {QStringLiteral("스킬 레벨 20: 으스스한 기둥"), {}},
             {QStringLiteral("스킬 레벨 20: 원통한 망자"), {}},
             {QStringLiteral("보조:정제의불길"), {}},
             {QStringLiteral("보조: 룬벼림 칼날"), {}},
             {QStringLiteral("스킬: 베리시움 현신"), {}},
             {QStringLiteral("스킬: 알 수 없는 보상"), {}}},
            db, &unmatched);
        QCOMPARE(hits.size(), 8);
        QCOMPARE(unmatched, QStringList{QStringLiteral("스킬: 알 수 없는 보상")});
        ItemParser parser(kw, gemDbs, &checked);
        for (int i = 0; i < hits.size(); ++i) {
            const RewardHit& hit = hits[i];
            QCOMPARE(hit.gem, i == 5 || i == 6 ? RewardGem::Support : RewardGem::Skill);
            QCOMPARE(hit.gemLevel, i < 5 ? 20 : 0);
            QVERIFY(hit.group.isEmpty());
            QCOMPARE(hit.score, 1.0);
            const auto item = parser.parse(reward::gemItemText(hit), Game::Poe2, {});
            QVERIFY(item && item->isGem);
            QCOMPARE(item->type, hit.name);
            if (hit.gemLevel > 0) {
                QCOMPARE(item->level, 20);
                const auto query = searchQuery(*item, defaultFilterState(*item), false);
                const auto filters = searchFilters(query, "misc_filters");
                QCOMPARE(filters.value(QStringLiteral("gem_level")).toObject().value(QStringLiteral("min")).toInt(), 20);
            }
        }
    }

    void rewardOcrReadingOrder()
    {
        // 비추이 비교자(A<C, C<B, B<A)에서 깨지던 3상자 계단 배치: 안전하게 정렬되고 모든 인덱스 보존
        const QVector<QRectF> stair{
            QRectF(100, 0, 40, 20),
            QRectF(50, 8, 40, 20),
            QRectF(10, 16, 40, 20),
        };
        const QVector<int> stairOrder = reward::readingOrder(stair);
        QCOMPARE(stairOrder, (QVector<int>{1, 0, 2}));

        // 2줄 x 3칸 섞인 상자 -> 위에서 아래, 같은 줄은 왼쪽에서 오른쪽
        const QVector<QRectF> grid{
            QRectF(200, 42, 40, 20), // row2 col3
            QRectF(100, 11, 40, 20), // row1 col2
            QRectF(10, 40, 40, 20),  // row2 col1
            QRectF(200, 9, 40, 20),  // row1 col3
            QRectF(100, 41, 40, 20), // row2 col2
            QRectF(10, 10, 40, 20),  // row1 col1
        };
        QCOMPARE(reward::readingOrder(grid), (QVector<int>{5, 1, 3, 2, 4, 0}));

        // 겹치는 대량 상자(100개): 크래시 없이 유효한 순열 반환
        QVector<QRectF> many;
        many.reserve(100);
        for (int i = 0; i < 100; ++i)
            many.push_back(QRectF((99 - i) * 7, i * 6, 40, 20));
        const QVector<int> manyOrder = reward::readingOrder(many);
        QCOMPARE(manyOrder.size(), 100);
        QSet<int> uniq(manyOrder.begin(), manyOrder.end());
        QCOMPARE(uniq.size(), 100);

        // Windows 한국어 OCR 후 영어 재시도 판정 및 결과 우열 비교
        RewardHit koHit;
        koHit.id = QStringLiteral("runic-alloy");
        koHit.lang = Lang::Ko;
        koHit.score = 1.0;
        RewardHit enHit;
        enHit.id = QStringLiteral("runic-alloy");
        enHit.lang = Lang::En;
        enHit.score = 1.0;
        RewardHit enLow = enHit;
        enLow.score = 0.78;

        // 0개 매칭 -> 영어 재시도
        QVERIFY(reward::shouldRetryEnglishOcr({{QStringLiteral("1x Runic Alloy"), {}}}, {}, {QStringLiteral("1x Runic Alloy")}));
        // 영문 1줄만 맞고 미매칭 줄 남음 -> 영어 재시도
        QVERIFY(reward::shouldRetryEnglishOcr({{QStringLiteral("1x Runic Alloy"), {}}, {QStringLiteral("1x Cadigan's Epiphany"), {}}},
                                              {enHit}, {QStringLiteral("1x Cadigan's Epiphany")}));
        // 영문 전부 확실하게 맞고 미매칭 없음 -> 재시도 불필요
        QVERIFY(!reward::shouldRetryEnglishOcr({{QStringLiteral("1x Runic Alloy"), {}}}, {enHit}, {}));
        // 영문 저신뢰 매칭 존재 -> 영어 재시도
        QVERIFY(reward::shouldRetryEnglishOcr({{QStringLiteral("1x Runlc Alloy"), {}}}, {enLow}, {}));
        // 한글 화면에서 미매칭 1줄 남음 -> 영어 재시도 안 함 (Paddle 폴백으로 직행)
        QVERIFY(!reward::shouldRetryEnglishOcr({{QStringLiteral("1x 룬 합금"), {}}, {QStringLiteral("1x 알 수 없는 보상"), {}}},
                                               {koHit}, {QStringLiteral("1x 알 수 없는 보상")}));
        // 영문 화면인데 한국어 OCR 이 1줄을 우연히 한글로 오매칭했어도 라틴 문자 비율이 압도적이면 영어 재시도
        QVERIFY(reward::shouldRetryEnglishOcr({{QStringLiteral("1x 철 룬"), {}},
                                               {QStringLiteral("1x Cadigan's Epiphany"), {}},
                                               {QStringLiteral("2x Thaumaturgic Flux (Level 18)"), {}}},
                                              {koHit}, {QStringLiteral("1x Cadigan's Epiphany")}));

        // 우열 비교: 같은 1개 매칭이라도 확실한 매칭(score=1.0)이 저신뢰 매칭(score=0.78)보다 우선
        QVERIFY(reward::isBetterOcrResult(true, {enHit}, {}, true, {enLow}, {}));
        QVERIFY(!reward::isBetterOcrResult(true, {enLow}, {}, true, {enHit}, {}));
        QVERIFY(!reward::isBetterOcrResult(true, {enHit}, {}, true, {enHit}, {})); // 동률이면 기존 결과 유지
    }

    void ocrConfigRoundTrip()
    {
        const QString path = QDir::temp().filePath(QStringLiteral("pts_cfg_ocr.txt"));
        Config c = Config::defaults();
        QCOMPARE(c.ocrEngine, QStringLiteral("auto"));
        QCOMPARE(c.ocrLang, QStringLiteral("auto"));
        QCOMPARE(c.ocrScale, 2);
        QVERIFY(!c.ocrDebugSave);
        QVERIFY(!c.ocrRegion);
        c.ocrEngine = QStringLiteral("paddle");
        c.ocrLang = QStringLiteral("en");
        c.ocrScale = 3;
        c.ocrPreprocess = 2;
        c.ocrDebugSave = true;
        c.ocrRegion = QRectF(0.02, 0.2, 0.5, 0.6);
        QVERIFY(c.save(path));
        Config r;
        QVERIFY(r.load(path));
        QCOMPARE(r.ocrEngine, QStringLiteral("paddle"));
        QCOMPARE(r.ocrLang, QStringLiteral("en"));
        QCOMPARE(r.ocrScale, 3);
        QCOMPARE(r.ocrPreprocess, 2);
        QVERIFY(r.ocrDebugSave);
        QVERIFY(r.ocrRegion);
        QCOMPARE(*r.ocrRegion, QRectF(0.02, 0.2, 0.5, 0.6));

        // 깨진 값은 기본값/없음으로
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("{\"config_version\":14,\"options\":{\"ocr_engine\":\"tesseract\",\"ocr_lang\":\"jp\",\"ocr_scale\":9,\"ocr_preprocess\":-1,"
                "\"ocr_region\":[-0.1,0.2,0.3,0.4]},\"shortcuts\":[]}");
        f.close();
        Config bad;
        QVERIFY(bad.load(path));
        QCOMPARE(bad.ocrEngine, QStringLiteral("auto"));
        QCOMPARE(bad.ocrLang, QStringLiteral("auto"));
        QCOMPARE(bad.ocrScale, 3);
        QCOMPARE(bad.ocrPreprocess, 0);
        QVERIFY(!bad.ocrRegion);
        QFile::remove(path);
    }

    void configMigration()
    {
        const QString path = QDir::temp().filePath(QStringLiteral("pts_cfg_test.txt"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("{\"options\":{\"league\":\"Scourge\",\"trade_status\":\"available\"},\"shortcuts\":["
                "{\"keycode\":0,\"modifiers\":0,\"value\":\"{Run}\"},"
                "{\"keycode\":72,\"modifiers\":2,\"value\":\"{Wiki} 위키\"},"
                "{\"keycode\":78,\"modifiers\":2,\"value\":\"{Link}https://poe.ninja/{Link}\"},"
                "{\"keycode\":113,\"modifiers\":0,\"value\":\"{Restart}\"}]}");
        f.close();
        Config c;
        QVERIFY(c.load(path));
        QVERIFY(c.migrated);
        QStringList vals;
        for (const auto& s : c.shortcuts)
            vals << s.value;
        QVERIFY(!vals.join(QLatin1Char('|')).contains(QStringLiteral("{Wiki}")));
        QVERIFY(!vals.join(QLatin1Char('|')).contains(QStringLiteral("poe.ninja")));
        QVERIFY(vals.contains(QStringLiteral("{Enter}/hideout{Enter}")));
        QVERIFY(vals.contains(QStringLiteral("{Enter}/exit{Enter}")));
        QVERIFY(vals.join(QLatin1Char('|')).contains(QStringLiteral("{Last}")));
        QVERIFY(c.autoPriceCheck); // v3: 뜨자마자 시세 조회
        QCOMPARE(c.tradeStatus, QStringLiteral("securable")); // v4: 예전 기본값 -> 즉시 구입만
        QCOMPARE(c.priceCurrency, QStringLiteral("chaos_divine"));
        QCOMPARE(c.configVersion, Config::kConfigVersion);
        for (const auto& s : c.shortcuts) {
            if (s.value == QStringLiteral("{Enter}/hideout{Enter}"))
                QCOMPARE(s.keycode, 116); // F5
        }
        QVERIFY(c.save(path));
        Config c2;
        QVERIFY(c2.load(path));
        QVERIFY(!c2.migrated);
        QFile::remove(path);
    }

    void poe1KoreanUniqueClaw()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto it = parse(QStringLiteral("poe1_ko_unique_claw.txt"), Game::Poe1);
        QVERIFY(it);
        QCOMPARE(it->name, QStringLiteral("탐하는 어둠"));
        QCOMPARE(it->type, QStringLiteral("눈 후비개"));
        const ParsedMod* blind = findMod(*it, QStringLiteral("stat_2301191210"));
        QVERIFY2(blind, "명중 시 적 실명 유발 -> 별칭으로 100% 확률 stat");
        QCOMPARE(*blind->min, 100.0);
        const ParsedMod* phys = findMod(*it, QStringLiteral("stat_1940865751"));
        QVERIFY2(phys, "무기의 물리 피해 #~# 추가는 로컬");
        QCOMPARE(*phys->min, 47.5);
        QVERIFY(findMod(*it, QStringLiteral("stat_3653779134"))); // 2줄 옵션
        for (const auto& m : it->mods)
            QVERIFY2(!m.unmatched, qPrintable(m.raw));
        QVERIFY(it->hasDps);
    }

    void poe1EnglishBlindAndUnmatched()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto it = parse(QStringLiteral("poe1_en_blind.txt"), Game::Poe1);
        QVERIFY(it);
        const ParsedMod* blind = findMod(*it, QStringLiteral("stat_2301191210"));
        QVERIFY2(blind, "Blind Enemies on Hit -> #% chance to Blind Enemies on Hit");
        QCOMPARE(*blind->min, 100.0);
        QCOMPARE(it->mods.size(), 3);
        QVERIFY(it->mods[2].unmatched);
        QVERIFY(it->mods[2].lockedOff);

        // 매칭 못 한 줄은 검색 요청에 안 들어감
        const QJsonArray stats = buildTradeQuery(*it, defaultFilterState(*it), kw, &dbs[0], RequestContext{}).query
                                     .value(QStringLiteral("query")).toObject().value(QStringLiteral("stats")).toArray();
        QCOMPARE(stats.first().toObject().value(QStringLiteral("filters")).toArray().size(), 2);
    }

    void matcherNegateAndRoll()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        QVERIFY2(dbs[0].matchers[li(Lang::En)].isLoaded(), "matchers.ndjson 필요");
        auto it = parse(QStringLiteral("poe1_en_reduced.txt"), Game::Poe1);
        QVERIFY(it);
        const ParsedMod* attr = findMod(*it, QStringLiteral("stat_3639275092"));
        QVERIFY2(attr, "reduced -> increased 의 음수 (매처 negate)");
        QCOMPARE(*attr->value, -32.0);
        QCOMPARE(attr->better, -1);
        QVERIFY(!attr->min);
        QCOMPARE(*attr->max, -32.0);
        for (const auto& m : it->mods)
            QVERIFY2(!m.unmatched, qPrintable(m.raw));

        auto adv = parse(QStringLiteral("poe1_en_advanced.txt"), Game::Poe1);
        QVERIFY(adv);
        const ParsedMod* life = findMod(*adv, QStringLiteral("stat_3299347043"));
        QVERIFY(life && life->rollPct);
        QVERIFY(qAbs(*life->rollPct - 44.4) < 0.1); // 64 in 60-69
        QCOMPARE(*life->rollLo, 60.0);
        QCOMPARE(*life->rollHi, 69.0);
    }

    void statRanges()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        ParseOptions o;
        o.statRangePct = 10;
        auto it = parse(QStringLiteral("poe1_en_rare_ring.txt"), Game::Poe1, o);
        QVERIFY(it);
        QCOMPARE(*findMod(*it, QStringLiteral("stat_3299347043"))->min, 37.0); // 41 - floor(4.1)
        QCOMPARE(*findMod(*it, QStringLiteral("stat_3372524247"))->min, 35.0); // 38 - floor(3.8)
        QCOMPARE(*findMod(*it, QStringLiteral("stat_4277795662"))->min, 14.0);

        // 고유: 롤 범위 폭 기준
        ParsedMod m;
        m.value = 55;
        m.rollLo = 40;
        m.rollHi = 60;
        m.rollPct = 75;
        applyStatRange(m, 10, true);
        QCOMPARE(*m.min, 53.0);
        // 최대 롤 고유는 정확값
        m.value = 60;
        m.rollPct = 100;
        applyStatRange(m, 10, true);
        QCOMPARE(*m.min, 60.0);
        // 낮을수록 좋은 것은 max 쪽으로
        ParsedMod r;
        r.value = 40;
        r.better = -1;
        applyStatRange(r, 10, false);
        QVERIFY(!r.min);
        QCOMPARE(*r.max, 44.0);
    }

    void presets()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto it = parse(QStringLiteral("poe1_en_advanced.txt"), Game::Poe1);
        QVERIFY(it);
        ItemFilterState st;
        const ParsedItem ex = applyPreset(*it, Preset::Exact, 10, &st);
        const ParsedMod* ms = findMod(ex, QStringLiteral("stat_2250533757"));
        QVERIFY(ms->checked);                                    // T1
        QCOMPARE(ms->current()->group, QStringLiteral("explicit")); // pseudo 아님
        QVERIFY(!findMod(ex, QStringLiteral("stat_3299347043"))->checked); // T5
        QCOMPARE(*findMod(ex, QStringLiteral("stat_3299347043"))->min, 64.0); // 정확값

        const ParsedItem base = applyPreset(*it, Preset::Base, 10, &st);
        for (const auto& m : base.mods)
            QVERIFY(!m.checked);
        QVERIFY(st.useLevel);
        QCOMPARE(*st.levelMin, 86.0);
        QCOMPARE(st.rarity, QStringLiteral("nonunique"));
    }

    void fracturedResistanceQuery()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        const auto ring = parseText(QStringLiteral(
            "아이템 종류: 반지\n아이템 희귀도: 희귀\n파멸 고리\n토파즈 반지\n--------\n아이템 레벨: 85\n--------\n"
            "{ 분열된 접미어 속성 부여 \"- 화산\" (등급: 2) — 원소, 화염, 저항 }\n"
            "화염 저항 +40(36-41)%\n--------\n분열된 아이템\n"), Game::Poe1);
        QVERIFY(ring && ring->fractured);
        for (Preset preset : {Preset::Default, Preset::Exact}) {
            ItemFilterState st;
            auto item = applyPreset(*ring, preset, 10, &st);
            item.mods[0].totalRes = true;
            const auto query = searchQuery(item, st);
            const auto fire = activeStat(query, "fractured.stat_3372524247");
            QCOMPARE(fire.value(QStringLiteral("value")).toObject().value(QStringLiteral("min")).toDouble(),
                     preset == Preset::Default ? 36.0 : 40.0);
            QVERIFY(activeStat(query, "pseudo.pseudo_total_resistance").isEmpty());
        }
    }

    void resistanceWeightsAndExactQuery()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        QString clip = fixture(QStringLiteral("poe1_ko_rare_ring.txt"));
        clip.replace(QStringLiteral("힘 +12"), QStringLiteral("모든 원소 저항 +12%"));
        auto item = parseText(clip, Game::Poe1);
        QVERIFY(item);
        for (auto& mod : item->mods)
            mod.checked = mod.resistance;
        auto query = searchQuery(*item, defaultFilterState(*item));
        const auto res = activeStat(query, "pseudo.pseudo_total_resistance").value(QStringLiteral("value")).toObject();
        QCOMPARE(res.value(QStringLiteral("min")).toDouble(), 135.0); // 15×2 + 12×3 + 38 + 31
        QVERIFY(activeStat(query, "explicit.stat_2901986750").isEmpty());

        ItemFilterState st;
        const auto exact = applyPreset(*item, Preset::Exact, 10, &st);
        query = searchQuery(exact, st);
        QVERIFY(activeStat(query, "pseudo.pseudo_total_resistance").isEmpty());
        QVERIFY(!activeStat(query, "explicit.stat_3372524247").isEmpty());
        QVERIFY(!activeStat(query, "explicit.stat_2901986750").isEmpty());
    }

    void headerBadgeFiltersQuery()
    {
        ParsedItem item;
        item.game = Game::Poe1;
        item.isGear = true;
        item.rarityId = QStringLiteral("rare");
        item.fractured = true;
        item.searing = true;
        item.tangled = true;
        auto st = defaultFilterState(item);
        const auto miscFilters = [&] {
            return searchFilters(searchQuery(item, st, false), "misc_filters");
        };
        const auto optionValue = [](const QJsonObject& filters, const QString& key) {
            return filters.value(key).toObject().value(QStringLiteral("option")).toString();
        };
        const auto enabled = QStringLiteral("true");
        const auto fracture = QStringLiteral("fractured_item");
        const auto searing = QStringLiteral("searing_item");
        const auto tangled = QStringLiteral("tangled_item");
        const auto synthesised = QStringLiteral("synthesised_item");

        QVERIFY(!st.searing && !st.tangled && !st.synthesised && !st.fractured);
        QVERIFY(!st.fractured && !st.notFractured);
        auto misc = miscFilters();
        QVERIFY(!misc.contains(searing) && !misc.contains(tangled) && !misc.contains(synthesised) && !misc.contains(fracture));

        st.searing = true;
        QCOMPARE(optionValue(miscFilters(), searing), enabled);
        st.searing = false;
        st.tangled = true;
        QCOMPARE(optionValue(miscFilters(), tangled), enabled);
        st.tangled = false;
        st.synthesised = true;
        QCOMPARE(optionValue(miscFilters(), synthesised), enabled);
        st.synthesised = false;
        QVERIFY(!misc.contains(fracture));

        st.fractured = true;
        for (const auto game : {Game::Poe1, Game::Poe2}) {
            item.game = game;
            QCOMPARE(optionValue(miscFilters(), fracture), enabled);
        }

        item.game = Game::Poe1;
        applyPreset(item, Preset::Base, 10, &st);
        QVERIFY(!st.searing && !st.tangled && !st.synthesised);
        QVERIFY(!st.fractured && !st.notFractured);

        item.fractured = false;
        item.searing = false;
        item.tangled = false;
        item.synthesised = true;
        st = defaultFilterState(item);
        QVERIFY(!st.synthesised);
        QVERIFY(!miscFilters().contains(synthesised));
        st.synthesised = true;
        QCOMPARE(optionValue(miscFilters(), synthesised), enabled);
        st.synthesised = false;
        QVERIFY(!miscFilters().contains(synthesised));

        item.synthesised = false;
        st = defaultFilterState(item);
        QVERIFY(st.notFractured);
        QCOMPARE(optionValue(miscFilters(), fracture), QStringLiteral("false"));
        st.fractured = true;
        QCOMPARE(optionValue(miscFilters(), fracture), enabled);
    }

    void specialItemQuery()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        const auto glove = parseText(QStringLiteral(
            "아이템 종류: 장갑\n아이템 희귀도: 희귀\n맹공 발\n레비아탄 건틀릿\n--------\n아이템 레벨: 85\n--------\n"
            "작열의 총주교 아이템\n--------\n세계 포식자 아이템\n"), Game::Poe1);
        QVERIFY(glove && glove->searing && glove->tangled);
        auto st = defaultFilterState(*glove);
        for (bool useDb : {true, false}) {
            const auto misc = searchFilters(searchQuery(*glove, st, useDb), "misc_filters");
            QVERIFY(!misc.contains(QStringLiteral("searing_item")) && !misc.contains(QStringLiteral("tangled_item")));
        }
        st.searing = true;
        QVERIFY(searchFilters(searchQuery(*glove, st), "misc_filters").contains(QStringLiteral("searing_item")));
        st.searing = false;
        st.tangled = true;
        QVERIFY(searchFilters(searchQuery(*glove, st), "misc_filters").contains(QStringLiteral("tangled_item")));
        st.searing = st.tangled = false;
        const auto misc = searchFilters(searchQuery(*glove, st), "misc_filters");
        QVERIFY(!misc.contains(QStringLiteral("searing_item")) && !misc.contains(QStringLiteral("tangled_item")));

        const auto influenced = parseText(QStringLiteral(
            "아이템 종류: 반지\n아이템 희귀도: 희귀\n파멸 고리\n토파즈 반지\n--------\n아이템 레벨: 85\n--------\n"
            "쉐이퍼 아이템\n"), Game::Poe1);
        QVERIFY(influenced);
        QVERIFY(!activeStat(searchQuery(*influenced, defaultFilterState(*influenced)), "pseudo.pseudo_has_shaper_influence").isEmpty());
        const auto synthesised = parseText(QStringLiteral(
            "아이템 종류: 반지\n아이템 희귀도: 희귀\n파멸 고리\n결합된 토파즈 반지\n--------\n아이템 레벨: 85\n--------\n"
            "결합된 아이템\n"), Game::Poe1);
        QVERIFY(synthesised);
        const auto synthQuery = searchQuery(*synthesised, defaultFilterState(*synthesised));
        QCOMPARE(synthQuery.value(QStringLiteral("type")).toString(), QStringLiteral("토파즈 반지"));
        QVERIFY(!searchFilters(synthQuery, "misc_filters").contains(QStringLiteral("synthesised_item")));
        auto synthState = defaultFilterState(*synthesised);
        synthState.synthesised = true;
        QVERIFY(searchFilters(searchQuery(*synthesised, synthState), "misc_filters").contains(QStringLiteral("synthesised_item")));

        const auto flask = parseText(QStringLiteral(
            "아이템 종류: 특수 플라스크\n아이템 희귀도: 일반\n황금 플라스크\n--------\n아이템 레벨: 85\n"), Game::Poe1);
        QVERIFY(flask && flask->isFlask);
        const auto type = searchFilters(searchQuery(*flask, defaultFilterState(*flask)), "type_filters");
        QCOMPARE(type.value(QStringLiteral("rarity")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("nonunique"));
    }

    void exactRetainsStructuralStats()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        const auto axe = parse(QStringLiteral("poe1_en_magic_axe_fractured.txt"), Game::Poe1);
        QVERIFY(axe);
        ItemFilterState st;
        auto exact = applyPreset(*axe, Preset::Exact, 10, &st);
        auto query = searchQuery(exact, st);
        QVERIFY(!activeStat(query, "fractured.stat_1509134228").isEmpty());
        QVERIFY(!activeStat(query, "fractured.stat_691932474").isEmpty());

        const auto cluster = parse(QStringLiteral("poe1_en_cluster.txt"), Game::Poe1);
        QVERIFY(cluster);
        exact = applyPreset(*cluster, Preset::Exact, 10, &st);
        query = searchQuery(exact, st);
        const auto passives = activeStat(query, "enchant.stat_3086156145").value(QStringLiteral("value")).toObject();
        QCOMPARE(passives.value(QStringLiteral("max")).toDouble(), 8.0);
        QVERIFY(!activeStat(query, "enchant.stat_3948993189|13").isEmpty());
        QVERIFY(activeStat(query, "enchant.stat_4079888060").isEmpty());
    }

    void groupedNumbersAndQuality()
    {
        double value = 0;
        QVERIFY(text::firstNumber(QStringLiteral("1,043 (augmented)"), &value));
        QCOMPARE(value, 1043.0);
        QCOMPARE(text::damageRangeSum(QStringLiteral("414-1,043 (augmented), 1,202-1,555")), 4214.0);
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        const auto crossbow = parseText(QStringLiteral(
            "Item Class: Crossbows\nRarity: Rare\nDoom Bolt\nSiege Crossbow\n--------\n"
            "Quality: +29% (augmented)\nPhysical Damage: 414-1,043 (augmented)\nAttacks per Second: 2.07 (augmented)\n"
            "--------\nItem Level: 82\n--------\n25% increased Attack Speed (fractured)\n--------\nFractured Item\n"), Game::Poe2);
        QVERIFY(crossbow && crossbow->hasDps);
        ItemFilterState st;
        auto item = applyPreset(*crossbow, Preset::Default, 10, &st);
        auto props = searchFilters(searchQuery(item, st), "equipment_filters");
        QCOMPARE(props.value(QStringLiteral("pdps")).toObject().value(QStringLiteral("min")).toDouble(), 1351.0);

        const auto axe = parse(QStringLiteral("poe1_en_magic_axe_fractured.txt"), Game::Poe1);
        QVERIFY(axe && axe->hasDps);
        props = searchFilters(searchQuery(*axe, defaultFilterState(*axe)), "weapon_filters");
        QCOMPARE(props.value(QStringLiteral("pdps")).toObject().value(QStringLiteral("min")).toDouble(), 291.0);

        const QString clip = QStringLiteral(
            "아이템 종류: 장갑\n아이템 희귀도: 희귀\n맹공 발\n레비아탄 건틀릿\n--------\n방어도: 600 (augmented)\n"
            "--------\n아이템 레벨: 85\n--------\n방어도 100% 증가\n");
        const auto glove = parseText(clip, Game::Poe1);
        QVERIFY(glove);
        item = applyPreset(*glove, Preset::Default, 10, &st);
        for (PropFilterState& p : st.props) {
            QVERIFY(!p.use); // 방어 속성은 기본으로 안 켬
            if (p.key == QStringLiteral("ar"))
                p.use = true;
        }
        props = searchFilters(searchQuery(item, st), "armour_filters");
        QCOMPARE(props.value(QStringLiteral("ar")).toObject().value(QStringLiteral("min")).toDouble(), 648.0);
        const auto nonDefence = parseText(clip + QStringLiteral("--------\n퀄리티가 방어력을 증가시키지 않음 (enchant)\n"), Game::Poe1);
        QVERIFY(nonDefence);
        QCOMPARE(nonDefence->props.first().value, 600.0);

        QString armourClip = fixture(QStringLiteral("poe2_en_rare_armour.txt"));
        armourClip.replace(QStringLiteral("Quality: +20"), QStringLiteral("Quality: +10"));
        armourClip.replace(QStringLiteral("812"), QStringLiteral("1,043"));
        const auto corrupted = parseText(armourClip, Game::Poe2);
        QVERIFY(corrupted);
        st = defaultFilterState(*corrupted);
        for (PropFilterState& p : st.props)
            p.use = p.use || p.key == QStringLiteral("ar");
        props = searchFilters(searchQuery(*corrupted, st), "equipment_filters");
        QCOMPARE(props.value(QStringLiteral("ar")).toObject().value(QStringLiteral("min")).toDouble(), 1043.0);
    }

    void poe2GemHeadersAndSockets()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        const QString clip = QStringLiteral(
            "아이템 종류: 스킬 젬\n아이템 희귀도: 젬\n화염구\n--------\n주문, 투사체, 화염\n레벨: 19\n--------\n"
            "요구 사항: 레벨 86, 205 지능\n--------\n홈: G G G G G\n--------\n타락\n");
        const auto gem = parseText(clip, Game::Poe2);
        QVERIFY(gem && gem->checkSockets && gem->sockets == 5);
        for (bool useDb : {true, false}) {
            const auto query = searchQuery(*gem, defaultFilterState(*gem), useDb);
            const auto misc = searchFilters(query, "misc_filters");
            QCOMPARE(misc.value(QStringLiteral("gem_sockets")).toObject().value(QStringLiteral("min")).toDouble(), 5.0);
            QVERIFY(!searchFilters(query, "equipment_filters").contains(QStringLiteral("rune_sockets")));
        }
        QString twoSockets = clip;
        twoSockets.replace(QStringLiteral("G G G G G"), QStringLiteral("G G"));
        const auto two = parseText(twoSockets, Game::Poe2);
        QVERIFY(two && two->sockets == 2 && !two->checkSockets);

        const QString metaClip = fixture(QStringLiteral("poe2_en_meta_gem.txt"));
        ItemParser parser(kw, dbs, &checked);
        QVERIFY(parser.looksLikeItem(metaClip));
        QCOMPARE(parser.guessGame(metaClip, Game::Poe1), Game::Poe2);
        const auto meta = parseText(metaClip, Game::Poe2);
        QVERIFY(meta && meta->isGem);
        QCOMPARE(meta->category, QStringLiteral("gem.metagem"));
        const auto query = searchQuery(*meta, defaultFilterState(*meta));
        QCOMPARE(query.value(QStringLiteral("type")).toString(), QStringLiteral("Mirage Archer"));
        QCOMPARE(searchFilters(query, "misc_filters").value(QStringLiteral("gem_sockets")).toObject()
                     .value(QStringLiteral("min")).toDouble(), 4.0);
    }

    void poe2DesecratedAdvancedQuery()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        const QString clip = QStringLiteral(
            "Item Class: Amulets\nRarity: Rare\nBrood Locket\nGold Amulet\n--------\nItem Level: 81\n--------\n"
            "{ Desecrated Suffix Modifier \"of Amanamu\" (Tier: 1) — Elemental, Fire, Chaos, Resistance }\n"
            "+17(13-17)% to Fire and Chaos Resistances\n");
        for (const QString& flag : {QString(), QStringLiteral("Corrupted"), QStringLiteral("Sanctified")}) {
            auto item = parseText(flag.isEmpty() ? clip : clip + QStringLiteral("--------\n") + flag, Game::Poe2);
            QVERIFY(item && item->mods.size() == 1);
            QCOMPARE(item->mods[0].modType, QStringLiteral("desecrated"));
            const char* expected = flag.isEmpty() ? "explicit.stat_378817135" : "desecrated.stat_378817135";
            QCOMPARE(item->mods[0].current()->id, QLatin1String(expected));
            item->mods[0].checked = true;
            const auto baseQuery = searchQuery(*item, defaultFilterState(*item));
            QVERIFY(!activeStat(baseQuery, expected).isEmpty());
            QVERIFY(activeStat(baseQuery, "pseudo.pseudo_total_resistance").isEmpty());
            ItemFilterState st;
            const auto exact = applyPreset(*item, Preset::Exact, 0, &st);
            const auto stat = activeStat(searchQuery(exact, st), expected);
            QCOMPARE(stat.value(QStringLiteral("value")).toObject().value(QStringLiteral("min")).toDouble(), 17.0);
        }
    }

    void poe1ExceptionUniques()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto option = [](const ParsedMod* m) { return m && m->current() ? m->current()->option.toInt() : -1; };

        // 고정 수치지만 어떤 옵션이 붙는지 랜덤 -> 고정 롤도 전부 켬
        auto split = parse(QStringLiteral("poe1_ko_unique_split_personality.txt"), Game::Poe1);
        QVERIFY(split && split->mods.size() == 3);
        for (const ParsedMod& m : split->mods)
            QVERIFY2(m.checked, qPrintable(m.text));
        QVERIFY(split->twiceCorrupted);

        // 다른 고유는 그대로: 범위 없는 고정 롤은 끔 (선도자의 상징은 베이스로 변종이 갈림)
        auto emblem = parse(QStringLiteral("poe1_ko_unique_precursors_emblem.txt"), Game::Poe1);
        QVERIFY(emblem);
        const ParsedMod* life = findMod(*emblem, QStringLiteral("stat_983749596"));
        QVERIFY(life && !life->checked);

        // 변종을 정하는 숫자 없는 줄은 켜짐
        auto sublime = parse(QStringLiteral("poe1_ko_unique_sublime_vision.txt"), Game::Poe1);
        QVERIFY(sublime);
        const ParsedMod* onlyAnger = findMod(*sublime, QStringLiteral("stat_2185337019"));
        QVERIFY(onlyAnger && onlyAnger->checked);

        // 시간이 잊은 주얼: 지도자 + 시드 정확 일치
        auto hubris = parse(QStringLiteral("poe1_ko_unique_elegant_hubris.txt"), Game::Poe1);
        QVERIFY(hubris);
        const ParsedMod* seed = findMod(*hubris, QStringLiteral("pseudo_timeless_jewel_caspiro"));
        QVERIFY(seed && seed->checked && seed->min && seed->max);
        QCOMPARE(*seed->min, 91060.0);
        QCOMPARE(*seed->max, 91060.0);

        // 선택지형(option) stat
        auto escape = parse(QStringLiteral("poe1_ko_unique_impossible_escape.txt"), Game::Poe1);
        QVERIFY(escape);
        QCOMPARE(option(findMod(*escape, QStringLiteral("stat_2422708892"))), 63425); // 맹신자의 서약
        auto flame = parse(QStringLiteral("poe1_ko_unique_forbidden_flame.txt"), Game::Poe1);
        QVERIFY(flame);
        QCOMPARE(option(findMod(*flame, QStringLiteral("stat_1190333629"))), 8656); // 워든
        auto thread = parse(QStringLiteral("poe1_ko_unique_thread_of_hope.txt"), Game::Poe1);
        QVERIFY(thread);
        QCOMPARE(option(findMod(*thread, QStringLiteral("stat_3642528642"))), 5); // 거대한 반경
        auto anointed = parse(QStringLiteral("poe1_ko_unique_marylenes_fallacy_anointed.txt"), Game::Poe1);
        QVERIFY(anointed);
        QCOMPARE(option(findMod(*anointed, QStringLiteral("stat_2954116742"))), 6799); // 신비한 매력

        auto orb = parse(QStringLiteral("poe1_ko_currency_foreseeing_orb.txt"), Game::Poe1);
        QVERIFY(orb && orb->isCurrency);
    }

    void poe2UnrevealedDesecratedAndQ20()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        // 아직 드러나지 않은 훼손 접미어 -> 거래소 유사 옵션 "드러나지 않은 접미어 속성" 1개 이상
        auto mace = parse(QStringLiteral("poe2_ko_rare_mace_desecrated_unrevealed.txt"), Game::Poe2);
        QVERIFY(mace && mace->corrupted);
        const ParsedMod* unrevealed = findMod(*mace, QStringLiteral("pseudo_number_of_unrevealed_suffix_mods"));
        QVERIFY(unrevealed && !unrevealed->unmatched && unrevealed->min);
        QCOMPARE(*unrevealed->min, 1.0);
        QVERIFY(mace->unmatched.isEmpty());
        // PoE2 타락 장비는 현재 퀄리티 값 그대로 -> "(퀄 20)" 표시 안 함
        QVERIFY(!mace->q20Physical);
        QVERIFY(!mace->q20Defences);

        auto bow = parse(QStringLiteral("poe2_ko_rare_bow_runes.txt"), Game::Poe2);
        QVERIFY(bow && bow->quality == 20);
        QVERIFY(!bow->q20Physical);
        bool rune = false;
        for (const ParsedMod& m : bow->mods)
            rune = rune || (m.modType == QStringLiteral("rune") && m.statKey == QStringLiteral("stat_1509134228"));
        QVERIFY(rune);

        // PoE1 은 퀄리티 20 미만이면 20 기준으로 환산
        auto wand = parse(QStringLiteral("poe1_ko_rare_wand_crucible.txt"), Game::Poe1);
        QVERIFY(wand && wand->quality < 20);
        QVERIFY(wand->q20Physical);
    }

    void poe2NegatedIncreasedStat()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        // "발견하는 아이템 희귀도 15(25--25)% 감소": 범위가 양수->음수로 뒤집힌 고유 옵션 -> increased 스탯 음수값
        auto ring = parse(QStringLiteral("poe2_ko_unique_bentos_gamble.txt"), Game::Poe2);
        QVERIFY(ring);
        const ParsedMod* rarity = nullptr;
        for (const ParsedMod& m : ring->mods) {
            if (m.statKey == QStringLiteral("stat_3917489142") && m.modType != QStringLiteral("implicit"))
                rarity = &m;
        }
        QVERIFY(rarity && !rarity->unmatched);
        QVERIFY(rarity->value);
        QCOMPARE(*rarity->value, -15.0);
    }

    void poe2FromNothingKeystoneQuery()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QVERIFY(json::writeRaw(tmp.filePath(QStringLiteral("stats.json")), QByteArrayLiteral(R"json(
            {"result":[{"id":"explicit","entries":[
                {"id":"explicit.stat_2422708892|61942","text":"반경 야생의 군주 내 패시브 스킬이 트리와 연결되지 않아도 할당 가능"},
                {"id":"explicit.stat_2422708892|32349","text":"반경 거인의 피 내 패시브 스킬이 트리와 연결되지 않아도 할당 가능"}
            ]}]}
        )json")));
        GameDb data[2];
        QVERIFY(data[gi(Game::Poe2)][Lang::Ko].load(tmp.path()));
        ItemParser parser(kw, data, &checked);
        const auto item = parser.parse(QStringLiteral(
            "아이템 종류: 주얼\n아이템 희귀도: 고유\n허무의 산물\n다이아몬드\n--------\n"
            "중복 사용 제한: 1\n적용 반경: 작게\n--------\n아이템 레벨: 81\n--------\n"
            "{ 고유 속성 부여 }\n"
            "반경 야생의 군주() 내 패시브 스킬이 트리와 연결되지 않아도 할당 가능 — 변경이 불가능한 값\n"
            "--------\n타락\n"), Game::Poe2, {});
        QVERIFY(item && item->corrupted);
        QCOMPARE(item->mods.size(), 1);
        QVERIFY(item->mods[0].checked && item->mods[0].optionStat);
        const auto query = searchQuery(*item, defaultFilterState(*item), false);
        // 번호를 value.option 으로 나눠 보내면 거래소가 0건을 돌려주므로 id 에 붙어 있어야 함
        const auto stat = activeStat(query, "explicit.stat_2422708892|61942");
        QVERIFY(!stat.isEmpty() && !stat.contains(QStringLiteral("value")));
    }

    void poe2PragmatismCharmSlotQuery()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QVERIFY(json::writeRaw(tmp.filePath(QStringLiteral("stats.json")), QByteArrayLiteral(R"json(
            {"result":[{"id":"explicit","entries":[
                {"id":"explicit.stat_2582079000","text":"호신부 슬롯 #개"},
                {"id":"explicit.stat_1416292992","text":"호신부 슬롯 #개 보유"},
                {"id":"explicit.stat_554899692","text":"호신부 슬롯 #개(일반)"}
            ]}]}
        )json")));
        GameDb data[2];
        QVERIFY(data[gi(Game::Poe2)][Lang::Ko].load(tmp.path()));
        ItemParser parser(kw, data, &checked);
        auto item = parser.parse(QStringLiteral(
            "아이템 종류: 갑옷\n아이템 희귀도: 고유\n실용주의\n마지 판금 갑옷\n--------\n"
            "아이템 레벨: 80\n--------\n"
            "{ 고유 속성 부여 — 호신부 }\n호신부 슬롯 +2(1-3)개\n"),
            Game::Poe2, {});
        QVERIFY(item && item->mods.size() == 1);
        QVERIFY(item->mods[0].checked);

        const char* global = "explicit.stat_554899692";
        const char* local = "explicit.stat_2582079000";
        const auto query = searchQuery(*item, defaultFilterState(*item), false);
        QCOMPARE(activeStat(query, global).value(QStringLiteral("value")).toObject()
                     .value(QStringLiteral("min")).toDouble(), 2.0);
        QVERIFY(activeStat(query, local).isEmpty());

        item->lang = Lang::En;
        item->name = QStringLiteral("Pragmatism");
        item->type = QStringLiteral("Maji Platemail");
        // 영어 거래소에 같은 문구로 등록된 두 explicit ID
        auto& slot = item->mods[0].cands[0];
        slot.anyIds = {QString::fromLatin1(local), QStringLiteral("explicit.stat_1416292992")};
        const auto english = searchQuery(*item, defaultFilterState(*item), false);
        QVERIFY(!activeStat(english, global).isEmpty());
        QVERIFY(activeStat(english, local).isEmpty());

        item->type = QStringLiteral("Explorer Armour");
        const auto legacy = searchQuery(*item, defaultFilterState(*item), false);
        QVERIFY(!activeStat(legacy, local).isEmpty());
        QVERIFY(activeStat(legacy, global).isEmpty());
    }

    void poe2UnusableWarningHeader()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        // 요구 사항 미달 경고가 희귀도 아래 한 섹션을 차지해도 이름/베이스는 다음 섹션에서 읽음
        auto sword = parse(QStringLiteral("poe2_ko_unique_unusable_benevolence.txt"), Game::Poe2);
        QVERIFY(sword);
        QCOMPARE(sword->rarityId, QStringLiteral("unique"));
        QCOMPARE(sword->name, QStringLiteral("자애"));
        QCOMPARE(sword->type, QStringLiteral("지휘관 검"));
        QCOMPARE(sword->category, QStringLiteral("weapon.onesword"));
        QCOMPARE(sword->itemLevel, 79);
        bool chaos = false;
        for (const ParsedMod& m : sword->mods)
            chaos = chaos || (m.statKey == QStringLiteral("stat_2223678961") && !m.unmatched);
        QVERIFY(chaos);

        // 영어도 같음 (경고 줄 다음 구분선이 없는 형식도 그대로)
        const auto en = parseText(QStringLiteral("Item Class: Rings\nRarity: Unique\nYou cannot use this item. Its stats will be ignored\n"
                                                 "--------\nKalandra's Touch\nRing\n--------\nItem Level: 80\n--------\n"),
                                  Game::Poe2);
        QVERIFY(en);
        QCOMPARE(en->name, QStringLiteral("Kalandra's Touch"));
        QCOMPARE(en->type, QStringLiteral("Ring"));
    }

    void estimate()
    {
        Rates r;
        r.base = QStringLiteral("chaos");
        r.toBase.insert(QStringLiteral("divine"), 200);
        QVector<Listing> v;
        for (double a : {150.0, 160.0, 170.0, 180.0})
            v.push_back([&] { Listing l; l.amount = a; l.currency = QStringLiteral("chaos"); return l; }());
        for (double a : {1.0, 1.0, 1.0, 1.1, 1.2, 2.0})
            v.push_back([&] { Listing l; l.amount = a; l.currency = QStringLiteral("divine"); return l; }());
        Listing unknown;
        unknown.amount = 3;
        unknown.currency = QStringLiteral("mirror-shard");
        v.push_back(unknown);
        const Estimate e = estimatePrice(v, r);
        QVERIFY(e.ok);
        QCOMPARE(e.used, 10);
        QCOMPARE(e.value, 200.0);

        // 덤핑 매물 제외: 1,1,2 카오스는 무시하고 10 근처
        QVector<Listing> dump;
        for (double a : {1.0, 1.0, 2.0, 5.0, 8.0, 10.0, 10.0, 10.0, 10.0, 10.0, 10.0, 10.0, 10.0, 11.0}) {
            Listing l;
            l.amount = a;
            l.currency = QStringLiteral("chaos");
            dump.push_back(l);
        }
        const Estimate d = estimatePrice(dump, r);
        QCOMPARE(d.value, 10.0);
        QVERIFY(d.lo >= 5.0);
        QCOMPARE(formatValue(e.value, r), QStringLiteral("1 디바인"));
        QCOMPARE(formatValue(150, r), QStringLiteral("150 카오스"));
        QVERIFY(formatEstimate(e, r, 54).startsWith(QStringLiteral("≈ 1 디바인")));
        // 실측 형태: 순서 뒤섞임 + 미끼 매물(1 카오스에 1 디바인)
        QVector<Listing> offers;
        for (double pay : {214.0, 170.0, 1.0, 190.0, 165.0, 170.0, 208.0, 170.0, 188.0, 170.0}) {
            Listing o;
            o.payAmount = pay;
            o.getAmount = 1;
            offers.push_back(o);
        }
        QCOMPARE(medianRatio(offers), 170.0); // 165,170,170,170,170

    }

    void estimateSparseAndSplitMarkets()
    {
        Rates rates;
        rates.base = QStringLiteral("chaos");
        auto offer = [](double price, const QString& seller) {
            Listing l;
            l.amount = l.payAmount = price;
            l.getAmount = 1;
            l.account = seller;
            l.currency = QStringLiteral("chaos");
            return l;
        };
        QVector<Listing> sparse{offer(10, QStringLiteral("A")), offer(100, QStringLiteral("B"))};
        const Estimate few = estimatePrice(sparse, rates);
        QCOMPARE(few.used, 2);
        QCOMPARE(few.value, 55.0);
        QCOMPARE(few.lo, 10.0);
        QCOMPARE(few.hi, 100.0);
        QCOMPARE(few.confidence, QStringLiteral("낮음"));
        QCOMPARE(medianRatio(sparse), 55.0);

        QVector<Listing> split{offer(1, QStringLiteral("one-off"))};
        for (int i = 0; i < 9; ++i)
            split.push_back(offer(i < 4 ? 10 : 100, QString::number(i)));
        const Estimate twoBands = estimatePrice(split, rates);
        QCOMPARE(twoBands.used, 9);
        QCOMPARE(twoBands.lo, 10.0);
        QCOMPARE(twoBands.hi, 100.0);
        QCOMPARE(twoBands.confidence, QStringLiteral("낮음"));
        QCOMPARE(medianRatio(split), 10.0);

        QVector<Listing> spam;
        for (int i = 0; i < 5; ++i)
            spam.push_back(offer(90, QStringLiteral("spammer")));
        for (int i = 0; i < 4; ++i)
            spam.push_back(offer(200, QString::number(i)));
        QCOMPARE(medianRatio(spam), 200.0);
    }

    void estimateMissingRatesAndRounding()
    {
        Rates rates;
        rates.base = QStringLiteral("chaos");
        auto listing = [](double amount, const QString& currency) {
            Listing l;
            l.amount = amount;
            l.currency = currency;
            return l;
        };
        const QVector<Listing> mixed{listing(2, QStringLiteral("divine")), listing(10000, QStringLiteral("chaos")),
                                     listing(1, QStringLiteral("divine"))};
        QVERIFY(!estimatePrice(mixed, rates).ok);
        QCOMPARE(PriceSummary::summarize(mixed, shortCurrencyName), QStringLiteral("1~2 디바인 · 10000 카오스"));
        rates.toBase.insert(QStringLiteral("divine"), 200);
        QVERIFY(estimatePrice(mixed, rates).ok);

        Estimate e;
        e.ok = true;
        e.value = 2010;
        e.lo = 2005;
        e.hi = 2015;
        const QString shown = formatEstimate(e, rates, 100);
        QVERIFY2(shown.startsWith(QStringLiteral("≈ 10.1 디바인  (10~10.1")), qPrintable(shown));
    }

    void poe2RareArmour()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        ItemParser p(kw, dbs, &checked);
        const QString txt = fixture(QStringLiteral("poe2_en_rare_armour.txt"));
        QCOMPARE(p.guessGame(txt, Game::Poe1), Game::Poe2);
        auto it = parse(QStringLiteral("poe2_en_rare_armour.txt"), Game::Poe2);
        QVERIFY(it);
        QCOMPARE(it->category, QStringLiteral("armour.chest"));
        QCOMPARE(it->type, QStringLiteral("Conqueror Plate"));
        QCOMPARE(it->sockets, 2);
        QCOMPARE(it->links, -1);
        QVERIFY(it->corrupted);
        QCOMPARE(it->mods.size(), 4);
        QCOMPARE(it->mods[0].modType, QStringLiteral("rune"));
        bool hasRune = false;
        for (const auto& c : it->mods[0].cands)
            hasRune = hasRune || (c.group == QStringLiteral("rune") && c.id == QStringLiteral("rune.stat_4220027924"));
        QVERIFY(hasRune);
        // pseudo 우선 옵션 끄면 rune 그룹이 선택돼야 함
        ParseOptions noPseudo;
        noPseudo.autoSelectPseudo = false;
        auto it2 = parse(QStringLiteral("poe2_en_rare_armour.txt"), Game::Poe2, noPseudo);
        QVERIFY(it2);
        QCOMPARE(it2->mods[0].current()->group, QStringLiteral("rune"));
        const ParsedMod* armour = nullptr;
        for (const auto& m : it->mods) {
            if (m.modType.isEmpty() && m.statKey == QStringLiteral("stat_1062208444"))
                armour = &m;
        }
        QVERIFY2(armour, "갑옷의 #% increased Armour 는 로컬(stat_1062208444)");

        ItemFilterState st;
        st.useQuality = true;
        st.qualityMin = 20;
        st.useSockets = true;
        st.socketsMin = 2;
        const QJsonObject q = searchQuery(*it, st);
        const QJsonObject f = q.value(QStringLiteral("filters")).toObject();
        QVERIFY(f.contains(QStringLiteral("type_filters")));
        QVERIFY(f.value(QStringLiteral("equipment_filters")).toObject().value(QStringLiteral("filters")).toObject().contains(QStringLiteral("rune_sockets")));
    }

    void poe2RareDefaultPseudoChecks()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA 없음");
        auto checkedOf = [](const ParsedItem& it, const char* key) {
            QVector<bool> out;
            for (const ParsedMod& m : it.mods) {
                if (m.statKey == QLatin1String(key))
                    out << m.checked;
            }
            return out;
        };
        auto minOf = [](const QJsonObject& q, const char* id) {
            return activeStat(q, id).value(QStringLiteral("value")).toObject().value(QStringLiteral("min")).toDouble();
        };

        // 실제 갑옷: 룬 냉기 저항 + 화염 저항 -> 저항 합계, 생명력 켬, 방어도 % 는 그대로 꺼짐
        auto armour = parse(QStringLiteral("poe2_en_rare_armour.txt"), Game::Poe2);
        QVERIFY(armour);
        QCOMPARE(checkedOf(*armour, "stat_3299347043"), QVector<bool>{true});
        QCOMPARE(checkedOf(*armour, "stat_1062208444"), QVector<bool>{false});
        QJsonObject q = searchQuery(*armour, defaultFilterState(*armour));
        QCOMPARE(minOf(q, "pseudo.pseudo_total_resistance"), 47.0); // 12 + 35
        QCOMPARE(minOf(q, "pseudo.pseudo_total_life"), 85.0);

        // 생명력 본 옵션 + 룬 -> pseudo 한 줄로 합침, 룬 하나뿐인 카오스 저항은 뺌, 이동 속도는 본 옵션이 있으면 암시까지 합침
        const QString boots = QStringLiteral(
            "Item Class: Boots\nRarity: Rare\nTest Stride\nLaced Boots\n--------\nEvasion Rating: 100\n--------\n"
            "Item Level: 80\n--------\n10% increased Movement Speed (implicit)\n--------\n"
            "+20 to maximum Life (rune)\n+7% to Chaos Resistance (rune)\n--------\n"
            "+60 to maximum Life\n+30% to Cold Resistance\n20% increased Movement Speed\n");
        auto b = parseText(boots, Game::Poe2);
        QVERIFY(b);
        QCOMPARE(checkedOf(*b, "stat_3299347043"), (QVector<bool>{true, true}));
        QCOMPARE(checkedOf(*b, "stat_2923486259"), QVector<bool>{false});
        QCOMPARE(checkedOf(*b, "stat_2250533757"), (QVector<bool>{true, true}));
        q = searchQuery(*b, defaultFilterState(*b));
        QCOMPARE(minOf(q, "pseudo.pseudo_total_life"), 80.0);
        QCOMPARE(minOf(q, "pseudo.pseudo_total_resistance"), 30.0);
        QCOMPARE(minOf(q, "pseudo.pseudo_increased_movement_speed"), 30.0);
        int lifeFilters = 0;
        for (const auto& g : q.value(QStringLiteral("stats")).toArray()) {
            for (const auto& f : g.toObject().value(QStringLiteral("filters")).toArray())
                lifeFilters += f.toObject().value(QStringLiteral("id")).toString() == QStringLiteral("pseudo.pseudo_total_life");
        }
        QCOMPARE(lifeFilters, 1);

        // 이동 속도가 암시에만 있으면 꺼짐, 본 옵션 카오스 저항이 같이 있으면 룬 카오스 저항도 켬
        QString implicitOnly = boots;
        implicitOnly.replace(QStringLiteral("20% increased Movement Speed\n"), QStringLiteral("+11% to Chaos Resistance\n"));
        b = parseText(implicitOnly, Game::Poe2);
        QVERIFY(b);
        QCOMPARE(checkedOf(*b, "stat_2250533757"), QVector<bool>{false});
        QCOMPARE(checkedOf(*b, "stat_2923486259"), (QVector<bool>{true, true}));
        q = searchQuery(*b, defaultFilterState(*b));
        QCOMPARE(minOf(q, "pseudo.pseudo_total_resistance"), 48.0); // 30 + 7 + 11
        QVERIFY(activeStat(q, "pseudo.pseudo_increased_movement_speed").isEmpty());

        // 저항 합계 설정을 끄면 개별 저항은 켜지 않음
        ParseOptions noTotal;
        noTotal.autoCheckTotalRes = false;
        auto armour2 = parse(QStringLiteral("poe2_en_rare_armour.txt"), Game::Poe2, noTotal);
        QVERIFY(armour2);
        QCOMPARE(checkedOf(*armour2, "stat_3372524247"), QVector<bool>{false});
        QCOMPARE(checkedOf(*armour2, "stat_3299347043"), QVector<bool>{true});

        // 문구가 같은 stat 여럿(정신력/모든 능력치)은 하나만 고르지 않고 count 그룹 하나로 (아무거나 하나씩)
        const QString amulet = QStringLiteral(
            "Item Class: Amulets\nRarity: Rare\nTest Charm\nLapis Amulet\n--------\nItem Level: 80\n--------\n"
            "+30 to Spirit\n+20 to all Attributes\n");
        auto amu = parseText(amulet, Game::Poe2);
        QVERIFY(amu);
        QCOMPARE(amu->mods.size(), 2);
        QCOMPARE(amu->mods[0].current()->anyIds,
                 (QStringList{QStringLiteral("explicit.stat_3981240776"), QStringLiteral("explicit.stat_2704225257")}));
        q = searchQuery(*amu, defaultFilterState(*amu));
        QCOMPARE(q.value(QStringLiteral("stats")).toArray().size(), 1); // 체크 안 하면 count 그룹 없음
        for (ParsedMod& m : amu->mods)
            m.checked = true;
        q = searchQuery(*amu, defaultFilterState(*amu));
        const QJsonArray groups = q.value(QStringLiteral("stats")).toArray();
        QCOMPARE(groups.size(), 2);
        const QJsonObject count = groups[1].toObject();
        QCOMPARE(count.value(QStringLiteral("type")).toString(), QStringLiteral("count"));
        QCOMPARE(count.value(QStringLiteral("value")).toObject().value(QStringLiteral("min")).toInt(), 2);
        const QJsonArray cf = count.value(QStringLiteral("filters")).toArray();
        QCOMPARE(cf.size(), 4);
        QCOMPARE(cf[1].toObject().value(QStringLiteral("id")).toString(), QStringLiteral("explicit.stat_2704225257"));
        QCOMPARE(cf[1].toObject().value(QStringLiteral("value")).toObject().value(QStringLiteral("min")).toDouble(), 30.0);
        QCOMPARE(cf[3].toObject().value(QStringLiteral("value")).toObject().value(QStringLiteral("min")).toDouble(), 20.0);

        // PoE1 레어는 그대로 (Checked.txt 목록만)
        auto ring = parse(QStringLiteral("poe1_ko_rare_ring.txt"), Game::Poe1);
        QVERIFY(ring);
        for (const ParsedMod& m : ring->mods)
            QVERIFY2(!m.checked, qPrintable(m.text));
    }

    void appearanceAndFallbackConfigAndVoicesExactMax()
    {
        // 설정 저장/로드 + 범위 보정
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString cfgPath = dir.filePath(QStringLiteral("Config.txt"));
        Config c = Config::defaults();
        QCOMPARE(c.popupFontScale, 100);
        QCOMPARE(c.popupOpacity, 100);
        QVERIFY(c.fallbackDirectTrade);
        c.popupFontScale = 135;
        c.popupOpacity = 80;
        c.fallbackDirectTrade = false;
        QVERIFY(c.save(cfgPath));

        Config loaded;
        QVERIFY(loaded.load(cfgPath));
        QCOMPARE(loaded.popupFontScale, 135);
        QCOMPARE(loaded.popupOpacity, 80);
        QVERIFY(!loaded.fallbackDirectTrade);

        // 범위 밖 값은 클램핑
        QFile f(cfgPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("{\"config_version\":12,\"options\":{\"popup_font_scale\":300,\"popup_opacity\":10}}");
        f.close();
        Config clamped;
        QVERIFY(clamped.load(cfgPath));
        QCOMPARE(clamped.popupFontScale, 150);
        QCOMPARE(clamped.popupOpacity, 50);

        // 목소리(Voices): reverse 목록에 stat_1085446536 포함 + 20% 완화에도 정확 MAX 유지, 주얼 홈 3개는 기본 해제
        QVERIFY(kw.isReverse(QStringLiteral("stat_1085446536")));
        const QString dbDir = dir.filePath(QStringLiteral("voices_db"));
        QVERIFY(QDir().mkpath(dbDir));
        auto writeJson = [&](const QString& name, const QByteArray& body) {
            QFile jf(QDir(dbDir).filePath(name));
            QVERIFY(jf.open(QIODevice::WriteOnly | QIODevice::Truncate));
            jf.write(body);
            jf.close();
        };
        writeJson(QStringLiteral("stats.json"),
                  "{\"result\":[{\"id\":\"explicit\",\"label\":\"Explicit\",\"entries\":["
                  "{\"id\":\"explicit.stat_4079888060\",\"text\":\"추가 패시브 스킬 중 주얼 홈 #개\",\"type\":\"explicit\"},"
                  "{\"id\":\"explicit.stat_1085446536\",\"text\":\"아무것도 부여하지 않는 소형 패시브 스킬 #개 추가\",\"type\":\"explicit\"}"
                  "]}]}");
        writeJson(QStringLiteral("items.json"),
                  "{\"result\":[{\"id\":\"jewels\",\"label\":\"Jewels\",\"entries\":["
                  "{\"name\":\"목소리\",\"type\":\"대형 스킬 군 주얼\",\"text\":\"목소리 대형 스킬 군 주얼\",\"flags\":{\"unique\":true}}"
                  "]}]}");
        writeJson(QStringLiteral("static.json"), "{\"result\":[]}");
        writeJson(QStringLiteral("filters.json"), "{\"result\":[]}");
        writeJson(QStringLiteral("leagues.json"), "{\"result\":[]}");
        GameDb minDbs[2];
        QVERIFY(minDbs[0][Lang::Ko].load(dbDir));
        ItemParser parser(kw, minDbs, &checked);
        const QString voicesTxt = QStringLiteral(
            "아이템 종류: 주얼\n"
            "아이템 희귀도: 고유\n"
            "목소리\n"
            "대형 스킬 군 주얼\n"
            "--------\n"
            "아이템 레벨: 84\n"
            "--------\n"
            "추가 패시브 스킬 중 주얼 홈 3개\n"
            "아무것도 부여하지 않는 소형 패시브 스킬 5개 추가\n");
        ParseOptions po;
        po.statRangePct = 20;
        const auto parsed = parser.parse(voicesTxt, Game::Poe1, po);
        QVERIFY(parsed.has_value());
        QCOMPARE(parsed->category, QStringLiteral("jewel.cluster"));
        const ParsedMod* sockets = nullptr;
        const ParsedMod* nothing = nullptr;
        for (const ParsedMod& m : parsed->mods) {
            if (m.statKey == QStringLiteral("stat_4079888060"))
                sockets = &m;
            else if (m.statKey == QStringLiteral("stat_1085446536"))
                nothing = &m;
        }
        QVERIFY(sockets != nullptr);
        QVERIFY(nothing != nullptr);
        QVERIFY(!sockets->checked);
        QVERIFY(nothing->checked);
        QVERIFY(!nothing->min.has_value());
        QVERIFY(nothing->max.has_value());
        QCOMPARE(*nothing->max, 5.0);
    }
};

QTEST_GUILESS_MAIN(TestCore)
#include "test_core.moc"
