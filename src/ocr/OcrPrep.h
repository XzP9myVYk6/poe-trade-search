// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QImage>

namespace pts::ocr {

// OCR 전 이미지 손질: scale 배 확대(부드럽게) 후 preprocess 0 원본 / 1 흑백 대비(1%~99% 밝기를 늘림) / 2 흑백 반전.
// 결과는 ARGB32
QImage prepare(const QImage& src, int scale, int preprocess);

} // namespace pts::ocr
