// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/QueryBuilder.h"

#include "core/Keywords.h"
#include "core/SearchDefaults.h"
#include "core/TradeDb.h"

#include <QHash>
#include <QJsonArray>
#include <QSet>

#include <algorithm>

namespace pts {

namespace {

// DB 에 필터 정보가 없을 때 쓰는 기본 위치 (2026-11 기준 실측)
QString defaultGroup(Game g, const QString& filter)
{
    static const QHash<QString, QString> p1 = {
        {QStringLiteral("category"), QStringLiteral("type_filters")},
        {QStringLiteral("rarity"), QStringLiteral("type_filters")},
        {QStringLiteral("sockets"), QStringLiteral("socket_filters")},
        {QStringLiteral("links"), QStringLiteral("socket_filters")},
        {QStringLiteral("quality"), QStringLiteral("misc_filters")},
        {QStringLiteral("ilvl"), QStringLiteral("misc_filters")},
        {QStringLiteral("gem_level"), QStringLiteral("misc_filters")},
        {QStringLiteral("gem_imbued"), QStringLiteral("misc_filters")},
        {QStringLiteral("corrupted"), QStringLiteral("misc_filters")},
        {QStringLiteral("twice_corrupted"), QStringLiteral("misc_filters")},
        {QStringLiteral("mutated"), QStringLiteral("misc_filters")},
        {QStringLiteral("mirrored"), QStringLiteral("misc_filters")},
        {QStringLiteral("split"), QStringLiteral("misc_filters")},
        {QStringLiteral("fractured_item"), QStringLiteral("misc_filters")},
        {QStringLiteral("synthesised_item"), QStringLiteral("misc_filters")},
        {QStringLiteral("searing_item"), QStringLiteral("misc_filters")},
        {QStringLiteral("tangled_item"), QStringLiteral("misc_filters")},
        {QStringLiteral("foil_variation"), QStringLiteral("misc_filters")},
        {QStringLiteral("identified"), QStringLiteral("misc_filters")},
        {QStringLiteral("map_tier"), QStringLiteral("map_filters")},
        {QStringLiteral("map_blighted"), QStringLiteral("map_filters")},
        {QStringLiteral("map_uberblighted"), QStringLiteral("map_filters")},
        {QStringLiteral("heist_objective_value"), QStringLiteral("heist_filters")},
        {QStringLiteral("ultimatum_reward"), QStringLiteral("ultimatum_filters")},
        {QStringLiteral("ultimatum_output"), QStringLiteral("ultimatum_filters")},
        {QStringLiteral("indexed"), QStringLiteral("trade_filters")},
        {QStringLiteral("sale_type"), QStringLiteral("trade_filters")},
        {QStringLiteral("price"), QStringLiteral("trade_filters")},
        {QStringLiteral("collapse"), QStringLiteral("trade_filters")},
        {QStringLiteral("ar"), QStringLiteral("armour_filters")},
        {QStringLiteral("ev"), QStringLiteral("armour_filters")},
        {QStringLiteral("es"), QStringLiteral("armour_filters")},
        {QStringLiteral("ward"), QStringLiteral("armour_filters")},
        {QStringLiteral("block"), QStringLiteral("armour_filters")},
        {QStringLiteral("dps"), QStringLiteral("weapon_filters")},
        {QStringLiteral("pdps"), QStringLiteral("weapon_filters")},
        {QStringLiteral("edps"), QStringLiteral("weapon_filters")},
        {QStringLiteral("map_iiq"), QStringLiteral("map_filters")},
        {QStringLiteral("map_iir"), QStringLiteral("map_filters")},
        {QStringLiteral("map_packsize"), QStringLiteral("map_filters")},
        {QStringLiteral("map_bonus"), QStringLiteral("map_filters")},
    };
    static const QHash<QString, QString> p2 = {
        {QStringLiteral("collapse"), QStringLiteral("trade_filters")},
        {QStringLiteral("category"), QStringLiteral("type_filters")},
        {QStringLiteral("rarity"), QStringLiteral("type_filters")},
        {QStringLiteral("ilvl"), QStringLiteral("type_filters")},
        {QStringLiteral("quality"), QStringLiteral("type_filters")},
        {QStringLiteral("rune_sockets"), QStringLiteral("equipment_filters")},
        {QStringLiteral("ar"), QStringLiteral("equipment_filters")},
        {QStringLiteral("ev"), QStringLiteral("equipment_filters")},
        {QStringLiteral("es"), QStringLiteral("equipment_filters")},
        {QStringLiteral("ward"), QStringLiteral("equipment_filters")},
        {QStringLiteral("block"), QStringLiteral("equipment_filters")},
        {QStringLiteral("spirit"), QStringLiteral("equipment_filters")},
        {QStringLiteral("dps"), QStringLiteral("equipment_filters")},
        {QStringLiteral("pdps"), QStringLiteral("equipment_filters")},
        {QStringLiteral("edps"), QStringLiteral("equipment_filters")},
        {QStringLiteral("map_iiq"), QStringLiteral("map_filters")},
        {QStringLiteral("map_iir"), QStringLiteral("map_filters")},
        {QStringLiteral("map_packsize"), QStringLiteral("map_filters")},
        {QStringLiteral("map_bonus"), QStringLiteral("map_filters")},
        {QStringLiteral("gem_level"), QStringLiteral("misc_filters")},
        {QStringLiteral("gem_sockets"), QStringLiteral("misc_filters")},
        {QStringLiteral("corrupted"), QStringLiteral("misc_filters")},
        {QStringLiteral("twice_corrupted"), QStringLiteral("misc_filters")},
        {QStringLiteral("mutated"), QStringLiteral("misc_filters")},
        {QStringLiteral("mirrored"), QStringLiteral("misc_filters")},
        {QStringLiteral("fractured_item"), QStringLiteral("misc_filters")},
        {QStringLiteral("identified"), QStringLiteral("misc_filters")},
        {QStringLiteral("map_tier"), QStringLiteral("map_filters")},
        {QStringLiteral("indexed"), QStringLiteral("trade_filters")},
        {QStringLiteral("sale_type"), QStringLiteral("trade_filters")},
        {QStringLiteral("price"), QStringLiteral("trade_filters")},
    };
    return (g == Game::Poe1 ? p1 : p2).value(filter);
}

QJsonObject minMax(const OptDouble& mn, const OptDouble& mx)
{
    QJsonObject o;
    if (mn)
        o.insert(QStringLiteral("min"), *mn);
    if (mx)
        o.insert(QStringLiteral("max"), *mx);
    return o;
}

QJsonObject option(const QString& v)
{
    return QJsonObject{{QStringLiteral("option"), v}};
}

class FilterSet {
public:
    FilterSet(Game g, const TradeDb* db) : m_game(g), m_db(db) {}

    void add(const QString& filter, const QJsonObject& value)
    {
        if (value.isEmpty())
            return;
        QString group = m_db ? m_db->filterGroup(filter) : QString();
        if (group.isEmpty())
            group = defaultGroup(m_game, filter);
        if (group.isEmpty())
            return;
        QJsonObject g = m_groups.value(group).toObject();
        QJsonObject f = g.value(QStringLiteral("filters")).toObject();
        f.insert(filter, value);
        g.insert(QStringLiteral("filters"), f);
        m_groups.insert(group, g);
    }

    QJsonObject result() const { return m_groups; }

private:
    Game m_game;
    const TradeDb* m_db;
    QJsonObject m_groups;
};

struct StatQuery {
    QString id; // "explicit.stat_123", 선택지형은 "explicit.stat_123|45"
    OptDouble min, max;
    bool disabled = false;
};

// "이 중 min 개 이상" 그룹 (용병 소환장 보조 기술: 같은 등급 이상 아무거나)
struct StatCountGroup {
    QStringList ids;
    int min = 1;
    QVector<StatQuery> valued; // 값 범위가 있는 필터 (있으면 ids 대신 씀)
};

// 용병 소환장 count 그룹
//  - 문구가 같은 id 가 여럿인 기술: 그중 하나 (min 1)
//  - 보조 기술: 모드 0 은 그 등급 그대로, 1·2 는 같은 계열 그 등급 이상 아무거나. 체크한 보조 기술 수만큼 (모드 2 는 2개 덜)
//  거래소 쿼리는 보조 기술이 어느 기술에 붙었는지는 못 거름. 비로그인은 count 그룹이 많으면 거부돼서 보조 기술은 하나로 묶음
void addWarrantGroups(const ParsedItem& it, const QVector<StatQuery>& stats, QVector<StatCountGroup>& countGroups)
{
    QSet<QString> andIds;
    for (const StatQuery& q : stats) {
        if (!q.disabled)
            andIds.insert(q.id);
    }
    QSet<QString> seen;
    StatCountGroup sup;
    sup.min = 0;
    for (const ParsedMod& m : it.mods) {
        if (!m.checked || m.lockedOff || m.unmatched)
            continue;
        if (m.tier == 0) {
            if (m.exactIds.size() > 1) {
                QStringList key = m.exactIds;
                key.sort();
                if (!seen.contains(QStringLiteral("s:") + key.join(QLatin1Char(',')))) {
                    seen.insert(QStringLiteral("s:") + key.join(QLatin1Char(',')));
                    countGroups.push_back({m.exactIds, 1});
                }
            }
            continue;
        }
        const QStringList& ids = it.warrantMode == static_cast<int>(WarrantTier::Exact) || m.anyOf.isEmpty() ? m.exactIds : m.anyOf;
        QStringList key = ids;
        key.sort();
        const QString k = key.join(QLatin1Char(','));
        bool covered = false;
        for (const QString& id : ids)
            covered = covered || andIds.contains(id);
        if (ids.isEmpty() || covered || seen.contains(k))
            continue;
        seen.insert(k);
        ++sup.min;
        for (const QString& id : ids) {
            if (!sup.ids.contains(id))
                sup.ids << id;
        }
    }
    if (it.warrantMode == static_cast<int>(WarrantTier::Broad))
        sup.min = sup.min > 0 ? qMax(1, sup.min - 2) : 0;
    if (sup.min > 0)
        countGroups.push_back(sup);
}

QVector<StatQuery> buildStats(const ParsedItem& it, const ItemFilterState& st, const Keywords& kw,
                             QVector<StatCountGroup>& countGroups)
{
    QVector<StatQuery> stats;
    const bool isMajiPragmatism = it.game == Game::Poe2 && it.rarityId == QStringLiteral("unique") &&
                                  ((it.name == QStringLiteral("Pragmatism") && it.type == QStringLiteral("Maji Platemail")) ||
                                   (it.name == QStringLiteral("실용주의") && it.type == QStringLiteral("마지 판금 갑옷")));
    // 옵션 줄
    double resSum = 0;
    bool resAny = false;
    StatCountGroup anyGroup; // 같은 문구 stat 묶음 (min = 묶은 옵션 수)
    anyGroup.min = 0;
    for (const ParsedMod& m : it.mods) {
        const ModCandidate* c = m.current();
        if (!c)
            continue;
        if (!st.exact && !m.lockedOff && m.checked && m.totalRes && m.resistance && m.min && !m.max &&
            c->group != QStringLiteral("fractured") && c->group != QStringLiteral("desecrated")) {
            resSum += *m.min * kw.resistanceWeight(m.statKey);
            resAny = true;
            continue;
        }
        if (it.isWarrant && (m.tier > 0 || m.exactIds.size() > 1)) // 아래에서 count 그룹으로
            continue;
        // 1.0 실용주의의 호신부 슬롯은 거래소에서 전역 옵션 ID로 색인됨.
        const bool useGlobalCharmSlots = isMajiPragmatism && (c->id == QStringLiteral("explicit.stat_2582079000") ||
                                                            c->id == QStringLiteral("explicit.stat_1416292992"));
        // 문구가 같은 stat 여럿 (지팡이/마법봉/집중구 "more Spell Damage" 등): 그중 아무거나 하나 (EE2 trivial-merge).
        // 비로그인 검색은 count 그룹이 4개면 "Query is too complex" 로 거부돼서, 이런 옵션은 전부 count 그룹 하나에
        // 모으고 최소 개수 = 옵션 수로 둠 (같은 문구 stat 끼리는 한 아이템에 같이 붙지 않음)
        if (!useGlobalCharmSlots && c->anyIds.size() > 1 && m.checked && !m.lockedOff && !m.optionStat && !it.isWarrant) {
            bool overlap = false;
            for (const QString& id : c->anyIds) {
                for (const StatQuery& o : anyGroup.valued)
                    overlap = overlap || o.id == id;
            }
            if (!overlap) {
                for (const QString& id : c->anyIds)
                    anyGroup.valued.push_back({id, m.min, m.max});
                ++anyGroup.min;
                continue;
            }
        }
        StatQuery q;
        q.id = useGlobalCharmSlots ? QStringLiteral("explicit.stat_554899692") : c->id;
        q.disabled = !m.checked || m.lockedOff;
        if (m.optionStat) {
            // 거래소는 stats.json 의 id("stat|번호")를 통째로 받음. 번호를 value.option 으로 나눠 보내면 오류 없이 0건 (PoE1/PoE2 실측)
            q.id = fullStatId(q.id, c->option);
        } else {
            q.min = m.min;
            q.max = m.max;
        }
        if (it.isWarrant) { // 같은 보조 기술이 두 기술에 붙어 있으면 한 번만 (같은 id 두 번이면 거래소가 거부)
            auto same = std::find_if(stats.begin(), stats.end(), [&](const StatQuery& o) { return o.id == q.id; });
            if (same != stats.end()) {
                same->disabled = same->disabled && q.disabled;
                continue;
            }
        }
        // 같은 pseudo 로 잡힌 줄(본 옵션 생명력 + 룬 생명력 등)은 합계 값이라 더해서 한 줄로 (같은 id 두 번이면 거래소가 거부)
        if (!m.optionStat && q.id.startsWith(QStringLiteral("pseudo."))) {
            auto same = std::find_if(stats.begin(), stats.end(), [&](const StatQuery& o) { return o.id == q.id; });
            if (same != stats.end()) {
                if (!q.disabled) {
                    if (same->disabled) {
                        same->min = q.min;
                        same->max = q.max;
                    } else {
                        same->min = same->min || q.min ? OptDouble(same->min.value_or(0) + q.min.value_or(0)) : OptDouble();
                        same->max = same->max && q.max ? OptDouble(*same->max + *q.max) : OptDouble();
                    }
                    same->disabled = false;
                }
                continue;
            }
        }
        stats.push_back(q);
    }
    if (anyGroup.min > 0)
        countGroups.push_back(anyGroup);
    if (it.isWarrant)
        addWarrantGroups(it, stats, countGroups);
    if (resAny) {
        StatQuery q;
        q.id = QStringLiteral("pseudo.pseudo_total_resistance");
        q.min = resSum;
        stats.prepend(q);
    }
    if (it.emptyPrefixes > 0 && st.emptyPrefixes.use && st.emptyPrefixes.min > 0)
        stats.push_back({QStringLiteral("pseudo.pseudo_number_of_empty_prefix_mods"), st.emptyPrefixes.min, std::nullopt});
    if (it.emptySuffixes > 0 && st.emptySuffixes.use && st.emptySuffixes.min > 0)
        stats.push_back({QStringLiteral("pseudo.pseudo_number_of_empty_suffix_mods"), st.emptySuffixes.min, std::nullopt});
    return stats;
}

} // namespace

QVector<TradeChoice> indexedChoices()
{
    return {{QString(), QStringLiteral("언제든")},
            {QStringLiteral("1hour"), QStringLiteral("1시간 전까지")},
            {QStringLiteral("3hours"), QStringLiteral("3시간 전까지")},
            {QStringLiteral("12hours"), QStringLiteral("12시간 전까지")},
            {QStringLiteral("1day"), QStringLiteral("1일 전까지")},
            {QStringLiteral("3days"), QStringLiteral("3일 전까지")},
            {QStringLiteral("1week"), QStringLiteral("1주일 전까지")},
            {QStringLiteral("2weeks"), QStringLiteral("2주일 전까지")},
            {QStringLiteral("1month"), QStringLiteral("1달 전까지")},
            {QStringLiteral("2months"), QStringLiteral("2달 전까지")}};
}

QVector<TradeChoice> priceCurrencies(Game g)
{
    // 카카오 거래소 /api/trade(2)/data/filters 의 price 옵션 표기 그대로 (자주 쓰는 것만).
    // exalted_chaos_divine 은 PoE2 에만 있고 (PoE1 은 "Unknown currency type" 으로 거절), 카카오도 영문 표기라 번역해 씀
    if (g == Game::Poe2) {
        return {{QString(), QStringLiteral("엑잘티드 오브 상당 아이템")},
                {QStringLiteral("exalted_chaos_divine"), QStringLiteral("엑잘티드, 카오스, 신성한 오브")},
                {QStringLiteral("exalted_divine"), QStringLiteral("엑잘티드 오브 및 신성한 오브")},
                {QStringLiteral("exalted"), QStringLiteral("엑잘티드 오브")},
                {QStringLiteral("divine"), QStringLiteral("신성한 오브")},
                {QStringLiteral("chaos"), QStringLiteral("카오스 오브")}};
    }
    return {{QString(), QStringLiteral("카오스 오브 등가물")},
            {QStringLiteral("chaos_divine"), QStringLiteral("카오스 오브 또는 신성한 오브")},
            {QStringLiteral("chaos"), QStringLiteral("카오스 오브")},
            {QStringLiteral("divine"), QStringLiteral("신성한 오브")}};
}

QString QueryBuilder::indexedFromDays(int days)
{
    if (days < 1)
        return {};
    if (days < 3)
        return QStringLiteral("1day");
    if (days < 7)
        return QStringLiteral("3days");
    if (days < 14)
        return QStringLiteral("1week");
    if (days < 30)
        return QStringLiteral("2weeks");
    if (days < 60)
        return QStringLiteral("1month");
    return QStringLiteral("2months");
}

QString QueryBuilder::indexedDefault(int days, const QString& status)
{
    if (days >= 0)
        return indexedFromDays(days);
    return status == QStringLiteral("securable") ? QString() : QStringLiteral("3days");
}

TradeQuery buildTradeQuery(const ParsedItem& it, const ItemFilterState& st, const Keywords& kw,
                           const GameDb* gdb, const RequestContext& ctx)
{
    TradeQuery result{ctx.server, {}, {}};
    const bool unique = st.rarity == QStringLiteral("unique") || st.rarity == QStringLiteral("uniquefoil") ||
                        (st.rarity.isEmpty() && it.rarityId == QStringLiteral("unique"));
    const bool sendName = !it.isWarrant && !st.byCategory && st.useName && unique && !it.name.isEmpty();
    // 유형을 모르면 베이스를 유지해서 전체 매물 검색을 피함.
    const bool sendType = !st.byCategory && (st.useType || it.category.isEmpty()) && !it.type.isEmpty();

    QString name = sendName ? it.name : QString();
    QString type = sendType ? it.type : QString();
    // 소환장 종류는 언어와 무관한 빌드 id.
    if (ctx.server != it.lang && !it.isWarrant && (sendName || sendType)) {
        QString translatedType, translatedName;
        if (gdb && gdb->translateItem(it.lang, ctx.server, it.type, name, &translatedType, &translatedName) &&
            (!sendName || !translatedName.isEmpty()) && (!sendType || !translatedType.isEmpty())) {
            if (sendName)
                name = translatedName;
            if (sendType)
                type = translatedType;
        } else {
            result.server = it.lang;
            result.warning = QStringLiteral("다른 언어 서버용 이름으로 바꾸지 못해 아이템 언어 서버로 검색합니다.");
        }
    }

    QJsonObject query;
    query.insert(QStringLiteral("status"), option(ctx.status.isEmpty() ? QStringLiteral("available") : ctx.status));
    if (sendName)
        query.insert(QStringLiteral("name"), name);
    if (sendType) {
        if (it.disc.isEmpty())
            query.insert(QStringLiteral("type"), type);
        else
            query.insert(QStringLiteral("type"), QJsonObject{{QStringLiteral("option"), type},
                                                             {QStringLiteral("discriminator"), it.disc}});
    }

    FilterSet fs(it.game, gdb ? &(*gdb)[result.server] : nullptr);
    if (!it.category.isEmpty() && !sendType)
        fs.add(QStringLiteral("category"), option(it.category));
    if (!st.rarity.isEmpty())
        fs.add(QStringLiteral("rarity"), option(st.rarity));

    if (st.useSockets) {
        if (it.game == Game::Poe1) {
            fs.add(QStringLiteral("sockets"), minMax(st.socketsMin, st.socketsMax));
            fs.add(QStringLiteral("links"), minMax(st.linksMin, st.linksMax));
        } else {
            fs.add(it.isGem ? QStringLiteral("gem_sockets") : QStringLiteral("rune_sockets"),
                   minMax(st.socketsMin, st.socketsMax));
        }
    }
    if (st.useQuality)
        fs.add(QStringLiteral("quality"), minMax(st.qualityMin, st.qualityMax));
    if (st.useLevel) {
        switch (levelKindFor(it)) {
        case LevelKind::ItemLevel:
            fs.add(QStringLiteral("ilvl"), minMax(st.levelMin, st.levelMax));
            break;
        case LevelKind::GemLevel:
            fs.add(QStringLiteral("gem_level"), minMax(st.levelMin, st.levelMax));
            break;
        case LevelKind::MapTier:
            fs.add(QStringLiteral("map_tier"), minMax(st.levelMin, st.levelMax));
            break;
        }
    }
    auto yesNo = [&](const QString& filter, int v) {
        if (v == 1)
            fs.add(filter, option(QStringLiteral("true")));
        else if (v == 2)
            fs.add(filter, option(QStringLiteral("false")));
    };
    const bool gear = it.isGear || it.isJewel || it.isFlask;
    const bool nonUnique = it.rarityId != QStringLiteral("unique");
    const int corrupted = st.modifiable ? 2 : st.corrupted;
    int mirrored = st.mirrored;
    if (st.modifiable || (mirrored == 0 && gear && nonUnique && !it.mirrored))
        mirrored = 2;
    yesNo(QStringLiteral("corrupted"), corrupted);
    yesNo(QStringLiteral("twice_corrupted"), corrupted == 2 ? 0 : st.twiceCorrupted);
    yesNo(QStringLiteral("mutated"), st.mutated);
    yesNo(QStringLiteral("mirrored"), mirrored);
    if (it.game == Game::Poe1 && it.isGem)
        yesNo(QStringLiteral("gem_imbued"), it.imbued ? 1 : 2);
    yesNo(QStringLiteral("identified"), st.identified);
    const bool permanent = ctx.league.contains(QStringLiteral("Standard"), Qt::CaseInsensitive) ||
                           ctx.league.compare(QStringLiteral("Hardcore"), Qt::CaseInsensitive) == 0 ||
                           ctx.league.compare(QStringLiteral("Ruthless"), Qt::CaseInsensitive) == 0;
    if (st.split >= 0)
        yesNo(QStringLiteral("split"), st.split); // 분할된 아이템: 화면 콤보 (0 모두면 조건 없음)
    else if (gear && nonUnique && it.game == Game::Poe1 && !it.split && (!permanent || st.exact))
        fs.add(QStringLiteral("split"), option(QStringLiteral("false")));
    if (it.game == Game::Poe1 && !it.foil && st.rarity == QStringLiteral("unique"))
        fs.add(QStringLiteral("foil_variation"), option(QStringLiteral("none")));
    const bool hasFractureToggle = (it.isGear || it.isJewel) && nonUnique;
    if (st.fractured)
        fs.add(QStringLiteral("fractured_item"), option(QStringLiteral("true")));
    else if (!it.fractured && (st.notFractured || (gear && st.exact && !hasFractureToggle)))
        fs.add(QStringLiteral("fractured_item"), option(QStringLiteral("false")));
    if (st.synthesised && it.game == Game::Poe1)
        fs.add(QStringLiteral("synthesised_item"), option(QStringLiteral("true")));
    if (it.game == Game::Poe1) {
        if (st.searing)
            fs.add(QStringLiteral("searing_item"), option(QStringLiteral("true")));
        if (st.tangled)
            fs.add(QStringLiteral("tangled_item"), option(QStringLiteral("true")));
    }
    if (st.blighted)
        fs.add(QStringLiteral("map_blighted"), option(QStringLiteral("true")));
    if (st.blightRavaged)
        fs.add(QStringLiteral("map_uberblighted"), option(QStringLiteral("true")));
    if (!st.heistObjective.isEmpty())
        fs.add(QStringLiteral("heist_objective_value"), option(st.heistObjective));
    if (!st.ultimatumReward.isEmpty()) {
        fs.add(QStringLiteral("ultimatum_reward"), option(st.ultimatumReward));
        if (!st.ultimatumOutput.isEmpty())
            fs.add(QStringLiteral("ultimatum_output"), option(st.ultimatumOutput));
    }
    for (const PropFilterState& p : st.props) {
        if (p.use)
            fs.add(p.key, minMax(p.min, p.max));
    }
    if (!ctx.indexed.isEmpty())
        fs.add(QStringLiteral("indexed"), option(ctx.indexed));
    if (ctx.collapse)
        fs.add(QStringLiteral("collapse"), option(QStringLiteral("true")));
    {
        QJsonObject price;
        if (ctx.priceMin && *ctx.priceMin > 0)
            price = minMax(ctx.priceMin, std::nullopt);
        if (!ctx.priceOption.isEmpty())
            price.insert(QStringLiteral("option"), ctx.priceOption);
        fs.add(QStringLiteral("price"), price);
    }

    const QJsonObject filters = fs.result();
    if (!filters.isEmpty())
        query.insert(QStringLiteral("filters"), filters);

    QJsonArray statFilters;
    if (it.game == Game::Poe1 && !it.isMap) {
        const auto& influences = kw.influences();
        for (int i : st.influences) {
            if (i >= 0 && i < influences.size() && !influences[i].pseudo.isEmpty())
                statFilters.append(QJsonObject{{QStringLiteral("id"), influences[i].pseudo}});
        }
    }

    QVector<StatCountGroup> countGroups;
    const QVector<StatQuery> stats = buildStats(it, st, kw, countGroups);
    for (const StatQuery& s : stats) {
        if (s.disabled && !ctx.forBrowser)
            continue;
        QJsonObject f;
        f.insert(QStringLiteral("id"), s.id);
        const QJsonObject v = minMax(s.min, s.max);
        if (!v.isEmpty())
            f.insert(QStringLiteral("value"), v);
        if (s.disabled)
            f.insert(QStringLiteral("disabled"), true);
        statFilters.append(f);
    }
    QJsonObject and_;
    and_.insert(QStringLiteral("type"), QStringLiteral("and"));
    and_.insert(QStringLiteral("filters"), statFilters);
    QJsonArray groups{and_};
    for (const StatCountGroup& g : countGroups) {
        if ((g.ids.isEmpty() && g.valued.isEmpty()) || g.min <= 0)
            continue;
        QJsonArray fl;
        for (const QString& id : g.ids)
            fl.append(QJsonObject{{QStringLiteral("id"), id}});
        for (const StatQuery& s : g.valued) {
            QJsonObject f{{QStringLiteral("id"), s.id}};
            const QJsonObject value = minMax(s.min, s.max);
            if (!value.isEmpty())
                f.insert(QStringLiteral("value"), value);
            fl.append(f);
        }
        groups.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("count")},
                                  {QStringLiteral("value"), QJsonObject{{QStringLiteral("min"), g.min}}},
                                  {QStringLiteral("filters"), fl}});
    }
    query.insert(QStringLiteral("stats"), groups);

    result.query = {{QStringLiteral("query"), query},
                    {QStringLiteral("sort"), QJsonObject{{QStringLiteral("price"), QStringLiteral("asc")}}}};
    return result;
}

QJsonObject QueryBuilder::buildExchange(const QString& have, const QString& want, const QString& status)
{
    QJsonObject ex;
    ex.insert(QStringLiteral("status"), option(status));
    ex.insert(QStringLiteral("have"), QJsonArray{have});
    ex.insert(QStringLiteral("want"), QJsonArray{want});
    return QJsonObject{{QStringLiteral("exchange"), ex}};
}

} // namespace pts
