// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/ItemParser.h"
#include "core/QueryBuilder.h"

#include <QPoint>

namespace pts {

class TradeDb;
struct GameDb;

// 옵션 줄 말고 아래쪽 필터들의 UI 편집 상태 (옵션 줄은 ParsedItem::mods 를 직접 고침)
// 아이템 속성 필터 (방어도/회피/DPS ...). key = 거래소 필터 id
struct PropFilterState {
    QString key;
    bool use = false;
    OptDouble min, max;
};

struct MinFilterState {
    bool use = false;
    OptDouble min;
};

struct ItemFilterState {
    bool useLevel = false;
    OptDouble levelMin, levelMax;
    bool useQuality = false;
    OptDouble qualityMin, qualityMax;
    bool useSockets = false;
    OptDouble socketsMin, socketsMax, linksMin, linksMax;
    int corrupted = 0;      // 0 any / 1 yes / 2 no
    int twiceCorrupted = 0; // 0 any / 1 yes / 2 no
    int mutated = 0;        // 삿된(PoE1) / 함양된 바알 고유(PoE2) 0 any / 1 yes / 2 no
    QString rarity;
    bool byCategory = false; // 이름/베이스 둘 다 무시하고 유형으로
    bool useName = true;     // 고유 이름으로 검색
    bool useType = true;     // 베이스로 검색 (끄면 아이템 유형으로)
    QVector<int> influences; // Keywords::influences() 인덱스
    bool synthesised = false;
    bool searing = false;
    bool tangled = false;
    bool blighted = false;
    bool blightRavaged = false;
    QString heistObjective;
    QString ultimatumReward;
    QString ultimatumOutput;
    QVector<PropFilterState> props;
    bool exact = false; // 정확 프리셋 (분열 아님 필터 등)
    int mirrored = 0;   // 복제된 아이템 0 무관 / 1 복제만 / 2 복제 제외
    bool fractured = false; // 분열된 매물만 (분열 아이템 헤더 문양 클릭 시 켬)
    bool notFractured = false; // 분열된 매물 제외 (분열 안 된 고유 제외 장비 기본 켬)
    bool modifiable = false;   // 수정 가능: 타락·복제 안 된 매물만. 켜면 타락/복제 선택보다 우선
    int identified = 0; // 식별됨 0 모두 / 1 예 / 2 아니요. 미감정 고유는 기본 아니요 (미확인 매물끼리 비교)
    // 분할됨: -1 자동(분할 안 된 아이템, 화면에 없음. 시즌 리그 비고유 장비면 분할 매물 제외)
    //         0 모두 / 1 예 / 2 아니요 (분할된 아이템만 화면에 칸이 보임, 기본 예)
    int split = -1;
    MinFilterState emptyPrefixes, emptySuffixes;
};

ItemFilterState defaultFilterState(const ParsedItem& it);

// 검색 프리셋
//  기본: 파서 결과 그대로 (pseudo 우선, 자동 체크)
//  정확: pseudo 대신 원래 옵션, T1~T2 만 체크 (등급 모르면 일반 옵션 전부), 정확값
//  베이스: 옵션 전부 해제, 아이템 레벨/영향 위주
enum class Preset { Default = 0, Exact = 1, Base = 2 };
ParsedItem applyPreset(const ParsedItem& parsed, Preset p, int rangePct, ItemFilterState* st);

// 일반 아이템의 값 범위와 소환장의 등급 조건은 서로 독립적인 전이.
void applyRange(ParsedItem& item, int rangePct);
enum class WarrantTier { Exact = 0, AtLeast = 1, Broad = 2 };
void applyWarrantTier(ParsedItem& item, WarrantTier tier);

enum class LevelKind { ItemLevel, GemLevel, MapTier };
LevelKind levelKindFor(const ParsedItem& it);

struct SearchSnapshot {
    ParsedItem item;
    ItemFilterState state;
    Lang server = Lang::En;
    QString tradeStatus;
    QString indexed;
    QString priceCurrency;
    OptDouble priceMin;
    bool collapse = false;
    int listCount = 0;
    bool indexedAuto = false;

    RequestContext requestContext(const QString& league, bool forBrowser) const;
};

// 미감정 고유: 클립보드에 고유 이름이 없어서 같은 베이스 고유 중 하나를 사람이 골라야 함
struct UniqueCandidate {
    QString name;  // 아이템 언어 고유 이름 (검색에 그대로 씀)
    QString icon;  // 그림 URL (APT/EE2 데이터에 없으면 빈 문자열)
    QPoint cells;  // 베이스 인벤토리 칸 수 (모르면 0, 0)
};
bool needsUniquePick(const ParsedItem& it);
// 거래소 items 데이터 기준 (APT/EE2 목록은 빠진 고유가 있음). 같은 이름은 하나만, 데이터 순서 그대로
QVector<UniqueCandidate> unidentifiedUniqueCandidates(const ParsedItem& it, const GameDb& gdb);

// 용병 소환장을 영문 게임 문구로 (영문 용병 가격 사이트에 붙여 넣기용). 용병 이름과 설명은 번역할 수 없어 뺌.
// 빌드나 기술을 영문 데이터에서 못 찾으면 빈 문자열
QString warrantEnglishText(const ParsedItem& it, const TradeDb& en);

} // namespace pts
