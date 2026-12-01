// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ToggleLabel.h"

#include <QMouseEvent>

namespace pts {

namespace {
QColor mix(const QColor& a, const QColor& b, double t)
{
    return QColor::fromRgbF(a.redF() * (1 - t) + b.redF() * t, a.greenF() * (1 - t) + b.greenF() * t,
                            a.blueF() * (1 - t) + b.blueF() * t);
}
} // namespace

ToggleLabel::ToggleLabel(QWidget* parent) : QLabel(parent)
{
    setCursor(Qt::PointingHandCursor);
    setTextInteractionFlags(Qt::NoTextInteraction);
    updateStyle();
}

void ToggleLabel::setChecked(bool on)
{
    if (m_checked == on)
        return;
    m_checked = on;
    updateStyle();
    emit toggled(on);
}

void ToggleLabel::setCheckable(bool on)
{
    m_checkable = on;
    setCursor(on ? Qt::PointingHandCursor : Qt::ArrowCursor);
    updateStyle();
}

void ToggleLabel::setStatic(bool on)
{
    m_static = on;
    if (on)
        m_checkable = false;
    setCursor(m_checkable ? Qt::PointingHandCursor : Qt::ArrowCursor);
    updateStyle();
}

void ToggleLabel::setOffDim(double t)
{
    m_offDim = t;
    updateStyle();
}

void ToggleLabel::setColor(const QColor& c)
{
    m_color = c;
    updateStyle();
}

void ToggleLabel::setMarked(bool on)
{
    m_marked = on;
    updateStyle();
}

void ToggleLabel::setItalic(bool on)
{
    m_italic = on;
    updateStyle();
}

QSize ToggleLabel::minimumSizeHint() const
{
    QSize s = QLabel::minimumSizeHint();
    if (wordWrap())
        s.setHeight(fontMetrics().height() + 6);
    return s;
}

void ToggleLabel::changeEvent(QEvent* e)
{
    QLabel::changeEvent(e);
    if (e->type() == QEvent::EnabledChange)
        updateStyle();
}

void ToggleLabel::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::RightButton) {
        if (m_checkable)
            emit rightClicked();
        e->accept();
        return;
    }
    if (e->button() == Qt::LeftButton && m_checkable) {
        setChecked(!m_checked);
        e->accept();
        return;
    }
    QLabel::mousePressEvent(e);
}

void ToggleLabel::updateStyle()
{
    // 섞을 배경: 잠긴 동안(비활성 그룹)은 팔레트 배경이 흰색이라 흐리게 하려다 오히려 밝아짐
    // -> 쓸 수 있을 때 읽어 둔 배경을 씀. 잠기지 않은 줄의 색은 예전과 같음
    if (isEnabled() || !m_bg.isValid())
        m_bg = palette().color(QPalette::Window);
    const QColor bg = m_bg;
    const QColor base = m_color.isValid() ? m_color : palette().color(QPalette::WindowText);
    // 잠긴 줄(수정 가능일 때 복제 줄 등)은 켜져 있어도 검색에 안 들어가므로 켜진 상자를 안 보여 줌
    const bool enabled = isEnabled();
    const bool on = m_checked && m_checkable && enabled;
    // 꺼진 쪽은 배경 쪽으로 45% 섞어서 흐리게 (색은 남김)
    const QColor fg = on || (m_static && enabled) ? base : mix(base, bg, m_checkable && enabled ? m_offDim : 0.6);
    const QString box = on ? QStringLiteral("background:rgba(255,255,255,24); border:1px solid rgba(255,255,255,60);")
                           : QStringLiteral("background:transparent; border:1px solid transparent;");
    const QString mark = m_marked ? QStringLiteral("border-left:3px solid #c8a04a;") : QString();
    setStyleSheet(QStringLiteral("QLabel{color:%1; %2 %3 border-radius:3px; padding:1px 5px; %4}")
                      .arg(fg.name(), box, mark, m_italic ? QStringLiteral("font-style:italic;") : QString()));
}

} // namespace pts
