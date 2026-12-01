// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/LineIcons.h"

#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QtMath>

#include <functional>

namespace pts::icons {

namespace {

constexpr qreal kSize = 16; // 논리 크기

QIcon render(const std::function<void(QPainter&)>& paint)
{
    QIcon icon;
    // Windows 125%/150%/175% 에서 2x 를 줄여 그려 흐려지지 않게 소수 배율도 넣음
    for (const qreal scale : {1.0, 1.25, 1.5, 1.75, 2.0, 3.0}) {
        QPixmap pm(qRound(kSize * scale), qRound(kSize * scale));
        pm.setDevicePixelRatio(scale);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        paint(p);
        p.end();
        icon.addPixmap(pm);
    }
    return icon;
}

QPointF polar(qreal r, qreal deg)
{
    const qreal a = qDegreesToRadians(deg);
    return {kSize / 2 + r * qCos(a), kSize / 2 - r * qSin(a)};
}

} // namespace

QIcon gear(const QColor& color)
{
    return render([&](QPainter& p) {
        // 톱니 8개: 뿌리 반지름 5.3, 끝 반지름 7.3, 가운데 구멍 2.3
        constexpr int kTeeth = 8;
        constexpr qreal kRoot = 5.3, kTip = 7.3, kHole = 2.3;
        QPolygonF outline;
        for (int i = 0; i < kTeeth; ++i) {
            const qreal a = i * 360.0 / kTeeth;
            outline << polar(kRoot, a - 22.5) << polar(kRoot, a - 13) << polar(kTip, a - 8) << polar(kTip, a + 8)
                    << polar(kRoot, a + 13);
        }
        QPainterPath path;
        path.setFillRule(Qt::OddEvenFill);
        path.addPolygon(outline);
        path.closeSubpath();
        path.addEllipse(QPointF(kSize / 2, kSize / 2), kHole, kHole);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawPath(path);
    });
}

QIcon reload(const QColor& color)
{
    return render([&](QPainter& p) {
        // 오른쪽 위가 트인 원호(30° 에서 반시계로 300°) + 끝(330°)에 접선 방향 화살촉
        constexpr qreal kRadius = 5.2, kStart = 30, kSpan = 300;
        QPen pen(color, 1.7, Qt::SolidLine, Qt::RoundCap);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        const QRectF box(kSize / 2 - kRadius, kSize / 2 - kRadius, 2 * kRadius, 2 * kRadius);
        p.drawArc(box, qRound(kStart * 16), qRound(kSpan * 16));
        const qreal end = qDegreesToRadians(kStart + kSpan);
        const QPointF tip = polar(kRadius, kStart + kSpan);
        const QPointF dir(-qSin(end), -qCos(end)); // 반시계 접선 (화면 좌표)
        const QPointF normal(-dir.y(), dir.x());
        QPolygonF head;
        head << tip + dir * 2.6 << tip + normal * 2.4 << tip - normal * 2.4;
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawPolygon(head);
    });
}

} // namespace pts::icons
