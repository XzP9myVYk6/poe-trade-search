// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <optional>

class QNetworkAccessManager;
class QNetworkRequest;

namespace pts {

// poe.ninja PoE2 일괄 교환 시세 (economy/exchange/current/overview). 탐험 보상 OCR 목록처럼
// 여러 아이템 값을 한 번에 보여줄 때만 씀 (거래소 요청 제한을 안 씀). 리그+종류별 15분 캐시
class NinjaPrices : public QObject {
    Q_OBJECT
public:
    // 고유 아이템 시세 한 줄 (stash/current/item/overview)
    struct UniqueLine {
        QString name;     // 영문 고유 이름
        QString baseType; // 영문 베이스 ("Heavy Belt", "Runemastered ..." 은 모루 강화본)
        QString category; // poe.ninja 분류 ("Ring", "[Bow]")
        double divine = 0;
        int listings = 0;
    };
    struct Overview {
        QHash<QString, double> divine; // static id -> 신성 오브 기준 값
        QVector<UniqueLine> uniques;   // 고유 아이템 type 일 때만
        double exaltedPerDivine = 0;
        double chaosPerDivine = 0;
    };
    static std::optional<Overview> parse(const QByteArray& body);
    static bool isUniqueType(const QString& type) { return type.startsWith(QStringLiteral("Unique")); }
    // poe2wiki cargo 응답 -> 드롭 제한(보스/특정 콘텐츠 전용, 드롭 중단) 고유 이름
    static std::optional<QSet<QString>> parseRestricted(const QByteArray& body);
    // 보상으로 나올 수 있는 고유 중 최고 시세: categories(비면 전체) 안에서 드롭 제한, 모루 강화본(Runeforged/
    // Runemastered), 매물 적은 것을 빼고 가장 비싼 것
    static std::optional<UniqueLine> pickBestUnique(const QVector<UniqueLine>& lines, const QStringList& categories,
                                                    const QSet<QString>& restricted);
    // 거래소 static 그룹 -> 조회할 poe.ninja exchange overview type 목록 (분류가 다른 아이템 포함)
    static QStringList typesForGroup(const QString& group);
    static QStringList expandTypes(const QStringList& groups);

    explicit NinjaPrices(QObject* parent = nullptr);

    // groups = static 그룹 id ("Currency", "Verisium", "Runes", "Expedition" ...). 캐시가 새로우면 요청 안 함
    void fetch(const QString& league, const QStringList& groups);
    bool isLoading(const QString& league, const QStringList& groups) const;
    // 아이템 id 기준으로 15분 이내 캐시에서 가격을 찾음 (group 은 우선 조회 힌트)
    std::optional<double> divine(const QString& league, const QString& group, const QString& id,
                                 const QDateTime& now = {}) const;
    double exaltedPerDivine(const QString& league, const QDateTime& now = {}) const; // 모르면 0
    // groups 에 속한 유효 캐시 중 가장 오래된 갱신 시각 (없으면 nullopt)
    std::optional<QDateTime> fetchedAt(const QString& league, const QStringList& groups,
                                       const QDateTime& now = {}) const;
    // groups 중 유효 캐시 없이 최근 조회가 실패한 항목이 있는지
    bool hasError(const QString& league, const QStringList& groups, const QDateTime& now = {}) const;
    // 고유 type(UniqueAccessories ...) 캐시에서 pickBestUnique. 드롭 제한 목록을 못 받았으면 거르지 않음
    std::optional<UniqueLine> bestUnique(const QString& league, const QString& type, const QStringList& categories,
                                         const QDateTime& now = {}) const;
    void seedCache(const QString& league, const QString& type, Overview overview, const QDateTime& fetchedAt);
    void seedRestricted(QSet<QString> names, const QDateTime& fetchedAt);
    void seedFailure(const QString& league, const QString& type, const QDateTime& now = {});

signals:
    void updated();

private:
    struct Entry {
        std::optional<Overview> data;
        QDateTime fetchedAt;
        QDateTime retryAt;
        bool loading = false;
        bool lastFailed = false;
    };
    static QString key(const QString& league, const QString& type) { return league + QLatin1Char('|') + type; }

    void fetchRestricted();
    void prepare(QNetworkRequest& request) const;

    QNetworkAccessManager* m_network;
    QHash<QString, Entry> m_cache;
    QSet<QString> m_restricted;
    QDateTime m_restrictedAt;
    QDateTime m_restrictedRetryAt;
    bool m_restrictedLoading = false;
};

} // namespace pts
