// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/RewardOcr.h"

#include "core/TradeDb.h"

#include <QHash>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <vector>

namespace pts::reward {
namespace {

// OCR 이 숫자 1 을 l / I / | 로 읽는 경우가 많음
int parseCount(QString s)
{
    s.replace(QLatin1Char('l'), QLatin1Char('1'));
    s.replace(QLatin1Char('I'), QLatin1Char('1'));
    s.replace(QLatin1Char('|'), QLatin1Char('1'));
    bool ok = false;
    const int n = s.toInt(&ok);
    return ok && n > 0 && n < 1000 ? n : 0;
}

struct Candidate {
    QString key;
    QString jamo; // 한글을 자모로 푼 key
    QString id;
    QString name;
    QString group;
    Lang lang = Lang::Ko;
    bool unique = false;
    bool same(const Candidate& o) const { return unique == o.unique && id == o.id; }
};

// 한글 음절을 초성/중성/종성 자모로 풂. OCR 은 한 획 차이(소멸 -> 소열)로 틀리는 일이 많아서
// 음절 단위로는 "분열" 과 "소멸" 이 똑같이 한 글자 차이지만 자모로는 소멸이 훨씬 가까움
QString jamoKey(const QString& key)
{
    QString out;
    out.reserve(key.size() * 3);
    for (QChar c : key) {
        const char16_t u = c.unicode();
        if (u < 0xAC00 || u > 0xD7A3) {
            out.append(c);
            continue;
        }
        const int i = u - 0xAC00;
        out.append(QChar(char16_t(0x1100 + i / 588)));
        out.append(QChar(char16_t(0x1161 + (i % 588) / 28)));
        if (i % 28)
            out.append(QChar(char16_t(0x11A7 + i % 28)));
    }
    return out;
}

std::vector<Candidate> candidates(const GameDb& db)
{
    std::vector<Candidate> out;
    for (Lang l : {Lang::Ko, Lang::En}) {
        if (!db.loaded(l))
            continue;
        for (const StaticEntry& e : db[l].statics()) {
            if (e.id.isEmpty() || e.id == QStringLiteral("sep")) // 거래소 목록의 구분선
                continue;
            const QString key = nameKey(e.text);
            if (key.size() >= 2)
                out.push_back({key, jamoKey(key), e.id, e.text, e.group, l, false});
        }
    }
    for (const UniqueCategory& c : uniqueCategories()) {
        for (Lang l : {Lang::Ko, Lang::En}) {
            const QString prefix = l == Lang::Ko ? QStringLiteral("고유 ") : QStringLiteral("Unique ");
            for (const QString& label : l == Lang::Ko ? c.ko : c.en) {
                const QString name = prefix + label;
                const QString key = nameKey(name);
                out.push_back({key, jamoKey(key), c.id, name, c.ninjaType, l, true});
            }
        }
    }
    return out;
}

std::vector<Candidate> gemCandidates(const GameDb& db)
{
    const QString group = QStringLiteral("gem");
    std::vector<Candidate> out;
    for (Lang lang : {Lang::Ko, Lang::En}) {
        const TradeDb& trade = db[lang];
        const int count = trade.groupItemCount(group);
        for (int order = 0; order < count; ++order) {
            const ItemEntry& item = trade.item(trade.itemAt(group, order));
            const QString key = nameKey(item.type);
            if (key.size() >= 2 && item.disc.isEmpty())
                out.push_back({key, jamoKey(key), item.type, item.type, {}, lang});
        }
    }
    return out;
}

int letterCount(const QString& key)
{
    int n = 0;
    for (QChar c : key)
        n += c.isLetter() ? 1 : 0;
    return n;
}

// 아이템 이름에 쓰이는 글자 (한글 음절, 라틴 문자). 룬 아이콘은 한자/기호로 잘못 읽힘
int readableCount(const QString& key)
{
    int n = 0;
    for (QChar c : key) {
        const char16_t u = c.unicode();
        n += (u >= 0xAC00 && u <= 0xD7A3) || (u < 0x80 && c.isLetter()) ? 1 : 0;
    }
    return n;
}

} // namespace

const QVector<UniqueCategory>& uniqueCategories()
{
    auto L = [](std::initializer_list<const char*> xs) {
        QStringList out;
        for (const char* x : xs)
            out << QString::fromUtf8(x);
        return out;
    };
    const QString acc = QStringLiteral("UniqueAccessories");
    const QString arm = QStringLiteral("UniqueArmours");
    const QString wep = QStringLiteral("UniqueWeapons");
    // 한국어/영어 이름은 거래소 category 와 아이템 종류(parser.json) 이름. poe.ninja category 는 stash overview 값
    static const QVector<UniqueCategory> table = {
        {QStringLiteral("accessory.ring"), L({"반지"}), L({"Ring"}), acc, L({"Ring"})},
        {QStringLiteral("accessory.amulet"), L({"목걸이"}), L({"Amulet"}), acc, L({"Amulet"})},
        {QStringLiteral("accessory.belt"), L({"허리띠"}), L({"Belt"}), acc, L({"Belt"})},
        {QStringLiteral("accessory"), L({"장신구", "액세서리"}), L({"Accessory", "Jewellery"}), acc, {}},
        {QStringLiteral("armour.helmet"), L({"투구"}), L({"Helmet"}), arm, L({"Helmet"})},
        {QStringLiteral("armour.chest"), L({"갑옷"}), L({"Body Armour"}), arm, L({"Body Armour"})},
        {QStringLiteral("armour.gloves"), L({"장갑"}), L({"Gloves"}), arm, L({"Gloves"})},
        {QStringLiteral("armour.boots"), L({"장화"}), L({"Boots"}), arm, L({"Boots", "Socketless Boots"})},
        {QStringLiteral("armour.shield"), L({"방패"}), L({"Shield"}), arm,
         L({"[CrestShield|Crest Shield]", "[TowerShield|Tower Shield]", "[Targe]"})},
        {QStringLiteral("armour.buckler"), L({"버클러"}), L({"Buckler"}), arm, L({"[Buckler]"})},
        {QStringLiteral("armour.quiver"), L({"화살통"}), L({"Quiver"}), arm, L({"[Quiver]"})},
        {QStringLiteral("armour.focus"), L({"집중구"}), L({"Focus"}), arm, L({"[Focus]"})},
        {QStringLiteral("armour"), L({"방어구"}), L({"Armour"}), arm, {}},
        {QStringLiteral("weapon.bow"), L({"활"}), L({"Bow"}), wep, L({"[Bow]"})},
        {QStringLiteral("weapon.crossbow"), L({"석궁"}), L({"Crossbow"}), wep, L({"[Crossbow]"})},
        {QStringLiteral("weapon.wand"), L({"마법봉"}), L({"Wand"}), wep, L({"[Wand]"})},
        {QStringLiteral("weapon.sceptre"), L({"셉터"}), L({"Sceptre"}), wep, L({"[Sceptre]"})},
        {QStringLiteral("weapon.staff"), L({"지팡이"}), L({"Staff"}), wep, L({"[Staff]"})},
        {QStringLiteral("weapon.warstaff"), L({"육척봉"}), L({"Quarterstaff"}), wep, L({"[Quarterstaff]"})},
        {QStringLiteral("weapon.spear"), L({"창"}), L({"Spear"}), wep, L({"[Spear]"})},
        {QStringLiteral("weapon.dagger"), L({"단검"}), L({"Dagger"}), wep, L({"[Dagger]"})},
        {QStringLiteral("weapon.talisman"), L({"부적"}), L({"Talisman"}), wep, L({"[Talisman]"})},
        {QStringLiteral("weapon.onemace"), L({"한손 철퇴"}), L({"One Hand Mace", "One-Handed Mace"}), wep,
         L({"[Mace|One Hand Mace]"})},
        {QStringLiteral("weapon.twomace"), L({"양손 철퇴"}), L({"Two Hand Mace", "Two-Handed Mace"}), wep,
         L({"[Mace|Two Hand Mace]"})},
        {QStringLiteral("weapon.onesword"), L({"한손검"}), L({"One Hand Sword", "One-Handed Sword"}), wep,
         L({"[Sword|One Hand Sword]"})},
        {QStringLiteral("weapon.twosword"), L({"양손검"}), L({"Two Hand Sword", "Two-Handed Sword"}), wep,
         L({"[Sword|Two Hand Sword]"})},
        {QStringLiteral("weapon"), L({"무기"}), L({"Weapon"}), wep, {}},
        {QStringLiteral("jewel"), L({"주얼"}), L({"Jewel"}), QStringLiteral("UniqueJewels"), {}},
        {QStringLiteral("flask"), L({"플라스크"}), L({"Flask"}), QStringLiteral("UniqueFlasks"), {}},
        {QStringLiteral("flask.charm"), L({"호신부"}), L({"Charm"}), QStringLiteral("UniqueCharms"), {}},
    };
    return table;
}

const UniqueCategory* uniqueCategory(const QString& id)
{
    for (const UniqueCategory& c : uniqueCategories()) {
        if (c.id == id)
            return &c;
    }
    return nullptr;
}

QString stackableItemText(const QString& name, Lang lang)
{
    // 중첩 개수를 넣어 교환 페이지 연결
    return lang == Lang::En
               ? QStringLiteral("Item Class: Stackable Currency\nRarity: Currency\n%1\n--------\nStack Size: 1/10\n").arg(name)
               : QStringLiteral("아이템 종류: 재화\n아이템 희귀도: 화폐\n%1\n--------\n중첩 개수: 1/10\n").arg(name);
}

QString gemItemText(const RewardHit& hit)
{
    const bool support = hit.gem == RewardGem::Support;
    QString text;
    if (hit.lang == Lang::En) {
        const QString itemClass = support ? QStringLiteral("Support Gems") : QStringLiteral("Skill Gems");
        text = QStringLiteral("Item Class: %1\nRarity: Gem\n%2\n--------\n").arg(itemClass, hit.name);
        if (hit.gemLevel > 0)
            text += QStringLiteral("Level: %1\n").arg(hit.gemLevel);
    } else {
        const QString itemClass = support ? QStringLiteral("보조 젬") : QStringLiteral("스킬 젬");
        text = QStringLiteral("아이템 종류: %1\n아이템 희귀도: 젬\n%2\n--------\n").arg(itemClass, hit.name);
        if (hit.gemLevel > 0)
            text += QStringLiteral("레벨: %1\n").arg(hit.gemLevel);
    }
    return text;
}

QString uniqueItemText(const QString& name, const QString& baseType, const QString& ninjaCategory)
{
    // poe.ninja category ("[Sword|Two Hand Sword]", "Body Armour") -> 영문 아이템 종류 ("Two Hand Swords", "Body Armours")
    QString c = ninjaCategory;
    if (c.startsWith(QLatin1Char('[')) && c.endsWith(QLatin1Char(']')))
        c = c.mid(1, c.size() - 2);
    if (const int bar = c.indexOf(QLatin1Char('|')); bar >= 0)
        c = c.mid(bar + 1);
    static const QHash<QString, QString> special = {
        {QStringLiteral("Staff"), QStringLiteral("Staves")},
        {QStringLiteral("Quarterstaff"), QStringLiteral("Quarterstaves")},
        {QStringLiteral("Focus"), QStringLiteral("Foci")},
        {QStringLiteral("Gloves"), QStringLiteral("Gloves")},
        {QStringLiteral("Boots"), QStringLiteral("Boots")},
        {QStringLiteral("Socketless Boots"), QStringLiteral("Boots")},
        {QStringLiteral("CrestShield"), QStringLiteral("Shields")},
        {QStringLiteral("Crest Shield"), QStringLiteral("Shields")},
        {QStringLiteral("TowerShield"), QStringLiteral("Shields")},
        {QStringLiteral("Tower Shield"), QStringLiteral("Shields")},
        {QStringLiteral("Targe"), QStringLiteral("Shields")},
    };
    QString cls;
    if (c == QStringLiteral("Flask"))
        cls = baseType.contains(QStringLiteral("Mana")) ? QStringLiteral("Mana Flasks") : QStringLiteral("Life Flasks");
    else
        cls = special.value(c, c + QLatin1Char('s'));
    return QStringLiteral("Item Class: %1\nRarity: Unique\n%2\n%3\n--------\n").arg(cls, name, baseType);
}

int splitQuantity(const QString& line, QString* rest)
{
    // 앞: "1x 이름", "lx 이름", 앞에 룬 아이콘을 잘못 읽은 글자가 붙어 있어도 됨 ("四 1x 이름").
    // Windows 한국어 OCR 은 x 를 ")(" 로 자주 읽음 ("3)( 제왕의 오브")
    static const QRegularExpression lead(QStringLiteral("(?:^|\\s)([0-9lI|]{1,3})\\s*(?:[xX×]|\\)\\(|[()])\\s*(\\S.*)$"));
    // 뒤: "이름 x3", "무작위 화폐 5개", "신성한 오브 12개" (앞쪽 숫자를 이름으로 먹지 않게 숫자 경계 확인)
    static const QRegularExpression tail(QStringLiteral(
        "^(.*\\S)\\s*(?:(?:(?:(?<=\\s)|(?<![A-Za-z]))[xX]|×)\\s*([0-9lI|]{1,3})|(?<![0-9lI|])([0-9lI|]{1,3})\\s*개)\\s*$"));
    const QString t = line.trimmed();
    QRegularExpressionMatch m = lead.match(t);
    if (m.hasMatch()) {
        if (const int n = parseCount(m.captured(1))) {
            if (rest)
                *rest = m.captured(2).trimmed();
            return n;
        }
    }
    m = tail.match(t);
    if (m.hasMatch()) {
        if (const int n = parseCount(m.captured(2).isEmpty() ? m.captured(3) : m.captured(2))) {
            if (rest)
                *rest = m.captured(1).trimmed();
            return n;
        }
    }
    if (rest)
        *rest = t;
    return 1;
}

QString nameKey(const QString& s)
{
    QString out;
    out.reserve(s.size());
    for (QChar c : s) {
        if (c.isLetterOrNumber())
            out.append(c.toLower());
    }
    return out;
}

double similarity(const QString& a, const QString& b)
{
    const int n = a.size();
    const int m = b.size();
    if (n == 0 || m == 0)
        return n == m ? 1.0 : 0.0;
    std::vector<int> prev(m + 1), cur(m + 1);
    for (int j = 0; j <= m; ++j)
        prev[j] = j;
    for (int i = 1; i <= n; ++i) {
        cur[0] = i;
        for (int j = 1; j <= m; ++j) {
            const int sub = prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1);
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, sub});
        }
        std::swap(prev, cur);
    }
    return 1.0 - static_cast<double>(prev[m]) / std::max(n, m);
}

QVector<RewardHit> match(const QVector<OcrLine>& lines, const GameDb& db, QStringList* unmatched)
{
    // 4글자 이상은 한 글자 틀려도 맞춤. 3글자 이하는 짧은 이름끼리("철 룬", "소 우상" 등) 자모 유사도로 쉽게 헷갈려 정확히 같아야 함
    constexpr double kMinScore = 0.74;
    // 1등과 2등(다른 아이템)이 이만큼은 벌어져야 함 ("하위 사막 룬" / "하위 빙하 룬" 같은 형제 이름)
    constexpr double kMinMargin = 0.08;

    const std::vector<Candidate> cands = candidates(db);
    std::optional<std::vector<Candidate>> gems;
    static const QRegularExpression gemPrefix(
        QStringLiteral(R"(^(스킬|보조|skill|support)(?:\s*(?:레벨|level)\s*([0-9lI|]{1,2}))?\s*[:：]\s*(.+)$)"),
        QRegularExpression::CaseInsensitiveOption);
    QVector<RewardHit> hits;
    for (const OcrLine& line : lines) {
        QString rest;
        const int qty = splitQuantity(line.text, &rest);
        RewardGem gem = RewardGem::None;
        int gemLevel = 0;
        const auto prefix = gemPrefix.match(rest);
        if (prefix.hasMatch()) {
            const QString kind = prefix.captured(1).toLower();
            gem = (kind == QStringLiteral("보조") || kind == QStringLiteral("support")) ? RewardGem::Support : RewardGem::Skill;
            gemLevel = parseCount(prefix.captured(2));
            rest = prefix.captured(3);
            if (!gems)
                gems = gemCandidates(db);
        }
        const std::vector<Candidate>& pool = gems && gem != RewardGem::None ? *gems : cands;
        const QString key = nameKey(rest);
        if (letterCount(key) < 2)
            continue;
        const QString jamo = jamoKey(key);

        const Candidate* best = nullptr;
        double bestScore = 0;
        double secondScore = 0; // best 와 다른 아이템 중 최고
        for (const Candidate& c : pool) {
            const int maxLen = std::max(key.size(), c.key.size());
            const double s = key == c.key  ? 1.0
                             : maxLen >= 4 ? std::max(similarity(key, c.key), similarity(jamo, c.jamo))
                                           : 0.0;
            if (s > bestScore) {
                if (best && !best->same(c))
                    secondScore = std::max(secondScore, bestScore);
                best = &c;
                bestScore = s;
            } else if (best && !best->same(c)) {
                secondScore = std::max(secondScore, s);
            }
        }
        const bool fuzzyOk = best && (bestScore == 1.0 || (bestScore >= kMinScore && bestScore - secondScore >= kMinMargin));

        bool partial = false;
        if (!fuzzyOk) {
            best = nullptr;
            bestScore = 0;
        }
        if (!best && gem == RewardGem::None) {
            partial = true;
            // 이름 앞뒤에 다른 글자가 붙은 줄: 이름이 통째로 들어 있으면 가장 긴 이름
            for (const Candidate& c : cands) {
                if (c.key.size() >= 4 && key.contains(c.key) && (!best || c.key.size() > best->key.size()))
                    best = &c;
            }
            bestScore = best ? static_cast<double>(best->key.size()) / key.size() : 0;
        }
        if (!best) {
            // 못 맞춘 줄은 이름처럼 보이는 것만 (아이콘을 읽은 한자/기호 줄은 버림)
            const int readable = readableCount(key);
            if (unmatched && (gem != RewardGem::None || (readable >= 3 && readable * 10 >= letterCount(key) * 7)))
                unmatched->append(line.text.trimmed());
            continue;
        }
        RewardHit h;
        if (gem == RewardGem::None)
            h.id = best->id;
        h.name = best->name;
        h.group = best->group;
        h.unique = best->unique;
        h.lang = best->lang;
        h.qty = qty;
        h.score = bestScore;
        h.partial = partial;
        h.raw = line.text.trimmed();
        h.box = line.box;
        h.gem = gem;
        h.gemLevel = gemLevel;
        hits.push_back(h);
    }
    return hits;
}

QString formatPrice(double divine, double exaltedPerDivine)
{
    if (divine <= 0)
        return QStringLiteral("-");
    if (divine >= 1 || exaltedPerDivine <= 0)
        return QStringLiteral("%1 div").arg(QString::number(divine, 'f', divine >= 10 ? 1 : divine >= 1 ? 2 : 3));
    const double ex = divine * exaltedPerDivine;
    return QStringLiteral("%1 ex").arg(QString::number(ex, 'f', ex >= 10 ? 0 : ex >= 1 ? 1 : 2));
}

QRectF toClientUnits(const QRect& imageRect, const QRect& client)
{
    if (client.height() <= 0)
        return {};
    const double h = client.height();
    return QRectF((imageRect.x() - client.x()) / h, (imageRect.y() - client.y()) / h, imageRect.width() / h,
                  imageRect.height() / h);
}

QRect fromClientUnits(const QRectF& units, const QRect& client)
{
    const double h = client.height();
    return QRect(client.x() + qRound(units.x() * h), client.y() + qRound(units.y() * h), qRound(units.width() * h),
                 qRound(units.height() * h));
}

QVector<int> readingOrder(const QVector<QRectF>& boxes)
{
    QVector<int> order(boxes.size());
    for (int i = 0; i < boxes.size(); ++i)
        order[i] = i;
    auto cy = [&](int i) { return boxes[i].top() + boxes[i].height() * 0.5; };
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        const double ca = cy(a), cb = cy(b);
        if (ca != cb)
            return ca < cb;
        if (boxes[a].left() != boxes[b].left())
            return boxes[a].left() < boxes[b].left();
        return a < b;
    });
    for (int i = 0; i < order.size();) {
        const double rowCy = cy(order[i]);
        const double rowH = std::max(1.0, boxes[order[i]].height());
        int j = i + 1;
        while (j < order.size()) {
            const double h = std::max(1.0, boxes[order[j]].height());
            if (std::abs(cy(order[j]) - rowCy) > std::min(rowH, h) * 0.5)
                break;
            ++j;
        }
        std::sort(order.begin() + i, order.begin() + j, [&](int a, int b) {
            if (boxes[a].left() != boxes[b].left())
                return boxes[a].left() < boxes[b].left();
            const double ca = cy(a), cb = cy(b);
            if (ca != cb)
                return ca < cb;
            return a < b;
        });
        i = j;
    }
    return order;
}

bool shouldRetryEnglishOcr(const QVector<OcrLine>& lines, const QVector<RewardHit>& hits, const QStringList& unmatched)
{
    if (hits.isEmpty())
        return true;
    const bool hasUncertain =
        !unmatched.isEmpty() || std::any_of(hits.begin(), hits.end(), [](const RewardHit& h) { return isLowConfidence(h); });
    if (!hasUncertain)
        return false;
    if (std::all_of(hits.begin(), hits.end(), [](const RewardHit& h) { return h.lang == Lang::En; }))
        return true;
    int hangul = 0;
    int latin = 0;
    for (const OcrLine& l : lines) {
        QString rest;
        splitQuantity(l.text, &rest);
        for (QChar c : rest) {
            const char16_t u = c.unicode();
            if (u >= 0xAC00 && u <= 0xD7A3)
                ++hangul;
            else if (u < 0x80 && c.isLetter())
                ++latin;
        }
    }
    return latin >= 4 && latin > hangul * 2;
}

bool isBetterOcrResult(bool okA, const QVector<RewardHit>& hitsA, const QStringList& unmatchedA, bool okB,
                       const QVector<RewardHit>& hitsB, const QStringList& unmatchedB)
{
    if (okA != okB)
        return okA;
    if (!okA)
        return false;
    auto confidentCount = [](const QVector<RewardHit>& hs) {
        int n = 0;
        for (const RewardHit& h : hs)
            n += isLowConfidence(h) ? 0 : 1;
        return n;
    };
    auto scoreSum = [](const QVector<RewardHit>& hs) {
        double s = 0;
        for (const RewardHit& h : hs)
            s += h.score;
        return s;
    };
    const int ca = confidentCount(hitsA), cb = confidentCount(hitsB);
    if (ca != cb)
        return ca > cb;
    if (hitsA.size() != hitsB.size())
        return hitsA.size() > hitsB.size();
    if (unmatchedA.size() != unmatchedB.size())
        return unmatchedA.size() < unmatchedB.size();
    return scoreSum(hitsA) > scoreSum(hitsB) + 1e-6;
}

QString preprocessName(int preprocess)
{
    switch (preprocess) {
    case 1:
        return QStringLiteral("흑백 대비");
    case 2:
        return QStringLiteral("흑백 반전");
    default:
        return QStringLiteral("원본");
    }
}

} // namespace pts::reward
