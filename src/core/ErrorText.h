// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QString>

namespace pts {

// 네트워크/거래소 오류 원문 -> 팝업 한 줄에 들어가는 짧은 이유 ("서버 오류 (HTTP 502)" 등).
// 원문(URL 이 든 Qt 문구 등)은 길어서 팝업 폭을 늘리므로 툴팁으로만 보여 줌
QString briefError(const QString& raw);

} // namespace pts
