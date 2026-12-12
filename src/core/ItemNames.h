// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHash>
#include <QString>

namespace pts {

// 한국어 <-> 영어 아이템 이름표. Awakened PoE Trade (PoE1) / Exiled Exchange 2 (PoE2) 의
// ko/items.ndjson (MIT) 에서 name(한국어) 과 refName(영어) 을 읽음.
// 거래소 items 목록은 언어별로 순번을 맞춰 바꾸는데, 한쪽만 새로 받아 목록 크기가 다르면(예: 카카오 장애로
// 한국어 데이터만 못 받음) 그 그룹 전체가 안 바뀜. 그때 이 표로 바꿈. GitHub 에서 받으므로 카카오와 무관
class ItemNames {
public:
    bool load(const QString& ndjsonPath);
    bool isLoaded() const { return m_loaded; }

    // 베이스(ITEM, GEM) / 고유 이름(UNIQUE). toEnglish=false 면 영어 -> 한국어. 모르면 빈 문자열
    QString type(const QString& text, bool toEnglish) const;
    QString unique(const QString& name, bool toEnglish) const;

private:
    bool m_loaded = false;
    QHash<QString, QString> m_typeKoEn, m_typeEnKo;
    QHash<QString, QString> m_uniqueKoEn, m_uniqueEnKo;
};

} // namespace pts
