// SPDX-License-Identifier: GPL-3.0-or-later
#include "ocr/OcrPrep.h"

#include <algorithm>
#include <array>

namespace pts::ocr {

// 확대 후 흑백 대비(1%~99% 밝기를 0~255 로 늘림) / 흑백 반전(어두운 글자를 밝은 바탕에)
QImage prepare(const QImage& src, int scale, int preprocess)
{
    QImage img = src.convertToFormat(QImage::Format_ARGB32);
    if (scale > 1)
        img = img.scaled(img.width() * scale, img.height() * scale, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (preprocess == 0)
        return img;
    QImage g = img.convertToFormat(QImage::Format_Grayscale8);
    std::array<qint64, 256> hist{};
    for (int y = 0; y < g.height(); ++y) {
        const uchar* p = g.constScanLine(y);
        for (int x = 0; x < g.width(); ++x)
            ++hist[p[x]];
    }
    const qint64 total = static_cast<qint64>(g.width()) * g.height();
    int lo = 0, hi = 255;
    qint64 acc = 0;
    for (int v = 0; v < 256; ++v) {
        acc += hist[v];
        if (acc > total / 100) {
            lo = v;
            break;
        }
    }
    acc = 0;
    for (int v = 255; v >= 0; --v) {
        acc += hist[v];
        if (acc > total / 100) {
            hi = v;
            break;
        }
    }
    if (hi <= lo) {
        lo = 0;
        hi = 255;
    }
    std::array<uchar, 256> map{};
    for (int v = 0; v < 256; ++v) {
        const int s = std::clamp((v - lo) * 255 / (hi - lo), 0, 255);
        map[v] = static_cast<uchar>(preprocess == 2 ? 255 - s : s);
    }
    for (int y = 0; y < g.height(); ++y) {
        uchar* p = g.scanLine(y);
        for (int x = 0; x < g.width(); ++x)
            p[x] = map[p[x]];
    }
    return g.convertToFormat(QImage::Format_ARGB32);
}

} // namespace pts::ocr
