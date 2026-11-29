// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/PopupPresence.h"

#include <QApplication>
#include <QCursor>
#include <QDebug>
#include <QGuiApplication>
#include <QMetaObject>
#include <QScreen>
#include <QWidget>
#include <utility>

namespace pts {

PopupPresence::PopupPresence(QWidget* popup, QObject* parent) : PopupPresence(popup, Hooks{}, parent)
{
}

PopupPresence::PopupPresence(QWidget* popup, Hooks hooks, QObject* parent)
    : QObject(parent), m_popup(popup), m_hooks(std::move(hooks))
{
    m_clickTimer.setInterval(m_hooks.pollIntervalMs > 0 ? m_hooks.pollIntervalMs : 30);
    connect(&m_clickTimer, &QTimer::timeout, this, &PopupPresence::checkOutsideClick);
}

PopupPresence::~PopupPresence()
{
    stopWatchingOutsideClicks();
}

void PopupPresence::setPolicy(const Policy& policy)
{
    m_policy = policy;
    if (m_popup && m_popup->isVisible())
        watchOutsideClicks();
}

void PopupPresence::onUserMoved(const QPoint& pos)
{
    m_popupPos = pos;
    m_policy.positionMode = QStringLiteral("last");
}

bool PopupPresence::hasActiveModalOrPopup() const
{
    if (m_hooks.hasActiveModalOrPopup)
        return m_hooks.hasActiveModalOrPopup();
    return QApplication::activePopupWidget() != nullptr || QApplication::activeModalWidget() != nullptr;
}

bool PopupPresence::isEscHotkeyActive() const
{
    if (m_hooks.hasEsc)
        return m_hooks.hasEsc();
    return m_escRegistered;
}

void PopupPresence::show()
{
    if (!m_popup)
        return;
    const bool centered = m_policy.positionMode == QStringLiteral("center");
    const bool nearCursor = m_policy.positionMode == QStringLiteral("cursor");
    const QPoint cursor = QCursor::pos();
    const std::optional<QPoint> saved = m_popup->isVisible() ? std::optional<QPoint>(m_popup->pos()) : m_popupPos;
    QScreen* screen = nullptr;
    if (centered || nearCursor)
        screen = QGuiApplication::screenAt(cursor);
    else if (saved)
        screen = QGuiApplication::screenAt(*saved);
    const bool savedOnScreen = saved && screen != nullptr;
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (!screen) // 원격 데스크톱 전환 등으로 화면이 잠깐 없을 때
        return;
    const QRect area = screen->availableGeometry();
    if (m_hooks.fitToAvailableHeight)
        m_hooks.fitToAvailableHeight(qMax(1, area.height()));
    const QSize size = m_popup->size();
    QPoint position;
    if (centered) {
        position = area.center() - QPoint(size.width() / 2, size.height() / 2);
    } else if (nearCursor) {
        // 커서 오른쪽에 공간이 없으면 왼쪽에 표시
        int x = cursor.x() + 24;
        if (x + size.width() > area.right() + 1)
            x = cursor.x() - 24 - size.width();
        position = QPoint(x, cursor.y() - size.height() / 3);
    } else if (savedOnScreen) {
        position = *saved;
    } else {
        position = area.topLeft() + QPoint(30, 30);
    }
    const int x = qBound(area.left(), position.x(), qMax(area.left(), area.right() + 1 - size.width()));
    const int y = qBound(area.top(), position.y(), qMax(area.top(), area.bottom() + 1 - size.height()));
    m_popup->move(x, y);
    const bool gameFg = platform::foregroundGame().foreground;
    if (gameFg) {
        platform::setNoActivate(m_popup, true);
        m_popup->show();
        m_popup->raise();
    } else {
        // 게임이 앞에 없는 상태(트레이 클릭으로 다시 열기 등)에서는 활성화해 ESC 닫기가 바로 동작하게 함
        m_popup->show();
        platform::activateWindow(m_popup);
        m_popup->raise();
    }
    updateEscHotkey(gameFg);
    watchOutsideClicks();
}

void PopupPresence::onPopupHidden()
{
    ++m_popupSeq;
    if (m_popup)
        m_popupPos = m_popup->pos();
    stopWatchingOutsideClicks();
    if (isEscHotkeyActive()) {
        if (m_hooks.unregisterEsc)
            m_hooks.unregisterEsc();
        m_escRegistered = false;
    }
}

void PopupPresence::onForegroundChanged(bool gameForeground)
{
    // 게임이 내려가 있으면 팝업을 보통 창처럼 클릭해서 활성화할 수 있게 함 (그래야 Esc 가 팝업에 들어감).
    // 게임 위에 다시 띄울 때 show() 가 포커스 안 뺏는 상태로 되돌림
    if (!gameForeground && m_popup && m_popup->isVisible())
        platform::setNoActivate(m_popup, false);
    updateEscHotkey(gameForeground);
}

void PopupPresence::onEscHotkey()
{
    if (!m_popup || hasActiveModalOrPopup())
        return;
    m_popup->hide();
}

void PopupPresence::afterModalClosed()
{
    if (!m_popup || !m_popup->isVisible())
        return;
    const bool gameFg = platform::foregroundGame().foreground;
    if (!gameFg)
        platform::activateWindow(m_popup);
    updateEscHotkey(gameFg);
}

void PopupPresence::updateEscHotkey(bool gameForeground)
{
    // ESC: 팝업 떠 있고 게임이 앞에 있을 때만 가로챔 (콤보 펼침/대화상자 열려 있으면 넘겨줌)
    const bool wantEsc = gameForeground && m_popup && m_popup->isVisible() && !hasActiveModalOrPopup();
    const bool hasEsc = isEscHotkeyActive();
    if (wantEsc && !hasEsc) {
        if (m_hooks.registerEsc) {
            const bool ok = m_hooks.registerEsc();
            m_escRegistered = ok;
            if (!ok)
                qWarning() << "ESC hotkey register failed";
        } else {
            m_escRegistered = true;
        }
    } else if (!wantEsc && hasEsc) {
        if (m_hooks.unregisterEsc)
            m_hooks.unregisterEsc();
        m_escRegistered = false;
    }
}

void PopupPresence::watchOutsideClicks()
{
    const quint64 seq = ++m_popupSeq;
    stopWatchingOutsideClicks();
    if (!m_policy.closeOnOutsideClick || !m_popup)
        return;
    if (!platform::watchOutsideMousePress(m_popup, [this, seq](platform::GameClickTarget target) {
            if (hasActiveModalOrPopup())
                return;
            QMetaObject::invokeMethod(this, [this, target, seq]() { onOutsideClick(target, seq); }, Qt::QueuedConnection);
        })) {
        m_mouseWasDown = platform::mouseButtonDown();
        m_clickTimer.start();
    }
}

void PopupPresence::stopWatchingOutsideClicks()
{
    platform::stopWatchingOutsideMousePress();
    m_clickTimer.stop();
}

void PopupPresence::checkOutsideClick()
{
    if (!m_popup)
        return;
    const bool down = platform::mouseButtonDown();
    const bool pressed = down && !m_mouseWasDown;
    m_mouseWasDown = down;
    if (pressed && !m_popup->frameGeometry().contains(QCursor::pos()))
        onOutsideClick(platform::cursorGameClickTarget(), m_popupSeq);
}

void PopupPresence::onOutsideClick(platform::GameClickTarget target, quint64 popupSeq)
{
    using platform::GameClickTarget;
    if (popupSeq != m_popupSeq || !m_popup || !m_popup->isVisible() || hasActiveModalOrPopup())
        return;
    if (target == GameClickTarget::Game) {
        qInfo() << "outside game click -> close";
        m_popup->hide();
    } else if (target == GameClickTarget::GameArea) {
        // 게임과 겹치는 창은 클릭 뒤 게임이 활성화됐을 때만 닫음
        const int delayMs = m_hooks.gameAreaRecheckMs >= 0 ? m_hooks.gameAreaRecheckMs : 150;
        QTimer::singleShot(delayMs, this, [this, popupSeq]() {
            if (platform::foregroundGame().foreground)
                onOutsideClick(platform::GameClickTarget::Game, popupSeq);
        });
    }
}

} // namespace pts
