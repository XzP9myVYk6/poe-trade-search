// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/RewardOcr.h"

#include "core/TradeDb.h"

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
    const StaticEntry* entry = nullptr;
    Lang lang = Lang::Ko;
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
                out.push_back({key, jamoKey(key), &e, l});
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
    QVector<RewardHit> hits;
    for (const OcrLine& line : lines) {
        QString rest;
        const int qty = splitQuantity(line.text, &rest);
        const QString key = nameKey(rest);
        if (letterCount(key) < 2)
            continue;
        const QString jamo = jamoKey(key);

        const Candidate* best = nullptr;
        double bestScore = 0;
        double secondScore = 0; // best 와 다른 아이템 중 최고
        for (const Candidate& c : cands) {
            const int maxLen = std::max(key.size(), c.key.size());
            const double s = key == c.key  ? 1.0
                             : maxLen >= 4 ? std::max(similarity(key, c.key), similarity(jamo, c.jamo))
                                           : 0.0;
            if (s > bestScore) {
                if (best && best->entry->id != c.entry->id)
                    secondScore = std::max(secondScore, bestScore);
                best = &c;
                bestScore = s;
            } else if (best && best->entry->id != c.entry->id) {
                secondScore = std::max(secondScore, s);
            }
        }
        const bool fuzzyOk = best && (bestScore == 1.0 || (bestScore >= kMinScore && bestScore - secondScore >= kMinMargin));

        bool partial = false;
        if (!fuzzyOk) {
            partial = true;
            // 이름 앞뒤에 다른 글자가 붙은 줄: 이름이 통째로 들어 있으면 가장 긴 이름
            best = nullptr;
            for (const Candidate& c : cands) {
                if (c.key.size() >= 4 && key.contains(c.key) && (!best || c.key.size() > best->key.size()))
                    best = &c;
            }
            bestScore = best ? static_cast<double>(best->key.size()) / key.size() : 0;
        }
        if (!best) {
            // 못 맞춘 줄은 이름처럼 보이는 것만 (아이콘을 읽은 한자/기호 줄은 버림)
            const int readable = readableCount(key);
            if (unmatched && readable >= 3 && readable * 10 >= letterCount(key) * 7)
                unmatched->append(line.text.trimmed());
            continue;
        }
        RewardHit h;
        h.id = best->entry->id;
        h.name = best->entry->text;
        h.group = best->entry->group;
        h.lang = best->lang;
        h.qty = qty;
        h.score = bestScore;
        h.partial = partial;
        h.raw = line.text.trimmed();
        h.box = line.box;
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
