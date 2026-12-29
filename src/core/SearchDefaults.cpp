// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/SearchDefaults.h"

#include <QRegularExpression>
#include <QSet>

#include <cmath>

#include "core/TradeDb.h"

namespace pts {

LevelKind levelKindFor(const ParsedItem& it)
{
    if (it.isGem)
        return LevelKind::GemLevel;
    if (it.isMap && !it.isWaystone)
        return LevelKind::MapTier;
    return LevelKind::ItemLevel;
}

ItemFilterState defaultFilterState(const ParsedItem& it)
{
    ItemFilterState s;
    s.useLevel = it.checkLevel;
    const auto kind = levelKindFor(it);
    if (kind == LevelKind::GemLevel) {
        if (it.level > 0)
            s.levelMin = it.level;
    } else if (kind == LevelKind::MapTier) {
        if (it.mapTier > 0) {
            s.levelMin = it.mapTier;
            s.levelMax = it.mapTier;
        }
    } else if (it.ilvlFloor > 0) {
        s.levelMin = it.ilvlFloor; // 클러스터 주얼: 같은 노트 목록 구간
        if (it.ilvlCeil > 0)
            s.levelMax = it.ilvlCeil;
    } else if (it.itemLevel > 0) {
        s.levelMin = it.itemLevel;
    }
    s.useQuality = it.checkQuality;
    if (it.quality > 0)
        s.qualityMin = it.quality;
    s.useSockets = it.checkSockets;
    if (it.sockets > 0)
        s.socketsMin = it.sockets;
    if (it.links > 0)
        s.linksMin = it.links;
    s.corrupted = it.corruptDefault;
    s.twiceCorrupted = it.twiceCorruptDefault;
    s.mutated = it.mutatedDefault;
    s.mirrored = it.mirrored ? 1 : 0;
    s.fractured = false;
    // 분열 안 된 장비는 분열된 매물(제작 베이스라 비쌈)을 빼야 시세가 맞음
    s.notFractured = (it.isGear || it.isJewel) && it.rarityId != QStringLiteral("unique") && !it.fractured;
    s.rarity = it.rarityFilter;
    // 미감정 고유는 미감정 매물끼리 비교 (감정된 매물은 롤에 따라 값이 크게 다름)
    s.identified = it.unidentified && it.rarityId == QStringLiteral("unique") ? 2 : 0;
    // 분할된 아이템은 분할 매물끼리 비교 (분할 안 된 매물은 비쌈)
    s.split = it.split && it.game == Game::Poe1 ? 1 : -1; // PoE2 거래소엔 분할 필터가 없음
    s.useName = !it.byCategory; // auto_select_bytype 대상이면 처음부터 유형 검색
    s.useType = !it.byCategory;
    s.influences = it.influences;
    s.synthesised = false;
    s.searing = false;
    s.tangled = false;
    s.blighted = it.blighted;
    s.blightRavaged = it.blightRavaged;
    s.heistObjective = it.heistValue;
    s.ultimatumReward = it.ultimatumReward;
    s.ultimatumOutput = it.ultimatumOutput;
    for (const ItemProp& p : it.props)
        s.props.push_back({p.key, p.use, std::floor(p.value), std::nullopt});
    if (it.emptyPrefixes > 0)
        s.emptyPrefixes.min = it.emptyPrefixes;
    if (it.emptySuffixes > 0)
        s.emptySuffixes.min = it.emptySuffixes;
    return s;
}

bool needsUniquePick(const ParsedItem& it)
{
    return it.unidentified && it.rarityId == QStringLiteral("unique") && it.name.isEmpty() && !it.type.isEmpty() &&
           !it.isWarrant;
}

QVector<UniqueCandidate> unidentifiedUniqueCandidates(const ParsedItem& it, const GameDb& gdb)
{
    QVector<UniqueCandidate> out;
    if (!needsUniquePick(it) || !gdb.loaded(it.lang))
        return out;
    const TradeDb& db = gdb[it.lang];
    // 그림 데이터는 영문 이름 기준이라 한국어 아이템은 영문 베이스/이름으로 바꿔서 찾음
    const bool english = it.lang == Lang::En;
    QString enBase = it.type, ignored;
    if (!english && !gdb.translateItem(it.lang, Lang::En, it.type, QString(), &enBase, &ignored))
        enBase.clear();
    const QPoint cells = enBase.isEmpty() ? QPoint() : gdb.art.baseCells(enBase);
    QSet<QString> seen;
    for (int i : db.itemsByType(it.type)) {
        const ItemEntry& e = db.item(i);
        if (!e.unique || e.name.isEmpty() || seen.contains(e.name))
            continue;
        seen.insert(e.name);
        UniqueCandidate c;
        c.name = e.name;
        c.cells = cells;
        QString enName = e.name, enType = it.type;
        if (!english && !gdb.translateItem(it.lang, Lang::En, it.type, e.name, &enType, &enName))
            enName.clear();
        if (!enName.isEmpty())
            c.icon = gdb.art.icon(enName, enType);
        out.push_back(c);
    }
    return out;
}

ParsedItem applyPreset(const ParsedItem& parsed, Preset p, int rangePct, ItemFilterState* st)
{
    if (parsed.isWarrant) {
        if (st)
            *st = defaultFilterState(parsed);
        return parsed;
    }
    ParsedItem it = parsed;
    switch (p) {
    case Preset::Default:
        applyRange(it, rangePct);
        if (st)
            *st = defaultFilterState(it);
        break;
    case Preset::Exact: {
        bool anyTier = false;
        for (const ParsedMod& m : it.mods)
            anyTier = anyTier || m.tier > 0;
        for (ParsedMod& m : it.mods) {
            if (m.unmatched)
                continue;
            m.totalRes = false;
            m.resistance = false;
            const bool modifiableDesecrated = m.modType == QStringLiteral("desecrated") &&
                                             !it.corrupted && !it.mirrored && !it.sanctified &&
                                             m.current() && m.current()->group == QStringLiteral("explicit");
            const QString group = modifiableDesecrated || m.modType.isEmpty() ? QStringLiteral("explicit") : m.modType;
            // pseudo 말고 원래 그룹
            int sel = -1;
            for (int i = 0; i < m.cands.size(); ++i) {
                const QString& g = m.cands[i].group;
                if (g == group) {
                    sel = i;
                    break;
                }
                if (sel < 0 && g != QStringLiteral("pseudo"))
                    sel = i;
            }
            if (sel >= 0)
                m.selected = sel;
            const bool explicitLike = m.modType.isEmpty() || m.modType == QStringLiteral("fractured") ||
                                      m.modType == QStringLiteral("desecrated");
            if (m.lockedOff)
                m.checked = false;
            else if (m.autoChecked)
                m.checked = true;
            else if (m.checked && (m.modType == QStringLiteral("fractured") || m.rangeLocked ||
                                   (it.category == QStringLiteral("jewel.cluster") && m.optionStat)))
                continue;
            else if (anyTier)
                m.checked = explicitLike && m.tier >= 1 && m.tier <= 2;
            else
                m.checked = explicitLike || m.optionStat;
        }
        applyRange(it, 0);
        if (st) {
            *st = defaultFilterState(it);
            st->exact = true;
        }
        break;
    }
    case Preset::Base:
        for (ParsedMod& m : it.mods)
            m.checked = false;
        applyRange(it, rangePct);
        if (st) {
            *st = defaultFilterState(it);
            if (it.itemLevel > 0 && levelKindFor(it) == LevelKind::ItemLevel) {
                st->useLevel = true;
                st->levelMin = it.itemLevel;
                st->levelMax.reset();
            }
            st->useQuality = false;
            st->useSockets = false;
            st->byCategory = false;
            st->useName = true;
            st->useType = true;
            if (it.rarityId != QStringLiteral("unique"))
                st->rarity = QStringLiteral("nonunique");
        }
        break;
    }
    // 아이템 속성(방어도/DPS) 최소값도 옵션처럼 완화 (정확 프리셋은 그대로)
    if (st && p != Preset::Exact && rangePct > 0) {
        for (PropFilterState& pr : st->props) {
            if (pr.min && pr.key != QStringLiteral("ilvl")) // 아이템 레벨은 구간이 의미라 그대로
                pr.min = std::floor(*pr.min * (100 - rangePct) / 100.0);
        }
    }
    return it;
}

void applyRange(ParsedItem& item, int rangePct)
{
    if (!item.isWarrant)
        applyStatRanges(item, rangePct);
}

void applyWarrantTier(ParsedItem& item, WarrantTier tier)
{
    if (item.isWarrant)
        item.warrantMode = static_cast<int>(tier);
}

RequestContext SearchSnapshot::requestContext(const QString& league, bool forBrowser) const
{
    RequestContext ctx;
    ctx.server = server;
    ctx.status = tradeStatus;
    ctx.indexed = indexed;
    ctx.priceOption = priceCurrency;
    ctx.league = league;
    ctx.forBrowser = forBrowser;
    if (!forBrowser) {
        ctx.priceMin = priceMin;
        ctx.collapse = collapse;
    }
    return ctx;
}

QString warrantEnglishText(const ParsedItem& it, const TradeDb& en)
{
    if (!it.isWarrant || !en.isLoaded())
        return QString();
    QString build;
    for (int i : en.itemsByType(it.type)) {
        const ItemEntry& e = en.item(i);
        const int a = e.text.indexOf(QLatin1Char('('));
        if (e.disc == it.disc && a > 0 && e.text.endsWith(QLatin1Char(')')))
            build = e.text.mid(a + 1, e.text.size() - a - 2);
    }
    if (build.isEmpty())
        return QString();
    static const QRegularExpression tierRe(QStringLiteral("\\(Tier (\\d)\\)$"));
    QStringList out{QStringLiteral("Item Class: Map Fragments"), QStringLiteral("Rarity: Normal"),
                    QStringLiteral("Mercenary Warrant"), QStringLiteral("--------"),
                    QStringLiteral("Build: ") + build};
    if (it.mercenaryLevel > 0)
        out << QStringLiteral("Mercenary Level: %1").arg(it.mercenaryLevel);
    bool any = false;
    for (const ParsedMod& m : it.mods) {
        const ModCandidate* c = m.current();
        const int si = c ? en.findStat(c->id) : -1;
        if (si < 0) {
            if (m.tier == 0) // 기술을 못 찾으면 보조 기술이 엉뚱한 기술에 붙으므로 포기
                return QString();
            continue;
        }
        QString text = en.stat(si).text;
        if (m.tier == 0) {
            out << QStringLiteral("--------");
            any = true;
        } else {
            text.replace(tierRe, QStringLiteral("(Tier: \\1)"));
        }
        out << text;
    }
    if (!any)
        return QString();
    return out.join(QLatin1Char('\n'));
}

} // namespace pts
