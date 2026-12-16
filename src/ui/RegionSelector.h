// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QImage>
#include <QPoint>
#include <QRect>
#include <QTimer>
#include <QWidget>

class QScreen;

namespace pts {

// 캡처해 둔 화면 한 장을 전체 화면으로 덮어 보여주고 드래그로 영역을 고름.
// 결과는 캡처 이미지 픽셀 좌표. Esc / 오른쪽 클릭 = 취소
class RegionSelector : public QWidget {
    Q_OBJECT
public:
    RegionSelector(QScreen* screen, const QImage& shot, const QString& hint);

signals:
    void selected(const QRect& imageRect);
    void canceled();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    QRect selection() const { return QRect(m_from, m_to).normalized(); }
    void finish(bool ok);

    QImage m_shot;
    QString m_hint;
    QPoint m_from;
    QPoint m_to;
    bool m_dragging = false;
    bool m_done = false;
};

// 글자 인식할 영역을 잠깐 테두리로 보여 줌. 클릭·포커스를 가져가지 않고, 테두리는 영역 바깥에 그려서 캡처에 안 들어감
class RegionHighlight : public QWidget {
    Q_OBJECT
public:
    RegionHighlight();
    void flash(const QRect& globalRect, int ms); // 전역 논리 좌표

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QTimer m_timer;
};

} // namespace pts
