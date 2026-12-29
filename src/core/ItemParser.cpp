// SPDX-License-Identifier: GPL-3.0-or-later
//
// 클립보드 아이템 텍스트 해석. 원본 PoeTradeSearch(phiDelPark) Methods.cs ItemTextParser 를
// 현행 PoE1 / PoE2 거래소 데이터 기준으로 다시 짠 것.
#include "core/ItemParser.h"

#include "core/CheckedStore.h"
#include "core/Keywords.h"
#include "core/TextUtil.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QtMath>

namespace pts {

namespace {

const QString kSep = QStringLiteral("--------");

// 옵션 종류별 색 키 (UI 에서 게임 글씨 색으로 바꿈). "" = 일반 옵션
QString colorForType(const QString& t)
{
    static const QSet<QString> colored = {QStringLiteral("implicit"), QStringLiteral("crafted"),
                                          QStringLiteral("enchant"),  QStringLiteral("scourge"),
                                          QStringLiteral("rune"),     QStringLiteral("desecrated"),
                                          QStringLiteral("fractured")};
    return colored.contains(t) ? t : QString();
}

double damageSum(const QStringList& values)
{
    double sum = 0;
    for (const QString& v : values)
        sum += text::damageRangeSum(v);
    return sum;
}

} // namespace

ItemParser::ItemParser(const Keywords& kw, const GameDb* dbs, const CheckedStore* checked)
    : m_kw(kw), m_dbs(dbs), m_checked(checked)
{
}

bool ItemParser::isGemHeader(const QString& firstLine, Lang* lang) const
{
    for (Lang l : {Lang::Ko, Lang::En}) {
        for (const QString& k : m_kw.kw(QStringLiteral("rarity")).t[li(l)]) {
            const QString prefix = k + QStringLiteral(": ");
            if (firstLine.startsWith(prefix) && m_kw.rarityId(l, firstLine.mid(prefix.size())) == QStringLiteral("gem")) {
                if (lang)
                    *lang = l;
                return true;
            }
        }
    }
    return false;
}

bool ItemParser::looksLikeItem(const QString& text) const
{
    const QString first = text.trimmed().section(QLatin1Char('\n'), 0, 0).trimmed();
    return (m_kw.detectLang(first, nullptr, nullptr) || isGemHeader(first)) && text.contains(kSep);
}

Game ItemParser::guessGame(const QString& text, Game fallback) const
{
    const QString first = text.trimmed().section(QLatin1Char('\n'), 0, 0).trimmed();
    if (isGemHeader(first))
        return Game::Poe2;
    // PoE2: "Requires: Level 33, 57 Str" 처럼 한 줄 요구사항, 룬/훼손 옵션 접미
    static const QRegularExpression poe2Req(QStringLiteral("^(Requires|요구 사항|요구사항): \\S"),
                                            QRegularExpression::MultilineOption);
    if (poe2Req.match(text).hasMatch() || text.contains(QStringLiteral(" (rune)\n")) ||
        text.contains(QStringLiteral(" (desecrated)\n")))
        return Game::Poe2;
    static const QRegularExpression poe1Req(QStringLiteral("^(Requirements|요구사항|요구 사항):\\s*$"),
                                            QRegularExpression::MultilineOption);
    if (poe1Req.match(text).hasMatch())
        return Game::Poe1;
    // PoE2 전용 아이템 종류
    static const QStringList poe2Classes = {QStringLiteral("Foci"),        QStringLiteral("Quarterstaves"),
                                            QStringLiteral("Crossbows"),   QStringLiteral("Spears"),
                                            QStringLiteral("Flails"),      QStringLiteral("Charms"),
                                            QStringLiteral("Waystones"),   QStringLiteral("Bucklers"),
                                            QStringLiteral("Talismans"),   QStringLiteral("Soul Cores")};
    QString cls;
    Lang clsLang = Lang::En;
    if (m_kw.detectLang(first, &clsLang, &cls)) {
        // 한국어 종류(경로석 등)는 영어 표기로 바꿔 비교
        const QStringList en = clsLang == Lang::En ? QStringList{cls} : m_kw.classTexts(Game::Poe2, clsLang, cls, Lang::En);
        for (const QString& c : en) {
            if (poe2Classes.contains(c))
                return Game::Poe2;
        }
    }
    return fallback;
}

QString ItemParser::findBaseInName(const TradeDb& db, const QString& s) const
{
    if (db.hasType(s))
        return s;
    const QStringList w = s.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    // 가장 긴 연속 단어 구간부터
    for (int len = w.size() - 1; len >= 1; --len) {
        for (int st = 0; st + len <= w.size(); ++st) {
            const QString cand = w.mid(st, len).join(QLatin1Char(' '));
            if (db.hasType(cand))
                return cand;
        }
    }
    return {};
}

QString ItemParser::resolveCategory(const ParsedItem& it, const TradeDb& db) const
{
    QString cat = m_kw.classToCategory(it.game, it.lang, it.itemClass);
    if (!cat.isEmpty())
        return cat;

    // 거래소 카테고리 옵션 텍스트와 비교 (한국어는 거의 그대로, 영어는 복수형 -> 단수형)
    const QVector<FilterOption> opts = db.filterOptions(QStringLiteral("category"));
    QStringList wants;
    const QString c = it.itemClass;
    if (it.lang == Lang::Ko) {
        wants << c;
    } else {
        QString s = c;
        s.replace(QStringLiteral("One Hand "), QStringLiteral("One-Handed "));
        s.replace(QStringLiteral("Two Hand "), QStringLiteral("Two-Handed "));
        wants << s;
        if (s.endsWith(QStringLiteral("staves")))
            wants << s.left(s.size() - 6) + QStringLiteral("staff");
        if (s.endsWith(QStringLiteral("Staves")))
            wants << s.left(s.size() - 6) + QStringLiteral("Staff");
        if (s.endsWith(QStringLiteral("ies")))
            wants << s.left(s.size() - 3) + QStringLiteral("y");
        if (s.endsWith(QStringLiteral("es")))
            wants << s.left(s.size() - 2);
        if (s.endsWith(QLatin1Char('s')))
            wants << s.left(s.size() - 1);
    }
    static const QStringList prefixes = {QStringLiteral("임의의 "), QStringLiteral("모든 "), QStringLiteral("Any ")};
    for (const QString& w : wants) {
        const QString wk = text::looseKey(w);
        for (const auto& o : opts) {
            if (o.id.isEmpty())
                continue;
            QString t = o.text;
            for (const QString& p : prefixes) {
                if (t.startsWith(p))
                    t = t.mid(p.size());
            }
            if (text::looseKey(t) == wk)
                return o.id;
        }
    }

    // 마지막: 베이스가 속한 items 그룹 (대분류만)
    const QVector<int> v = db.itemsByType(it.type);
    if (!v.isEmpty())
        return db.item(v.first()).group;
    return {};
}

ParsedMod ItemParser::buildMod(const ParsedItem& it, const TradeDb& db, const MatcherDb& md,
                               const QVector<StatMatch>& ms, const CleanLine& first, const QString& raw,
                               const QString& rangeSrc, const ParseOptions& opt, bool* optionStatSeen) const
{
    const bool weapon = it.top == QStringLiteral("weapon");
    const bool armour = it.top == QStringLiteral("armour") && it.category != QStringLiteral("armour.quiver");
    const bool localContext = weapon || armour;
    // 방어 계열 로컬(방어도/회피/에너지 보호막/막기)은 방어구 전용, 나머지 로컬(공격 속도/명중/추가 피해/흡수...)은 무기 전용.
    // 무기에 붙은 "회피 +#" 은 전역 stat (꿈의 깃털 등). id 는 PoE1/PoE2, 언어 공통
    static const QSet<QString> armourLocal = {
        QStringLiteral("stat_4052037485"), QStringLiteral("stat_124859000"),  QStringLiteral("stat_53045048"),
        QStringLiteral("stat_1062208444"), QStringLiteral("stat_3484657501"), QStringLiteral("stat_4015621042"),
        QStringLiteral("stat_1999113824"), QStringLiteral("stat_3321629045"), QStringLiteral("stat_2451402625"),
        QStringLiteral("stat_3523867985"), QStringLiteral("stat_2481353198"),
    };
    auto localFits = [&](const StatEntry& e) {
        if (!localContext)
            return false;
        const bool def = armourLocal.contains(e.id.mid(e.id.indexOf(QLatin1Char('.')) + 1));
        return def ? armour : weapon;
    };

    auto scopeScore = [&](const StatEntry& e) {
        const QString& s = e.scope;
        if (s.isEmpty())
            return 1;
        if (s == QStringLiteral("local"))
            return localFits(e) ? 3 : 0;
        if (s == QStringLiteral("global"))
            return localContext ? 0 : 2;
        if (s == QStringLiteral("legacy"))
            return -1;
        if (s == QStringLiteral("staff"))
            return it.category.contains(QStringLiteral("staff")) ? 3 : 0;
        if (s == QStringLiteral("shield"))
            return it.category == QStringLiteral("armour.shield") ? 3 : 0;
        if (s == QStringLiteral("map"))
            return it.isMap ? 3 : 0;
        if (s == QStringLiteral("jewel"))
            return it.isJewel ? 3 : 0;
        if (s == QStringLiteral("charm"))
            return it.category == QStringLiteral("flask.charm") ? 3 : 0;
        if (s == QStringLiteral("flask"))
            return it.isFlask ? 3 : 0;
        if (s == QStringLiteral("tablet"))
            return it.category == QStringLiteral("map.tablet") ? 3 : 0;
        return 1;
    };

    // 그룹별로 가장 맞는 항목 하나씩 (DB 그룹 순서 유지)
    QHash<QString, int> bestByGroup; // group -> index into ms
    QStringList groupOrder;
    for (int i = 0; i < ms.size(); ++i) {
        const StatEntry& e = db.stat(ms[i].entry);
        auto f = bestByGroup.find(e.group);
        if (f == bestByGroup.end()) {
            bestByGroup.insert(e.group, i);
            groupOrder << e.group;
        } else if (scopeScore(e) > scopeScore(db.stat(ms[*f].entry))) {
            *f = i;
        }
    }
    QStringList ordered;
    for (const auto& g : db.groups()) {
        if (bestByGroup.contains(g.id))
            ordered << g.id;
    }
    for (const QString& g : groupOrder) {
        if (!ordered.contains(g))
            ordered << g;
    }

    ParsedMod mod;
    mod.raw = raw;
    mod.modType = first.modType;
    mod.tier = first.tier;

    bool localChosen = false;
    for (const QString& g : ordered) {
        const StatMatch& m = ms[bestByGroup.value(g)];
        const StatEntry& e = db.stat(m.entry);
        // 고정/제작 등 접미가 있으면 해당 그룹만 쓰는 게 맞지만, 원본처럼 후보는 다 보여주고 선택만 맞춤
        ModCandidate c;
        c.entry = m.entry;
        c.group = e.group;
        c.label = db.groupLabel(e.group);
        c.id = e.id;
        c.option = e.option;
        if (e.option.isUndefined() || e.option.isNull()) {
            const int score = scopeScore(e);
            for (const StatMatch& o : ms) {
                const StatEntry& oe = db.stat(o.entry);
                if (o.entry == m.entry || oe.group != e.group || oe.text != e.text || scopeScore(oe) != score ||
                    !(oe.option.isUndefined() || oe.option.isNull()))
                    continue;
                if (c.anyIds.isEmpty())
                    c.anyIds << e.id;
                if (!c.anyIds.contains(oe.id))
                    c.anyIds << oe.id;
            }
        }
        mod.cands.push_back(c);
        if (e.scope == QStringLiteral("local"))
            localChosen = localChosen || localFits(e);
    }

    // 기준 후보: 접미 그룹 > explicit > pseudo 아닌 첫 후보
    int primary = -1;
    auto findGroup = [&](const QString& g) {
        for (int i = 0; i < mod.cands.size(); ++i) {
            if (mod.cands[i].group == g)
                return i;
        }
        return -1;
    };
    if (!mod.modType.isEmpty())
        primary = findGroup(mod.modType);
    if (primary < 0)
        primary = findGroup(QStringLiteral("explicit"));
    if (primary < 0) {
        for (int i = 0; i < mod.cands.size(); ++i) {
            if (mod.cands[i].group != QStringLiteral("pseudo")) {
                primary = i;
                break;
            }
        }
    }
    if (primary < 0)
        primary = 0;

    const StatEntry& pe = db.stat(mod.cands[primary].entry);
    QVector<double> values;
    QVector<int> hashIdx;
    for (const auto& m : ms) {
        if (m.entry == mod.cands[primary].entry) {
            values = m.values;
            hashIdx = m.hashIdx;
            break;
        }
    }
    mod.statKey = pe.key;
    // 좋은 방향: 매처 데이터 > 원본 역방향 목록 > 높을수록 좋음
    if (const auto b = md.betterOf(pe.key))
        mod.better = *b;
    else
        mod.better = m_kw.isReverse(pe.key) ? -1 : 1;

    // pseudo 후보 추가
    if (findGroup(QStringLiteral("pseudo")) < 0) {
        QString pk = m_kw.pseudoFor(pe.key);
        if (!pk.isEmpty()) {
            static const QRegularExpression addsRe(QStringLiteral("^pseudo_adds_[a-z]+_damage$"));
            if (it.isWeapon && addsRe.match(pk).hasMatch())
                pk += QStringLiteral("_to_attacks");
            const int pi = db.findStat(QStringLiteral("pseudo.") + pk);
            if (pi >= 0) {
                ModCandidate c;
                c.entry = pi;
                c.group = QStringLiteral("pseudo");
                c.label = db.groupLabel(c.group);
                c.id = db.stat(pi).id;
                mod.cands.prepend(c);
                ++primary;
            }
        }
    }

    // 선택
    if (mod.cands.size() == 1) {
        mod.selected = 0;
    } else {
        const bool hasPseudo = findGroup(QStringLiteral("pseudo")) >= 0;
        int sel = -1;
        // 분열 옵션은 분열 그룹이 먼저 (유사로 바꾸면 분열 조건이 빠져서 분열 안 된 매물까지 섞임)
        if (mod.modType == QStringLiteral("fractured"))
            sel = findGroup(QStringLiteral("fractured"));
        // PoE2 훼손 옵션은 수정 가능한 아이템이면 일반(explicit) id 로 검색 (EE2).
        if (mod.modType == QStringLiteral("desecrated")) {
            if (!it.corrupted && !it.mirrored && !it.sanctified)
                sel = findGroup(QStringLiteral("explicit"));
            if (sel < 0)
                sel = findGroup(mod.modType);
        }
        if (sel < 0 && !localChosen && opt.autoSelectPseudo && hasPseudo)
            sel = findGroup(QStringLiteral("pseudo"));
        if (sel < 0 && !mod.modType.isEmpty())
            sel = findGroup(mod.modType);
        if (sel < 0)
            sel = findGroup(QStringLiteral("explicit"));
        if (sel < 0)
            sel = findGroup(QStringLiteral("fractured"));
        mod.selected = sel < 0 ? primary : sel;
    }

    // 값
    if (!pe.option.isUndefined() && !pe.option.isNull()) {
        mod.optionStat = true;
        mod.checked = true;
        if (optionStatSeen)
            *optionStatSeen = true;
    } else if (!values.isEmpty()) {
        // 고급 설명 범위 (줄의 n번째 숫자 -> 범위)
        const QVector<text::NumRange> ranges = rangeSrc.isEmpty() ? QVector<text::NumRange>() : text::numberRanges(rangeSrc);
        auto rangeAt = [&](int k) -> const text::NumRange* {
            if (k < 0 || k >= hashIdx.size())
                return nullptr;
            const int ti = hashIdx[k];
            return ti >= 0 && ti < ranges.size() && ranges[ti].has ? &ranges[ti] : nullptr;
        };
        static const QRegularExpression rangeRe(QStringLiteral("#\\s*(?:to|~|-)\\s*#"));
        if (values.size() >= 2 && rangeRe.match(pe.text).hasMatch()) {
            // "# to #" / "#~#" 범위형은 평균
            mod.value = std::trunc((values[0] + values[1]) / 2.0 * 10.0) / 10.0;
            const auto* a = rangeAt(0);
            const auto* b = rangeAt(1);
            if (a && b) {
                mod.rollLo = (a->lo + b->lo) / 2.0;
                mod.rollHi = (a->hi + b->hi) / 2.0;
            }
        } else {
            // 첫 번째 # 이 검색 값 (나머지 #은 원본처럼 max 로 쓰지 않음 - 다른 의미의 수치라서)
            mod.value = values[0];
            if (const auto* a = rangeAt(0)) {
                // 매처 negate 로 부호가 뒤집힌 경우 범위도 뒤집음
                const bool neg = values[0] < 0 && a->lo >= 0;
                mod.rollLo = neg ? -a->hi : a->lo;
                mod.rollHi = neg ? -a->lo : a->hi;
            }
        }
        if (mod.value && mod.rollLo && mod.rollHi) {
            const double lo = *mod.rollLo, hi = *mod.rollHi;
            double pct = hi > lo ? (*mod.value - lo) / (hi - lo) * 100.0 : 100.0;
            pct = qBound(0.0, pct, 100.0);
            mod.rollPct = mod.better < 0 ? 100.0 - pct : pct;
        }
    }

    QString t = pe.text;
    t.replace(QLatin1Char('\n'), QStringLiteral(" / "));
    mod.text = (mod.tier > 0 ? QStringLiteral("T%1 ").arg(mod.tier) : QString()) + t;

    mod.color = colorForType(mod.modType);
    if (mod.color.isEmpty() && mod.modType.isEmpty()) {
        const QString& sg = mod.cands[mod.selected].group;
        if (sg != QStringLiteral("explicit") && sg != QStringLiteral("pseudo"))
            mod.color = QStringLiteral("ambiguous");
    }

    mod.resistance = m_kw.isResistance(pe.key) && mod.modType != QStringLiteral("fractured") &&
                     mod.modType != QStringLiteral("desecrated");
    mod.totalRes = mod.resistance && opt.autoCheckTotalRes;
    mod.lockedOff = m_kw.isDisabled(pe.key);
    if (mod.lockedOff)
        mod.checked = false;

    return mod;
}

// 용병 소환장 (PoE1): "빌드: X" 줄로 빌드별 type 을 찾고, 기술 블록(첫 줄 기술, 나머지 "보조 (등급: N)")을
// 용병 stat 으로. 보조 기술 1·2등급은 같은 계열의 그 등급 이상 아무거나(anyOf), 3등급은 그 id 하나
void ItemParser::parseWarrant(ParsedItem& it, const QVector<QStringList>& sections, const TradeDb& db) const
{
    static const QString kGroup = QStringLiteral("mercenary");
    if (it.game != Game::Poe1 || !db.hasGroup(kGroup))
        return;
    int buildSection = -1;
    for (int s = 1; s < sections.size() && buildSection < 0; ++s) {
        for (const QString& l : sections[s]) {
            const int c = l.indexOf(QStringLiteral(": "));
            if (c <= 0)
                continue;
            for (int i : db.itemsByText(it.type + QStringLiteral(" (") + l.mid(c + 2) + QStringLiteral(")"))) {
                const ItemEntry& e = db.item(i);
                if (e.disc == QStringLiteral("mercenary_warrant")) {
                    it.type = e.type; // 빌드 id (언어 무관, 검색용)
                    it.disc = e.disc;
                    it.rawType = e.text; // 표시용: 용병 소환장 (사혈자)
                    buildSection = s;
                    break;
                }
            }
            if (buildSection >= 0)
                break;
        }
    }
    if (buildSection < 0)
        return;
    it.isWarrant = true;
    it.detail = false;
    it.exchangeId.clear();
    static const QRegularExpression levelRe(QStringLiteral("^(?:용병 레벨|Mercenary Level): (\\d+)$"));
    for (const QString& l : sections[buildSection]) {
        const auto lv = levelRe.match(l);
        if (lv.hasMatch())
            it.mercenaryLevel = lv.captured(1).toInt();
    }

    // 보조 기술 stat 문구: "[하위|상위 ]이름 (N등급)" / "[Lesser|Greater ]Name (Tier N)"
    static const QRegularExpression supRe(
        QStringLiteral("^(?:(?:하위|상위|Lesser|Greater) )?(.*) \\((?:(\\d)등급|Tier (\\d))\\)$"));
    // 아이템 문구: "이름 (등급: N)" / "Name (Tier: N)"
    static const QRegularExpression lineRe(QStringLiteral("^(.*?)\\s*\\((?:등급|Tier):\\s*(\\d)\\)$"));
    QHash<QString, QVector<int>> byText;
    QHash<QString, QVector<QPair<int, int>>> family; // 계열 -> (등급, stat 인덱스)
    for (int i = 0; i < db.statCount(); ++i) {
        const StatEntry& e = db.stat(i);
        if (e.group != kGroup)
            continue;
        byText[e.text].push_back(i);
        if (e.id.startsWith(QStringLiteral("mercenary.support_"))) {
            const auto m = supRe.match(e.text);
            if (m.hasMatch())
                family[m.captured(1)].push_back({(m.captured(2) + m.captured(3)).toInt(), i});
        }
    }
    const QString label = db.groupLabel(kGroup);
    const bool ko = it.lang == Lang::Ko;

    for (int s = buildSection + 1; s < sections.size(); ++s) {
        const QStringList& sec = sections[s];
        if (sec.isEmpty())
            continue;
        bool hasSupport = false;
        for (int i = 1; i < sec.size(); ++i)
            hasSupport = hasSupport || lineRe.match(sec[i]).hasMatch();
        // 기술로 못 찾고 보조 기술 줄도 없으면 설명문
        if (byText.value(sec[0]).isEmpty() && !hasSupport)
            continue;
        for (int i = 0; i < sec.size(); ++i) {
            const QString& l = sec[i];
            ParsedMod m;
            m.raw = l;
            m.text = l;
            m.shown = l;
            const auto lm = i > 0 ? lineRe.match(l) : QRegularExpressionMatch();
            if (lm.hasMatch()) {
                m.tier = lm.captured(2).toInt();
                m.text = ko ? QStringLiteral("%1 (%2등급)").arg(lm.captured(1)).arg(m.tier)
                            : QStringLiteral("%1 (Tier %2)").arg(lm.captured(1)).arg(m.tier);
                m.shown = QStringLiteral("└ ") + lm.captured(1);
            }
            const QVector<int> idx = byText.value(m.text);
            if (idx.isEmpty()) {
                m.unmatched = true;
                m.lockedOff = true;
                it.mods.push_back(m);
                continue;
            }
            const StatEntry& e = db.stat(idx[0]);
            m.cands.push_back({idx[0], kGroup, label, e.id, QJsonValue()});
            m.statKey = e.id.section(QLatin1Char('.'), 1);
            m.optionStat = true;
            m.rangeLocked = true;
            // 기본은 기술만 (사용자 결정). 보조 기술까지 다 요구하면 같은 용병이 거의 없어 매물이 0 에 가까움
            m.checked = m.tier == 0;
            for (int k : idx)
                m.exactIds << db.stat(k).id;
            m.exactIds.removeDuplicates();
            if (m.tier > 0) {
                m.anyOf = m.exactIds;
                const auto fm = supRe.match(m.text);
                if (fm.hasMatch()) {
                    for (const auto& [t, k] : family.value(fm.captured(1))) {
                        if (t >= m.tier)
                            m.anyOf << db.stat(k).id;
                    }
                }
                m.anyOf.removeDuplicates();
            }
            it.mods.push_back(m);
        }
    }
}

std::optional<ParsedItem> ItemParser::parse(const QString& input, Game game, const ParseOptions& opt,
                                            QString* error) const
{
    auto fail = [&](const QString& e) -> std::optional<ParsedItem> {
        if (error)
            *error = e;
        return std::nullopt;
    };

    QString textIn = input;
    textIn.remove(QLatin1Char('\r'));
    QStringList allLines = textIn.trimmed().split(QLatin1Char('\n'));
    for (QString& l : allLines)
        l = l.trimmed();
    if (allLines.size() < 3)
        return fail(QStringLiteral("not an item"));

    ParsedItem it;
    it.game = game;
    const bool hasClass = m_kw.detectLang(allLines[0], &it.lang, &it.itemClass);
    if (!hasClass && (game != Game::Poe2 || !isGemHeader(allLines[0], &it.lang)))
        return fail(QStringLiteral("not an item"));
    if (!hasClass)
        it.itemClass = it.lang == Lang::Ko ? QStringLiteral("메타 젬") : QStringLiteral("Meta Gems");
    const Lang L = it.lang;

    const GameDb& gdb = m_dbs[gi(game)];
    const TradeDb& db = gdb[L];
    const MatcherDb& md = gdb.matchers[li(L)];
    if (!db.isLoaded())
        return fail(QStringLiteral("data not loaded"));

    // 요구 사항 미달 경고 ("아이템 착용 불가. 아이템 효과 미적용"): 희귀도 아래 따로 한 섹션을 차지해 이름/베이스를
    // 다음 섹션으로 밀어냄. 경고 줄과 바로 뒤 구분선을 빼서 이름이 헤더에 오게 함
    {
        QStringList unusable = m_kw.kw(QStringLiteral("unusable")).t[li(L)];
        unusable << (L == Lang::Ko ? QStringLiteral("아이템 착용 불가. 아이템 효과 미적용")
                                   : QStringLiteral("You cannot use this item. Its stats will be ignored"));
        for (int i = 1; i < allLines.size(); ++i) {
            if (allLines[i] == kSep)
                break; // 헤더 안에서만
            if (unusable.contains(allLines[i])) {
                allLines.removeAt(i);
                if (i < allLines.size() && allLines[i] == kSep)
                    allLines.removeAt(i);
                break;
            }
        }
    }

    // 섹션 분리
    QVector<QStringList> sections(1);
    for (const QString& l : allLines) {
        if (l == kSep)
            sections.push_back({});
        else
            sections.back() << l;
    }

    // ---- 헤더
    const QStringList& head = sections[0];
    QStringList nameLines;
    for (int i = hasClass ? 1 : 0; i < head.size(); ++i) {
        const QString& l = head[i];
        bool isRarity = false;
        for (const QString& k : m_kw.kw(QStringLiteral("rarity")).t[li(L)]) {
            const QString p = k + QStringLiteral(": ");
            if (l.startsWith(p)) {
                it.rarityText = l.mid(p.size()).trimmed();
                it.rarityId = m_kw.rarityId(L, it.rarityText);
                isRarity = true;
                break;
            }
        }
        if (!isRarity && !l.isEmpty())
            nameLines << text::stripSetTags(l);
    }
    if (nameLines.size() >= 2) {
        it.rawName = nameLines[0];
        it.rawType = nameLines[1];
    } else if (!nameLines.isEmpty()) {
        it.rawType = nameLines[0];
    }

    // ---- 속성 / 플래그
    const QStringList propKeys = {
        QStringLiteral("quality"),          QStringLiteral("level"),           QStringLiteral("item_level"),
        QStringLiteral("talisman_tier"),    QStringLiteral("map_tier"),        QStringLiteral("sockets"),
        QStringLiteral("heist_target"),     QStringLiteral("ultimatum_challenge"), QStringLiteral("ultimatum_reward"),
        QStringLiteral("monster_genus"),    QStringLiteral("monster_group"),   QStringLiteral("physical_damage"),
        QStringLiteral("elemental_damage"), QStringLiteral("chaos_damage"),    QStringLiteral("attacks_per_second"),
        QStringLiteral("stack_size"),       QStringLiteral("armour"),          QStringLiteral("evasion"),
        QStringLiteral("energy_shield"),    QStringLiteral("ward"),            QStringLiteral("block"),
        QStringLiteral("spirit"),           QStringLiteral("monster_level"),   QStringLiteral("map_iiq"),
        QStringLiteral("map_iir"),          QStringLiteral("map_packsize"),    QStringLiteral("map_bonus")};
    QHash<QString, QString> keyOf; // 실제 텍스트 -> 키
    for (const QString& k : propKeys) {
        for (const QString& s : m_kw.kw(k).t[li(L)])
            keyOf.insert(s, k);
    }
    QHash<QString, QString> props;
    QHash<QString, QStringList> multiProps; // 원소 피해처럼 여러 줄
    QSet<QString> flags;
    int modStartSection = -1;
    const QStringList reqWords = m_kw.kw(QStringLiteral("requirements")).t[li(L)];

    for (int s = 1; s < sections.size(); ++s) {
        const QStringList& sec = sections[s];
        if (sec.isEmpty())
            continue;
        bool reqSection = false;
        for (const QString& r : reqWords) {
            if (sec.first() == r + QLatin1Char(':'))
                reqSection = true;
        }
        for (const QString& l : sec) {
            const QString f = m_kw.flagOf(L, l);
            if (!f.isEmpty()) {
                flags.insert(f);
                continue;
            }
            if (reqSection)
                continue;
            const int c = l.indexOf(QStringLiteral(": "));
            if (c <= 0)
                continue;
            const QString k = keyOf.value(l.left(c));
            if (k.isEmpty())
                continue;
            const QString v = l.mid(c + 2).trimmed();
            multiProps[k] << v;
            if (!props.contains(k))
                props.insert(k, v);
            if ((k == QStringLiteral("item_level") || k == QStringLiteral("ultimatum_challenge")) && modStartSection < 0)
                modStartSection = s + 1;
        }
    }

    it.twiceCorrupted = flags.contains(QStringLiteral("twice_corrupted"));
    it.corrupted = it.twiceCorrupted || flags.contains(QStringLiteral("corrupted"));
    it.sanctified = game == Game::Poe2 && flags.contains(QStringLiteral("sanctified"));
    it.unidentified = flags.contains(QStringLiteral("unidentified"));
    it.mirrored = flags.contains(QStringLiteral("mirrored"));
    it.split = flags.contains(QStringLiteral("split"));
    it.imbued = flags.contains(QStringLiteral("imbued"));
    it.fractured = flags.contains(QStringLiteral("fractured_item"));
    it.synthesised = flags.contains(QStringLiteral("synthesised_item"));
    // 반짝이 버전 고유: "반짝이 버전 고유 아이템 (천공의 금빛)" / "Foil Unique (Celestial Gold)" (괄호 안 변화형은 여러 가지)
    for (const QString& l : allLines) {
        const QString t = l.trimmed();
        if (t.startsWith(QStringLiteral("반짝이 버전 고유 아이템")) || t.startsWith(QStringLiteral("Foil Unique"))) {
            it.foil = true;
            break;
        }
    }
    it.searing = flags.contains(QStringLiteral("searing_item"));
    it.tangled = flags.contains(QStringLiteral("tangled_item"));
    const auto& infl = m_kw.influences();
    for (int i = 0; i < infl.size(); ++i) {
        if (flags.contains(infl[i].flag))
            it.influences << i;
    }

    auto propInt = [&](const QString& k) {
        const QString d = text::digitsOnly(props.value(k));
        return d.isEmpty() ? -1 : d.toInt();
    };
    it.quality = propInt(QStringLiteral("quality"));
    it.itemLevel = propInt(QStringLiteral("item_level"));
    it.level = propInt(QStringLiteral("level"));
    it.mapTier = propInt(QStringLiteral("map_tier"));
    {
        double st = 0;
        if (text::firstNumber(props.value(QStringLiteral("stack_size")), &st))
            it.stackSize = static_cast<int>(st);
    }
    for (const QString& m : m_kw.kw(QStringLiteral("max")).t[li(L)]) {
        if (props.value(QStringLiteral("level")).contains(QStringLiteral("(") + m))
            it.levelMax = true;
    }

    // ---- 이름 / 베이스 정규화
    QString type = it.rawType;
    QString name = it.rawName;
    auto stripPrefix = [&](QString& s, const QString& key) {
        for (const QString& p : m_kw.kw(key).t[li(L)]) {
            if (s.startsWith(p + QLatin1Char(' '))) {
                s = s.mid(p.size() + 1);
                return true;
            }
        }
        return false;
    };

    if (it.rarityId == QStringLiteral("normal") || it.unidentified)
        stripPrefix(type, QStringLiteral("superior"));
    if (it.synthesised)
        stripPrefix(type, QStringLiteral("synthesised"));
    if (stripPrefix(type, QStringLiteral("blight_ravaged")))
        it.blightRavaged = true;
    else if (stripPrefix(type, QStringLiteral("blighted")))
        it.blighted = true;
    if (it.rarityId == QStringLiteral("unique") && stripPrefix(name, QStringLiteral("foulborn")))
        it.foulborn = true;
    // 새 지도 체계: 베이스가 "지도 (16등급)" / "Map (Tier 16)" -> 등급은 이름에서, 베이스는 "지도"
    // (PoE2 경로석처럼 등급별 베이스가 거래소 목록에 따로 있으면 이름은 그대로 둠)
    {
        static const QRegularExpression tierInType(
            QStringLiteral("^(.*?)\\s*\\((?:Tier\\s*(\\d+)|(\\d+)\\s*등급)\\)$"));
        const auto tm = tierInType.match(type);
        if (tm.hasMatch()) {
            if (it.mapTier <= 0)
                it.mapTier = (tm.captured(2).isEmpty() ? tm.captured(3) : tm.captured(2)).toInt();
            if (!db.hasType(type) && db.hasType(tm.captured(1)))
                type = tm.captured(1);
        }
    }

    if (it.rarityId == QStringLiteral("gem")) {
        const QStringList vaalWords = m_kw.kw(QStringLiteral("vaal")).t[li(L)];
        auto isVaalName = [&](const QString& s) {
            for (const QString& v : vaalWords) {
                if (s.startsWith(v + QLatin1Char(' ')))
                    return true;
            }
            return false;
        };
        // 변형 젬: items 의 text 가 이름, type + disc 로 검색
        for (int i : db.itemsByText(type)) {
            const ItemEntry& e = db.item(i);
            if (!e.disc.isEmpty()) {
                it.disc = e.disc;
                it.transfigured = true;
                type = e.type;
                break;
            }
        }
        // 바알 젬: 헤더는 기본 젬("가속"/"Arc of Oscillating"), 바알 스킬 이름("바알 가속"/"Vaal Arc")은 뒤쪽 한 줄 섹션.
        // 거래소에 같은 구분자(변형 젬이면 alt_x 등, 아니면 없음)의 바알 젬이 있을 때만 바꿈
        if (!isVaalName(type)) {
            for (int s = 1; s < sections.size() && !isVaalName(type); ++s) {
                const QStringList& sec = sections[s];
                if (sec.size() != 1 || !isVaalName(sec.first()))
                    continue;
                for (const QVector<int>& cands : {db.itemsByType(sec.first()), db.itemsByText(sec.first())}) {
                    for (int i : cands) {
                        const ItemEntry& e = db.item(i);
                        if (e.disc == it.disc && isVaalName(e.type)) {
                            type = e.type;
                            break;
                        }
                    }
                    if (isVaalName(type))
                        break;
                }
            }
        }
        it.vaalGem = isVaalName(type);
    }

    if (!db.hasType(type)) {
        const QString base = findBaseInName(db, type);
        if (!base.isEmpty())
            type = base;
    }
    it.type = type;
    it.name = it.rarityId == QStringLiteral("unique") ? name : QString();
    // 같은 이름 베이스가 여러 개면 거래소는 구분자가 있어야 찾음 (새 지도 "지도" + map 등)
    if (it.disc.isEmpty()) {
        for (int i : db.itemsByType(type)) {
            const ItemEntry& e = db.item(i);
            if (!e.disc.isEmpty() && e.text == e.type && e.name.isEmpty() && !e.unique) { // 변형 젬처럼 이름이 따로 있는 건 제외
                it.disc = e.disc;
                break;
            }
        }
    }

    // ---- 카테고리 / 종류
    if (!props.value(QStringLiteral("monster_genus")).isEmpty() && !props.value(QStringLiteral("monster_group")).isEmpty()) {
        it.isBeast = true;
        it.category = QStringLiteral("monster.beast");
    } else if (!hasClass) {
        it.category = QStringLiteral("gem.metagem");
    } else {
        it.category = resolveCategory(it, db);
    }
    if (it.category.isEmpty()) {
        if (it.rarityId == QStringLiteral("gem"))
            it.category = QStringLiteral("gem");
        else if (it.rarityId == QStringLiteral("currency"))
            it.category = QStringLiteral("currency");
        else if (it.rarityId == QStringLiteral("card"))
            it.category = QStringLiteral("card");
    }
    it.top = it.category.section(QLatin1Char('.'), 0, 0);
    if (it.top == QStringLiteral("jewel") && game == Game::Poe1 &&
        (type.contains(QStringLiteral("Cluster Jewel")) || type.contains(QStringLiteral("군 주얼"))))
        it.category = QStringLiteral("jewel.cluster");

    it.isGem = it.rarityId == QStringLiteral("gem") || it.top == QStringLiteral("gem");
    it.isCurrency = it.rarityId == QStringLiteral("currency");
    it.isCard = it.rarityId == QStringLiteral("card") || it.top == QStringLiteral("card");
    it.isMapFragment = it.category == QStringLiteral("map.fragment");
    it.isWaystone = it.category == QStringLiteral("map.waystone");
    it.isMap = (it.category == QStringLiteral("map") || it.isWaystone) && it.mapTier > 0;
    it.isGear = it.top == QStringLiteral("weapon") || it.top == QStringLiteral("armour") ||
                it.top == QStringLiteral("accessory");
    it.isWeapon = it.top == QStringLiteral("weapon");
    it.isJewel = it.top == QStringLiteral("jewel");
    it.isFlask = it.top == QStringLiteral("flask") || it.top == QStringLiteral("tincture");
    it.isHeist = props.contains(QStringLiteral("heist_target")) || it.top == QStringLiteral("heistmission");
    it.isUltimatum = props.contains(QStringLiteral("ultimatum_challenge"));
    it.detail = it.isGem || it.isMapFragment || (it.isCurrency && !it.isUltimatum) || it.isCard;
    parseWarrant(it, sections, db);

    if (const StaticEntry* se = db.staticByText(it.rawType.isEmpty() ? type : it.rawType))
        it.exchangeId = se->id;
    else if (const StaticEntry* se2 = db.staticByText(type))
        it.exchangeId = se2->id;
    if (it.isGear || it.rarityId == QStringLiteral("unique") || it.rarityId == QStringLiteral("rare"))
        it.exchangeId.clear();

    // ---- 옵션 줄
    bool optionStatSeen = false;
    int prefixes = 0, suffixes = 0;
    if (modStartSection > 0 && !it.detail && !it.isWarrant) {
        static const QRegularExpression suffixRe(QStringLiteral("\\s\\(([a-z]+)\\)$"));
        static const QRegularExpression headerRe(QStringLiteral("^\\{\\s*(.*?)\\s*\\}$"));
        QStringList tierWords = m_kw.kw(QStringLiteral("option_tier")).t[li(L)];
        QString tierPat;
        for (const QString& w : tierWords)
            tierPat += (tierPat.isEmpty() ? QString() : QStringLiteral("|")) + QRegularExpression::escape(w);
        const QRegularExpression tierRe(QStringLiteral("\\((?:%1):\\s*(\\d+)\\)").arg(tierPat));

        for (int s = modStartSection; s < sections.size(); ++s) {
            QVector<CleanLine> cl;
            QString hdrType;
            QString hdrAffix;
            int hdrTier = 0;
            for (const QString& l : sections[s]) {
                if (l.isEmpty())
                    continue;
                const auto hm = headerRe.match(l);
                if (hm.hasMatch()) {
                    it.advanced = true;
                    const QString h = hm.captured(1);
                    hdrTier = 0;
                    const auto tm = tierRe.match(h);
                    if (tm.hasMatch())
                        hdrTier = tm.captured(1).toInt();
                    const QString kind = h.section(QLatin1Char('"'), 0, 0).section(QChar(0x2014), 0, 0);
                    hdrAffix = kind.contains(QStringLiteral("Prefix")) || kind.contains(QStringLiteral("접두어"))
                                    ? QStringLiteral("prefix")
                                    : (kind.contains(QStringLiteral("Suffix")) || kind.contains(QStringLiteral("접미어"))
                                           ? QStringLiteral("suffix")
                                           : QString());
                    if (kind.contains(QStringLiteral("Implicit")) || kind.contains(QStringLiteral("고정")))
                        hdrType = QStringLiteral("implicit");
                    else if (kind.contains(QStringLiteral("Crafted")) || kind.contains(QStringLiteral("제작")))
                        hdrType = QStringLiteral("crafted");
                    else if (kind.contains(QStringLiteral("Enchant")) || kind.contains(QStringLiteral("인챈트")))
                        hdrType = QStringLiteral("enchant");
                    else if (kind.contains(QStringLiteral("Fractured")) || kind.contains(QStringLiteral("분열")))
                        hdrType = QStringLiteral("fractured");
                    else if (kind.contains(QStringLiteral("Desecrated")) || kind.contains(QStringLiteral("훼손")))
                        hdrType = QStringLiteral("desecrated");
                    else
                        hdrType.clear();
                    // 혼합 옵션이나 검색 불가 옵션도 머리줄 하나당 한 칸
                    if (hdrType != QStringLiteral("implicit") && hdrType != QStringLiteral("enchant")) {
                        prefixes += hdrAffix == QStringLiteral("prefix");
                        suffixes += hdrAffix == QStringLiteral("suffix");
                    }
                    continue;
                }
                if (!m_kw.flagOf(L, l).isEmpty())
                    continue;
                if (l.startsWith(QLatin1Char('(')) && l.endsWith(QLatin1Char(')')))
                    continue; // 설명 문구
                const int c = l.indexOf(QStringLiteral(": "));
                if (c > 0 && keyOf.contains(l.left(c)))
                    continue;

                CleanLine x;
                x.raw = l;
                QString t = l;
                const auto sm = suffixRe.match(t);
                if (sm.hasMatch()) {
                    const QString g = sm.captured(1);
                    if (db.hasGroup(g) || g == QStringLiteral("implicit") || g == QStringLiteral("crafted") ||
                        g == QStringLiteral("enchant") || g == QStringLiteral("fractured")) {
                        x.modType = g;
                        t = t.left(sm.capturedStart(0));
                    }
                }
                if (x.modType.isEmpty())
                    x.modType = hdrType;
                x.tier = hdrTier;
                x.affix = hdrAffix;
                // 고급 복사에서 이름 일부가 "(...)" 로 줄어 나오는 경우 ("지도에 바란의 시타델(...) 등장")
                // 허무의 산물처럼 핵심노드 이름 뒤에 빈 괄호가 붙기도 함.
                if (t.contains(QStringLiteral("(...)")) || t.contains(QStringLiteral("()")))
                    t = t.remove(QStringLiteral("(...)")).remove(QStringLiteral("()")).simplified();
                const QString withRanges = text::stripDashSuffix(t).trimmed();
                t = text::stripAdvancedRanges(withRanges).trimmed();
                x.display = t;
                const QString al = m_kw.alias(L, t);
                x.text = al.isEmpty() ? t : al;
                x.rangeSrc = al.isEmpty() ? withRanges : QString();
                cl.push_back(x);
            }

            QStringList texts;
            for (const auto& x : cl)
                texts << x.text;
            // 섹션 안에 매칭된 옵션이 하나라도 있어야 못 찾은 줄도 옵션으로 취급 (설명문/메모 섹션 제외)
            QVector<ParsedMod> secMods;
            int matched = 0;
            for (int i = 0; i < cl.size();) {
                int consumed = 0;
                QVector<StatMatch> ms = db.match(texts, i, &consumed);
                if (ms.isEmpty() && md.isLoaded()) {
                    // 매처: 숫자 없는 100% 문구, "감소" 표기 등 게임 문구 -> 거래소 stat
                    const QVector<MatcherHit> hits = md.match(texts, i, &consumed);
                    if (!hits.isEmpty()) {
                        const MatcherHit& h = hits.first();
                        const MatcherStat& st = md.stat(h.stat);
                        QVector<double> vals = h.values;
                        if (st.inverted) {
                            for (double& v : vals)
                                v = -v;
                        }
                        for (const auto& grp : st.ids) {
                            for (const QString& id : grp.second) {
                                const int e = db.findStat(id);
                                if (e >= 0) {
                                    ms.push_back({e, vals, h.hashIdx});
                                    break;
                                }
                            }
                        }
                    }
                }
                if (ms.isEmpty() && L == Lang::En && !texts[i].contains(QRegularExpression(QStringLiteral("\\d")))) {
                    // "Blind Enemies on Hit" 처럼 100% 라 숫자가 빠진 줄 -> "#% chance to ..."
                    QStringList t2 = texts;
                    t2[i] = QStringLiteral("100% chance to ") + texts[i];
                    ms = db.match(t2, i, &consumed);
                }
                if (ms.isEmpty() || consumed <= 0) {
                    it.unmatched << cl[i].raw;
                    ParsedMod u;
                    u.raw = cl[i].raw;
                    u.text = cl[i].text;
                    u.modType = cl[i].modType;
                    u.tier = cl[i].tier;
                    u.affix = cl[i].affix;
                    u.shown = cl[i].display;
                    u.unmatched = true;
                    u.lockedOff = true;
                    u.color = colorForType(u.modType);
                    secMods.push_back(u);
                    ++i;
                    continue;
                }
                QStringList raws, rsrc, shown;
                bool rangesOk = true;
                for (int k = i; k < i + consumed; ++k) {
                    raws << cl[k].raw;
                    rsrc << cl[k].rangeSrc;
                    shown << cl[k].display;
                    rangesOk = rangesOk && !cl[k].rangeSrc.isEmpty();
                }
                secMods.push_back(buildMod(it, db, md, ms, cl[i], raws.join(QLatin1Char('\n')),
                                           rangesOk ? rsrc.join(QLatin1Char('\n')) : QString(), opt, &optionStatSeen));
                secMods.back().shown = shown.join(QStringLiteral(" / "));
                secMods.back().affix = cl[i].affix;
                ++matched;
                i += consumed;
            }
            for (const ParsedMod& m : secMods) {
                if (!m.unmatched || matched > 0)
                    it.mods.push_back(m);
            }
        }
    }
    if (it.advanced && (it.isGear || it.isJewel) && !it.unidentified && !it.corrupted && !it.mirrored) {
        int limit = 0;
        if (it.rarityId == QStringLiteral("magic"))
            limit = 1;
        else if (it.rarityId == QStringLiteral("rare"))
            limit = it.isJewel ? 2 : 3;
        if (limit > 0) {
            int prefixLimit = limit, suffixLimit = limit;
            // 강탈 반지나 PoE2 제작 주얼처럼 개수 상한을 바꾸는 옵션
            for (const ParsedMod& mod : it.mods) {
                if (mod.statKey == QStringLiteral("stat_3182714256") && mod.value)
                    prefixLimit += qRound(*mod.value);
                else if (mod.statKey == QStringLiteral("stat_718638445") && mod.value)
                    suffixLimit += qRound(*mod.value);
            }
            if (prefixes <= qMax(0, prefixLimit) && suffixes <= qMax(0, suffixLimit)) {
                it.emptyPrefixes = qMax(0, prefixLimit) - prefixes;
                it.emptySuffixes = qMax(0, suffixLimit) - suffixes;
            }
        }
    }
    // 성단 주얼: 인챈트(옵션형)가 있으면 패시브 개수 줄도 자동 체크 (원본 동작)
    if (optionStatSeen) {
        for (auto& m : it.mods) {
            if (!m.unmatched) {
                if (!m.lockedOff)
                    m.checked = true;
                break;
            }
        }
    }

    // ---- 설명 텍스트
    if (it.detail) {
        QStringList out;
        const QStringList unstack = m_kw.kw(QStringLiteral("unstack")).t[li(L)];
        for (int s = 1; s < sections.size(); ++s) {
            for (const QString& l : sections[s]) {
                if (l.isEmpty())
                    continue;
                bool skip = false;
                for (const QString& u : unstack)
                    skip = skip || l.startsWith(u);
                if (!skip)
                    out << text::stripMarkup(l);
            }
            if (out.size() > 14)
                break;
        }
        it.detailText = out.join(QLatin1Char('\n'));
    }

    // ---- 소켓
    const QString sock = props.value(QStringLiteral("sockets")).trimmed();
    if (!sock.isEmpty()) {
        int total = 0, maxLink = 0;
        for (const QString& grp : sock.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
            const int n = grp.split(QLatin1Char('-'), Qt::SkipEmptyParts).size();
            total += n;
            maxLink = qMax(maxLink, n);
        }
        it.sockets = total;
        it.links = (game == Game::Poe1 && maxLink >= 2) ? maxLink : -1;
        it.checkSockets = it.links > 4 || (game == Game::Poe2 && it.isGem && total >= 3);
    }

    // ---- 강탈 / 결전
    if (it.isHeist) {
        static const QRegularExpression paren(QStringLiteral("\\(([^()]+)\\)\\s*$"));
        const auto pm = paren.match(props.value(QStringLiteral("heist_target")));
        const QString v = pm.hasMatch() ? pm.captured(1) : props.value(QStringLiteral("heist_target"));
        for (const auto& o : db.filterOptions(QStringLiteral("heist_objective_value"))) {
            if (!o.id.isEmpty() && o.text == v)
                it.heistValue = o.id;
        }
        it.checkLevel = true;
    }
    if (it.isUltimatum) {
        const QString r = props.value(QStringLiteral("ultimatum_reward"));
        for (const auto& u : m_kw.ultimatumRewards()) {
            if (u.text.has(L, r))
                it.ultimatumReward = u.id;
        }
        if (it.ultimatumReward.isEmpty() && !r.isEmpty()) {
            it.ultimatumReward = QStringLiteral("ExchangeUnique");
            it.ultimatumOutput = r;
        }
    }

    // ---- 기본 체크값
    if (it.isGem) {
        // 젬 레벨은 최대 레벨일 때만(PoE2 는 19 이상), 품질은 16 이상 (변형 젬은 20)
        it.checkLevel = it.levelMax || (it.game == Game::Poe2 && it.level >= 19);
        it.checkQuality = it.quality >= (it.transfigured ? 20 : 16);
    } else if (it.isMap && !it.isWaystone) {
        it.checkLevel = true;
    }
    if (it.isGear || it.isFlask) {
        const int qmax = it.top == QStringLiteral("accessory") ? 4 : 20;
        it.highlightQuality = it.quality > qmax;
        // 20 넘는 퀄리티(30% 등)는 시세 차이가 커서 기본으로 검색에 넣음
        if (it.top != QStringLiteral("accessory") && it.quality > 20)
            it.checkQuality = true;
    }
    // 타락: auto_select_corrupt 설정이 있으면 그 값, 없으면 아이템 상태 그대로 따름
    //  타락 아님 -> 타락 아닌 매물만 / 한 번 타락 -> 두 번 타락 제외 / 두 번 타락 -> 두 번 타락만
    if (it.isGear || it.isJewel || it.isFlask || it.isGem || it.isMap) {
        if (opt.autoSelectCorrupt == QStringLiteral("yes"))
            it.corruptDefault = 1;
        else if (opt.autoSelectCorrupt == QStringLiteral("no"))
            it.corruptDefault = 2;
        else
            it.corruptDefault = it.corrupted ? 1 : 2;
        if (it.corruptDefault == 1 && it.corrupted)
            it.twiceCorruptDefault = it.twiceCorrupted ? 1 : 2;
    }
    // 삿된 고유: 삿된이면 삿된만, 아니면 삿된 제외 (PoE2 의 같은 필터는 함양된 바알 고유라 건드리지 않음)
    if (it.game == Game::Poe1 && it.rarityId == QStringLiteral("unique") && !it.unidentified)
        it.mutatedDefault = it.foulborn ? 1 : 2;
    if (it.isGear && !it.checkLevel && m_checked && it.itemLevel > 0) {
        QStringList names;
        for (int i : it.influences)
            names << infl[i].name.t[0] << infl[i].name.t[1];
        const int need = m_checked->baseMinLevel(it.type, names);
        if (need > 0 && need <= it.itemLevel) {
            it.checkLevel = true;
            it.highlightLevel = true;
        }
    }
    // PoE1 마법 분열 장비 = 제작 베이스: 아이템 레벨(최소)로 상위 옵션 등급이 갈려서 기본으로 켬
    if (it.game == Game::Poe1 && it.isGear && it.fractured && it.rarityId == QStringLiteral("magic") && it.itemLevel > 0)
        it.checkLevel = true;
    for (const QString& b : opt.autoSelectByType) {
        const QString t = b.trimmed().toLower();
        if (!t.isEmpty() && (t == it.category || t == it.top))
            it.byCategory = true;
    }
    if (it.rarityId == QStringLiteral("unique")) {
        // 반짝이 버전은 일반 고유와 시세가 따로라 반짝이 버전만 (카카오 니미스: 고유 전체 17 = 일반 14 + 반짝이 3)
        it.rarityFilter = it.foil && it.game == Game::Poe1 ? QStringLiteral("uniquefoil") : QStringLiteral("unique");
        if (opt.autoCheckUnique) {
            // 이중 인격처럼 수치는 고정이지만 어떤 옵션이 붙는지가 랜덤인 고유는 고정 롤도 변종 구분에 필요
            const bool randomFixed = m_kw.isKw(QStringLiteral("random_fixed_uniques"), it.lang, it.name);
            for (auto& m : it.mods) {
                // 고급 설명에서 범위가 없는 수치 = 고정 롤 -> 모든 매물이 같으니 검색에서 뺌
                const bool fixedRoll = it.advanced && m.value && !m.rollLo && !m.optionStat && !randomFixed;
                if (!m.lockedOff && m.color.isEmpty() && !fixedRoll)
                    m.checked = true;
            }
        }
    } else if (it.rarityId == QStringLiteral("rare") || it.rarityId == QStringLiteral("magic") ||
               (it.rarityId == QStringLiteral("normal") && it.isFlask)) {
        it.rarityFilter = QStringLiteral("nonunique");
    }

    const double quality = qMax(0, it.quality);
    double qualityFactor = 1;
    // PoE2는 수정할 수 없는 장비의 현재 품질을 사용.
    if (quality < 20 && (game == Game::Poe1 || (!it.corrupted && !it.mirrored && !it.sanctified)))
        qualityFactor = 120.0 / (100.0 + quality);
    bool qualityAffectsPhysical = true;
    bool qualityAffectsDefences = true;
    for (const auto& m : it.mods) {
        if (m.modType != QStringLiteral("enchant"))
            continue;
        if (m.statKey == QStringLiteral("stat_2052525717"))
            qualityAffectsPhysical = false;
        else if (m.statKey == QStringLiteral("stat_2677401098"))
            qualityAffectsDefences = false;
    }
    it.q20Physical = qualityFactor != 1 && qualityAffectsPhysical;
    it.q20Defences = qualityFactor != 1 && qualityAffectsDefences;

    // ---- DPS
    if (it.isWeapon && !it.unidentified) {
        const double phys = damageSum(multiProps.value(QStringLiteral("physical_damage")));
        const double ele = damageSum(multiProps.value(QStringLiteral("elemental_damage")));
        const double chaos = damageSum(multiProps.value(QStringLiteral("chaos_damage")));
        double aps = 0;
        text::firstNumber(props.value(QStringLiteral("attacks_per_second")), &aps);
        double speedIncr = 0;
        for (const auto& m : it.mods) {
            if (!m.value || m.unmatched)
                continue;
            if (m.statKey == m_kw.localAttackSpeed())
                speedIncr += *m.value;
        }
        if (speedIncr > 0 && aps > 0) {
            double base = aps / (speedIncr / 100.0 + 1.0);
            const double mod = std::fmod(base, 0.05);
            base += mod > 0.025 ? (0.05 - mod) : -mod;
            aps = base * (speedIncr / 100.0 + 1.0);
        }
        it.pdps = phys / 2.0 * aps * (qualityAffectsPhysical ? qualityFactor : 1);
        it.edps = ele / 2.0 * aps;
        it.cdps = chaos / 2.0 * aps;
        it.hasDps = aps > 0 && (phys + ele + chaos) > 0;
        if (it.hasDps) {
            // 물리만/원소만이면 전체 DPS 가 물리/원소 DPS 와 같은 값이라 한 줄만 둠 (팝업 높이 절약)
            const int kinds = (it.pdps > 0) + (it.edps > 0) + (it.cdps > 0);
            if (kinds > 1 || it.cdps > 0)
                it.props.push_back({QStringLiteral("dps"), it.pdps + it.edps + it.cdps});
            if (it.pdps > 0)
                it.props.push_back({QStringLiteral("pdps"), it.pdps});
            if (it.edps > 0)
                it.props.push_back({QStringLiteral("edps"), it.edps});
        }
    }

    // 방어 속성: 품질은 로컬 증가와 별도로 곱연산.
    if (it.isGear && !it.unidentified) {
        const QList<QPair<QString, QString>> defs = {{QStringLiteral("armour"), QStringLiteral("ar")},
                                                     {QStringLiteral("evasion"), QStringLiteral("ev")},
                                                     {QStringLiteral("energy_shield"), QStringLiteral("es")},
                                                     {QStringLiteral("ward"), QStringLiteral("ward")}};
        for (const auto& d : defs) {
            double v = 0;
            if (!text::firstNumber(props.value(d.first), &v) || v <= 0)
                continue;
            if (qualityAffectsDefences)
                v *= qualityFactor;
            it.props.push_back({d.second, v});
        }
        for (const auto& d : {qMakePair(QStringLiteral("block"), QStringLiteral("block")),
                              qMakePair(QStringLiteral("spirit"), QStringLiteral("spirit"))}) {
            double v = 0;
            if (text::firstNumber(props.value(d.first), &v) && v > 0)
                it.props.push_back({d.second, v});
        }
    }

    // ---- 분열된 아이템: 분열 옵션이 가치의 핵심이라 기본으로 켬
    if (it.fractured) {
        for (ParsedMod& m : it.mods) {
            if (m.modType == QStringLiteral("fractured") && !m.lockedOff && !m.unmatched)
                m.checked = true;
        }
    }

    // ---- PoE2 레어/마법 장비·주얼: EE2 pseudo 프리셋처럼 저항 합계 / 생명력 합계 / 이동 속도를 기본으로 켬 (사용자 요청)
    //  - 저항: 저항 합계로 합칠 줄만 (합계 설정을 끄면 개별 저항까지 켜지 않음). 카오스 저항이 룬 하나뿐이면 뺌
    //  - 생명력: 모든 줄 (같은 pseudo 로 잡힌 줄은 검색할 때 합침)
    //  - 이동 속도: 암시 옵션에만 있으면 뺌
    if (it.game == Game::Poe2 && !it.unidentified && (it.isGear || it.isJewel) &&
        (it.rarityId == QStringLiteral("rare") || it.rarityId == QStringLiteral("magic"))) {
        static const QString lifeKey = QStringLiteral("stat_3299347043");
        static const QString chaosKey = QStringLiteral("stat_2923486259");
        static const QString moveKey = QStringLiteral("stat_2250533757");
        static const QSet<QString> chaosKeys = {chaosKey, QStringLiteral("stat_378817135"),
                                                QStringLiteral("stat_3465022881"), QStringLiteral("stat_3393628375")};
        auto usable = [](const ParsedMod& m) { return !m.lockedOff && !m.unmatched && !m.optionStat; };
        int chaosSources = 0;
        bool chaosRune = false, moveNonImplicit = false;
        for (const ParsedMod& m : it.mods) {
            if (!usable(m))
                continue;
            if (chaosKeys.contains(m.statKey)) {
                ++chaosSources;
                chaosRune = chaosRune || (m.statKey == chaosKey && m.modType == QStringLiteral("rune"));
            }
            if (m.statKey == moveKey && m.modType != QStringLiteral("implicit"))
                moveNonImplicit = true;
        }
        const bool skipRuneChaos = chaosSources == 1 && chaosRune;
        for (ParsedMod& m : it.mods) {
            if (!usable(m))
                continue;
            const bool res = m.resistance && m.totalRes && !(skipRuneChaos && m.statKey == chaosKey);
            if (res || m.statKey == lifeKey || (m.statKey == moveKey && moveNonImplicit))
                m.checked = true;
        }
    }

    // ---- 지도 고정 옵션(정복자 시타델, 태초자의 기억, 영향 등)은 지도 가치를 정하므로 기본으로 켬
    if (it.isMap) {
        for (ParsedMod& m : it.mods) {
            if (m.modType == QStringLiteral("implicit") && !m.lockedOff && !m.unmatched)
                m.checked = true;
        }
    }

    // ---- 지도 속성 (아이템 수량/희귀도/무리 규모/아틀라스 획득물) + 아이템 레벨: 기본 꺼짐, 켜서 최소/최대 조절
    if (it.isMap) {
        for (const char* k : {"map_iiq", "map_iir", "map_packsize", "map_bonus"}) {
            for (const QString& v : multiProps.value(QLatin1String(k))) {
                double x = 0;
                if (text::firstNumber(v, &x) && x > 0) {
                    it.props.push_back({QLatin1String(k), x});
                    break;
                }
            }
        }
        // 경로석은 레벨 줄이 이미 아이템 레벨이라 따로 넣지 않음 (넣으면 같은 ilvl 필터가 두 번 나가 하나가 덮어씀)
        if (it.itemLevel > 0 && !it.isWaystone)
            it.props.push_back({QStringLiteral("ilvl"), static_cast<double>(it.itemLevel)});
    }

    // ---- 속성 자동 체크: 고유 아닌 장비만
    if (!it.props.isEmpty() && it.rarityId != QStringLiteral("unique")) {
        auto prop = [&](const char* k) -> ItemProp* {
            for (ItemProp& p : it.props) {
                if (p.key == QLatin1String(k))
                    return &p;
            }
            return nullptr;
        };
        // 방어(방어도/회피/에너지 보호막)는 기본으로 켜지 않음: Q20 수치는 로컬 % 옵션에 따라 크게 달라져
        // 비슷한 매물이 빠지므로, 로컬 옵션을 그대로 두고 필요할 때만 사용자가 켬 (사용자 결정)
        // 무기: 물리 위주(67% 이상)면 물리 DPS, 원소 위주면 원소 DPS, 섞였으면 전체 DPS. 마법 무기(완드/셉터)는 안 켬
        const bool caster = it.category.contains(QStringLiteral("wand")) || it.category.contains(QStringLiteral("sceptre"));
        ItemProp* dps = prop("dps");
        const double totalDps = it.pdps + it.edps + it.cdps;
        if (it.hasDps && totalDps > 0 && !caster) {
            ItemProp* pd = prop("pdps");
            ItemProp* ed = prop("edps");
            if (pd && it.pdps / totalDps >= 0.67)
                pd->use = true;
            else if (ed && it.edps / totalDps >= 0.67)
                ed->use = true;
            else if (dps)
                dps->use = true;
        }
        // 켠 속성에 이미 들어간 로컬 옵션은 체크 해제 (같은 걸 두 번 거는 것 방지)
        static const QSet<QString> physLocal = {QStringLiteral("stat_1940865751")}; // 물리 피해 추가 (특정)
        static const QSet<QString> eleLocal = {QStringLiteral("stat_709508406"), QStringLiteral("stat_1037193709"),
                                               QStringLiteral("stat_3336890334")}; // 화염/냉기/번개 피해 추가 (특정)
        const bool pdOn = prop("pdps") && prop("pdps")->use, edOn = prop("edps") && prop("edps")->use,
                   dOn = dps && dps->use;
        for (ParsedMod& m : it.mods) {
            if (m.modType == QStringLiteral("fractured"))
                continue; // 분열 옵션은 그 자체가 가치라 속성에 들어가도 그대로 둠
            const QString& k = m.statKey;
            const bool speed = k == m_kw.localAttackSpeed(), physInc = k == m_kw.physicalDamageIncrease();
            if (((pdOn || dOn) && (physLocal.contains(k) || physInc || speed)) ||
                ((edOn || dOn) && (eleLocal.contains(k) || speed)))
                m.checked = false;
        }
    }

    // ---- 클러스터 주얼 기본 규칙
    if (it.category == QStringLiteral("jewel.cluster")) {
        for (ParsedMod& m : it.mods) {
            if (m.statKey == QStringLiteral("stat_3086156145") && m.value) { // 패시브 # 개 추가
                const int v = static_cast<int>(std::lround(*m.value));
                m.checked = true;
                m.rangeLocked = true;
                m.min.reset();
                m.max.reset();
                if (v == 4) {
                    m.min = 4;
                    m.max = 5;
                } else if (v == 2 || v == 8 || v == 9 || (v == 5 && it.rarityId == QStringLiteral("rare"))) {
                    m.max = v; // 적을수록 좋은 구간 (노트 비중이 큼)
                } else {
                    m.min = v;
                }
            } else if (m.statKey == QStringLiteral("stat_1085446536") && m.value) { // 목소리: 아무것도 부여하지 않는 소형 패시브 수 (1/3/5/7 정확 max)
                const int v = static_cast<int>(std::lround(*m.value));
                m.checked = true;
                m.rangeLocked = true;
                m.min.reset();
                m.max = v;
            } else if (m.statKey == QStringLiteral("stat_4079888060")) { // 추가 패시브 중 주얼 홈 수
                m.checked = false;
            }
        }
        // 아이템 레벨 구간 (노트 목록이 바뀌는 경계): 1 / 50 / 68 / 75 / 84
        if (it.itemLevel > 0) {
            static const int bp[] = {1, 50, 68, 75, 84};
            for (int i = 0; i < 5; ++i) {
                if (it.itemLevel >= bp[i]) {
                    it.ilvlFloor = bp[i];
                    it.ilvlCeil = i + 1 < 5 ? bp[i + 1] - 1 : -1;
                }
            }
            it.checkLevel = true;
        }
    }

    // 우클릭으로 저장한 옵션은 아이템별 기본 체크 규칙을 적용한 뒤 켬.
    if (m_checked) {
        for (ParsedMod& mod : it.mods) {
            const ModCandidate* candidate = mod.current();
            if (!candidate || mod.lockedOff || mod.unmatched)
                continue;
            const QString pseudoKey = candidate->group == QStringLiteral("pseudo") ? db.stat(candidate->entry).key : QString();
            if (m_checked->isChecked(mod.statKey, it.top) || m_checked->isChecked(pseudoKey, it.top)) {
                mod.checked = true;
                mod.autoChecked = true;
            }
        }
    }

    applyStatRanges(it, opt.statRangePct);
    return it;
}

bool exactValuesOnly(const ParsedItem& it)
{
    // 복제/타락 마법 아이템은 더 이상 제작으로 바꿀 수 없어 정확값 사용
    return it.mirrored || (it.corrupted && it.rarityId == QStringLiteral("magic"));
}

void applyStatRange(ParsedMod& m, int pct, bool unique)
{
    if (!m.value || m.optionStat || m.unmatched || m.rangeLocked)
        return;
    const double v = *m.value;
    double delta = 0;
    if (pct > 0) {
        if (unique && m.rollLo && m.rollHi && *m.rollHi > *m.rollLo)
            delta = (*m.rollHi - *m.rollLo) * pct / 100.0; // 고유: 롤 범위 폭 기준
        else
            delta = std::fabs(v) * pct / 100.0;
        const bool integral = std::fabs(v - std::round(v)) < 1e-9;
        delta = integral ? std::floor(delta) : std::floor(delta * 10.0) / 10.0; // 작은 정수(소켓 수 등)는 그대로
        if (unique && m.rollPct && *m.rollPct >= 99.999)
            delta = 0; // 최대 롤 고유는 정확값
    }
    m.min.reset();
    m.max.reset();
    if (m.better > 0) {
        m.min = v - delta;
    } else if (m.better < 0) {
        m.max = v + delta;
    } else {
        m.min = v - delta;
        m.max = v + delta;
    }
}

void applyStatRanges(ParsedItem& it, int pct)
{
    const bool unique = it.rarityId == QStringLiteral("unique");
    const int p = exactValuesOnly(it) ? 0 : pct;
    for (ParsedMod& m : it.mods)
        applyStatRange(m, p, unique);
}

} // namespace pts
