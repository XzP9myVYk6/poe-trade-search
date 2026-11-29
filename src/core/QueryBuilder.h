// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Types.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVector>

namespace pts {

class Keywords;
struct GameDb;
struct ParsedItem;
struct ItemFilterState;

struct RequestContext {
    Lang server = Lang::En;
    QString status = QStringLiteral("available");
    QString indexed;
    OptDouble priceMin;
    QString priceOption;    // 가격 화폐 필터 ("" = 등가물)
    QString league;         // 영구 리그(스탠다드 등)면 분할 아님 필터를 안 넣음
    bool collapse = false;  // 계정별 묶기
    bool forBrowser = true; // false 면 꺼진 옵션은 아예 안 보냄 (시세 조회용)
};

struct TradeQuery {
    Lang server;
    QJsonObject query;
    QString warning;
};

TradeQuery buildTradeQuery(const ParsedItem& item, const ItemFilterState& state, const Keywords& kw,
                           const GameDb* db, const RequestContext& ctx);

// 거래소 드롭다운 선택지 (id, 카카오 거래소 표기). id "" = 필터 안 넣음
struct TradeChoice {
    QString id;
    QString text;
};
// "즉시 구입 가격" 화폐. 첫 항목 = 등가물
QVector<TradeChoice> priceCurrencies(Game g);
// "등록 완료" 기간. 첫 항목 = 언제든
QVector<TradeChoice> indexedChoices();

class QueryBuilder {
public:
    static QJsonObject buildExchange(const QString& have, const QString& want, const QString& status = QStringLiteral("online"));
    // search_before_day -> indexed 옵션
    static QString indexedFromDays(int days);
    // 설정값 -> 등록일 옵션. days < 0 (자동) 이면 즉시 구입만은 언제든, 직접 거래 포함은 3일
    // (APT/EE2 기본은 언제든 + 즉시 구입. 즉시 구입 매물은 판매자가 오프라인이어도 살 수 있어서 오래돼도 유효)
    static QString indexedDefault(int days, const QString& status);
};

} // namespace pts
