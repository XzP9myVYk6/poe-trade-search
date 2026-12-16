// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/RegionSelector.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QWindow>

namespace pts {

RegionSelector::RegionSelector(QScreen* screen, const QImage& shot, const QString& hint)
    : QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool), m_shot(shot), m_hint(hint)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setCursor(Qt::CrossCursor);
    setMouseTracking(true);
    winId(); // 창 핸들을 만들어야 화면을 지정할 수 있음
    if (screen && windowHandle())
        windowHandle()->setScreen(screen);
    if (screen)
        setGeometry(screen->geometry());
}

void RegionSelector::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.drawImage(rect(), m_shot);
    const QRect sel = selection();
    QPainterPath dim;
    dim.addRect(rect());
    if (m_dragging && !sel.isEmpty()) {
        QPainterPath hole;
        hole.addRect(sel);
        dim = dim.subtracted(hole);
    }
    p.fillPath(dim, QColor(0, 0, 0, 120));
    if (m_dragging && !sel.isEmpty()) {
        p.setPen(QPen(QColor(0xe0, 0xb0, 0x50), 2));
        p.drawRect(sel.adjusted(0, 0, -1, -1));
    }

    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 1.3);
    p.setFont(f);
    const QRect textRect = p.fontMetrics().boundingRect(m_hint).adjusted(-14, -8, 14, 8);
    const QRect box(QPoint((width() - textRect.width()) / 2, 40), textRect.size());
    p.fillRect(box, QColor(20, 18, 16, 230));
    p.setPen(QColor(0xf0, 0xd0, 0x90));
    p.drawText(box, Qt::AlignCenter, m_hint);
}

void RegionSelector::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::RightButton) {
        finish(false);
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;
    m_dragging = true;
    m_from = m_to = e->position().toPoint();
    update();
}

void RegionSelector::mouseMoveEvent(QMouseEvent* e)
{
    if (!m_dragging)
        return;
    m_to = e->position().toPoint();
    update();
}

void RegionSelector::mouseReleaseEvent(QMouseEvent* e)
{
    if (!m_dragging || e->button() != Qt::LeftButton)
        return;
    m_to = e->position().toPoint();
    m_dragging = false;
    const QRect sel = selection();
    if (sel.width() < 12 || sel.height() < 12) { // 그냥 클릭: 다시 드래그
        update();
        return;
    }
    finish(true);
}

void RegionSelector::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape)
        finish(false);
}

void RegionSelector::finish(bool ok)
{
    if (m_done)
        return;
    m_done = true;
    if (ok && width() > 0 && height() > 0) {
        // 창 좌표 -> 캡처 이미지 픽셀 (화면 배율이 100% 가 아니면 이미지가 더 큼)
        const double sx = static_cast<double>(m_shot.width()) / width();
        const double sy = static_cast<double>(m_shot.height()) / height();
        const QRect sel = selection();
        const QRect img = QRect(qRound(sel.x() * sx), qRound(sel.y() * sy), qRound(sel.width() * sx),
                                qRound(sel.height() * sy))
                              .intersected(m_shot.rect());
        emit selected(img);
    } else {
        emit canceled();
    }
    close();
}

namespace {
constexpr int kHighlightGap = 3; // 영역과 테두리 사이 (캡처 영역에 안 겹치게)
constexpr int kHighlightPen = 2;
} // namespace

RegionHighlight::RegionHighlight()
    : QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool | Qt::WindowTransparentForInput
                           | Qt::WindowDoesNotAcceptFocus)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &QWidget::hide);
}

void RegionHighlight::flash(const QRect& globalRect, int ms)
{
    if (globalRect.isEmpty())
        return;
    const int pad = kHighlightGap + kHighlightPen;
    setGeometry(globalRect.adjusted(-pad, -pad, pad, pad));
    show();
    raise();
    update();
    m_timer.start(ms);
}

void RegionHighlight::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(QPen(QColor(0xe0, 0xb0, 0x50, 220), kHighlightPen));
    p.setBrush(Qt::NoBrush);
    const int half = kHighlightPen / 2;
    p.drawRect(rect().adjusted(half, half, -half, -half));
}

} // namespace pts
