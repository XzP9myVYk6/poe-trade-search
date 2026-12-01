// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QIcon>

namespace pts::icons {

// 단색 선 아이콘 (16px 기준, 1x/2x/3x 픽스맵). 스타일 기본 아이콘은 OS 마다 색이 달라서(Windows 는 파랑) 직접 그림
QIcon gear(const QColor& color);   // 설정
QIcon reload(const QColor& color); // 다시 조회

} // namespace pts::icons
