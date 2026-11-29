// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "platform/Platform.h"

#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <functional>
#include <optional>

class QWidget;

namespace pts {

// 팝업의 위치, 포커스(WS_EX_NOACTIVATE), ESC 전역 단축키, 바깥 클릭 닫기, 모달 복원 정책을 전담
class PopupPresence : public QObject {
    Q_OBJECT
public:
    struct Policy {
        QString positionMode; // "center", "cursor", 그 외엔 마지막 위치/기본 위치
        bool closeOnOutsideClick = true;
    };

    struct Hooks {
        std::function<void(int)> fitToAvailableHeight;
        std::function<bool()> registerEsc;
        std::function<void()> unregisterEsc;
        std::function<bool()> hasEsc;
        std::function<bool()> hasActiveModalOrPopup;
        int gameAreaRecheckMs = 150;
        int pollIntervalMs = 30;
    };

    explicit PopupPresence(QWidget* popup, QObject* parent = nullptr);
    PopupPresence(QWidget* popup, Hooks hooks, QObject* parent = nullptr);
    ~PopupPresence() override;

    void setPolicy(const Policy& policy);
    const Policy& policy() const { return m_policy; }
    void setSavedPosition(std::optional<QPoint> pos) { m_popupPos = pos; }
    void onUserMoved(const QPoint& pos);

    void show();
    void onPopupHidden();
    void onForegroundChanged(bool gameForeground);
    void onEscHotkey();
    void afterModalClosed();
    void updateEscHotkey(bool gameForeground);
    void watchOutsideClicks();
    void stopWatchingOutsideClicks();

    bool hasActiveModalOrPopup() const;
    bool isEscHotkeyActive() const;
    std::optional<QPoint> savedPosition() const { return m_popupPos; }

private:
    void checkOutsideClick();
    void onOutsideClick(platform::GameClickTarget target, quint64 popupSeq);

    QPointer<QWidget> m_popup;
    Hooks m_hooks;
    Policy m_policy;
    QTimer m_clickTimer;
    bool m_mouseWasDown = false;
    bool m_escRegistered = false;
    quint64 m_popupSeq = 0;
    std::optional<QPoint> m_popupPos;
};

} // namespace pts
