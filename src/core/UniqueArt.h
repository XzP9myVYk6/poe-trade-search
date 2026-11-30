// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHash>
#include <QPoint>
#include <QString>

namespace pts {

// 고유 아이템 그림 URL (미감정 고유 후보 고르기용).
// Awakened PoE Trade (PoE1) / Exiled Exchange 2 (PoE2) 의 en/items.ndjson (MIT) 에서 영문 이름 기준으로 읽음.
// 거래소 items 데이터에는 그림이 없음. 없거나 못 받아도 후보는 이름만으로 고를 수 있음.
class UniqueArtDb {
public:
    bool load(const QString& ndjsonPath);
    bool isLoaded() const { return m_loaded; }

    // 영문 고유 이름 + 영문 베이스. 없으면 빈 문자열
    QString icon(const QString& name, const QString& base) const;
    // 베이스 인벤토리 칸 수 (가로, 세로). 모르면 (0, 0)
    QPoint baseCells(const QString& base) const { return m_cells.value(base); }

private:
    bool m_loaded = false;
    QHash<QString, QString> m_icons; // 이름 + '\n' + 베이스 -> URL
    QHash<QString, QPoint> m_cells;  // 베이스 -> (w, h)
};

} // namespace pts
