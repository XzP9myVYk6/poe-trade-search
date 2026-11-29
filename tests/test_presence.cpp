// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/PopupPresence.h"
#include "platform/Platform.h"

#include <QTest>
#include <QWidget>

using namespace pts;
using pts::platform::GameClickTarget;

class TestPresence : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        platform::stub::reset();
        platform::stub::state().watchHookInstalled = true;
    }

    void showRespectsGameForeground()
    {
        QWidget popup;
        popup.resize(400, 300);

        int escAdds = 0;
        int escRemoves = 0;
        bool escActive = false;
        int fitCalls = 0;

        PopupPresence::Hooks hooks;
        hooks.fitToAvailableHeight = [&](int h) {
            QVERIFY(h >= 1);
            ++fitCalls;
        };
        hooks.registerEsc = [&]() {
            ++escAdds;
            escActive = true;
            return true;
        };
        hooks.unregisterEsc = [&]() {
            ++escRemoves;
            escActive = false;
        };
        hooks.hasEsc = [&]() { return escActive; };

        PopupPresence presence(&popup, hooks);
        presence.setPolicy({QStringLiteral("center"), true});

        // 1) 게임이 포그라운드일 때: noActivate(true) + ESC 단축키 등록 + activateWindow 호출 안 함
        platform::stub::setForeground(true);
        presence.show();

        QVERIFY(popup.isVisible());
        QCOMPARE(fitCalls, 1);
        QCOMPARE(platform::stub::state().noActivateCalls.size(), 1);
        QCOMPARE(platform::stub::state().noActivateCalls.last().widget, &popup);
        QCOMPARE(platform::stub::state().noActivateCalls.last().on, true);
        QVERIFY(platform::stub::state().activateWindowCalls.isEmpty());
        QCOMPARE(escAdds, 1);
        QCOMPARE(escRemoves, 0);
        QVERIFY(presence.isEscHotkeyActive());
        QVERIFY(platform::stub::isWatchingOutsideMousePress());

        // 숨김 정리
        popup.hide();
        presence.onPopupHidden();
        QCOMPARE(escRemoves, 1);
        QVERIFY(!presence.isEscHotkeyActive());
        QVERIFY(!platform::stub::isWatchingOutsideMousePress());

        // 2) 게임이 포그라운드가 아닐 때 (v0.0.55): activateWindow 호출 + ESC 단축키 미등록
        platform::stub::state().noActivateCalls.clear();
        platform::stub::state().activateWindowCalls.clear();
        platform::stub::setForeground(false);
        presence.show();

        QVERIFY(popup.isVisible());
        QCOMPARE(platform::stub::state().activateWindowCalls.size(), 1);
        QCOMPARE(platform::stub::state().activateWindowCalls.last(), &popup);
        QVERIFY(platform::stub::state().noActivateCalls.isEmpty());
        QCOMPARE(escAdds, 1);
        QVERIFY(!presence.isEscHotkeyActive());
    }

    void foregroundLostClearsNoActivateAndRemovesEsc()
    {
        QWidget popup;
        popup.resize(400, 300);

        bool escActive = false;
        int escRemoves = 0;
        PopupPresence::Hooks hooks;
        hooks.registerEsc = [&]() {
            escActive = true;
            return true;
        };
        hooks.unregisterEsc = [&]() {
            ++escRemoves;
            escActive = false;
        };
        hooks.hasEsc = [&]() { return escActive; };

        PopupPresence presence(&popup, hooks);
        presence.setPolicy({QStringLiteral("center"), true});

        platform::stub::setForeground(true);
        presence.show();
        QVERIFY(presence.isEscHotkeyActive());
        platform::stub::state().noActivateCalls.clear();

        // v0.0.55: 팝업이 떠 있는 상태에서 게임이 내려가면 noActivate(false) + ESC 해제
        presence.onForegroundChanged(false);

        QCOMPARE(platform::stub::state().noActivateCalls.size(), 1);
        QCOMPARE(platform::stub::state().noActivateCalls.last().widget, &popup);
        QCOMPARE(platform::stub::state().noActivateCalls.last().on, false);
        QCOMPARE(escRemoves, 1);
        QVERIFY(!presence.isEscHotkeyActive());
    }

    void afterModalClosedRestoresByGameForeground()
    {
        QWidget popup;
        popup.resize(400, 300);

        bool escActive = false;
        bool modalActive = false;
        PopupPresence::Hooks hooks;
        hooks.registerEsc = [&]() {
            escActive = true;
            return true;
        };
        hooks.unregisterEsc = [&]() {
            escActive = false;
        };
        hooks.hasEsc = [&]() { return escActive; };
        hooks.hasActiveModalOrPopup = [&]() { return modalActive; };

        PopupPresence presence(&popup, hooks);
        presence.setPolicy({QStringLiteral("center"), true});

        // 게임 포그라운드에서 팝업 표시 -> 모달 열림(ESC 해제) -> 모달 닫힘 (게임 여전히 포그라운드)
        platform::stub::setForeground(true);
        presence.show();
        QVERIFY(presence.isEscHotkeyActive());

        modalActive = true;
        presence.onForegroundChanged(true);
        QVERIFY(!presence.isEscHotkeyActive());

        platform::stub::state().activateWindowCalls.clear();
        modalActive = false;
        presence.afterModalClosed();
        QVERIFY(platform::stub::state().activateWindowCalls.isEmpty());
        QVERIFY(presence.isEscHotkeyActive());

        // 모달 닫힐 때 게임이 비포그라운드면 팝업 활성화 + ESC 해제
        platform::stub::setForeground(false);
        presence.afterModalClosed();
        QCOMPARE(platform::stub::state().activateWindowCalls.size(), 1);
        QCOMPARE(platform::stub::state().activateWindowCalls.last(), &popup);
        QVERIFY(!presence.isEscHotkeyActive());
    }

    void escHotkeyIgnoresActiveModalOrPopup()
    {
        QWidget popup;
        popup.resize(300, 200);

        bool modalActive = true;
        PopupPresence::Hooks hooks;
        hooks.hasActiveModalOrPopup = [&]() { return modalActive; };

        PopupPresence presence(&popup, hooks);
        platform::stub::setForeground(true);
        presence.show();
        QVERIFY(popup.isVisible());

        presence.onEscHotkey();
        QVERIFY(popup.isVisible()); // 콤보/모달 열려 있으면 숨기지 않음

        modalActive = false;
        presence.onEscHotkey();
        QVERIFY(!popup.isVisible());
    }

    void outsideClickPolicyAndSequenceGuard()
    {
        QWidget popup;
        popup.resize(400, 300);

        PopupPresence::Hooks hooks;
        hooks.gameAreaRecheckMs = 40;
        PopupPresence presence(&popup, hooks);
        presence.setPolicy({QStringLiteral("center"), true});

        // 1) OutsideGame: 팝업 유지
        platform::stub::setForeground(true);
        presence.show();
        QVERIFY(platform::stub::triggerOutsideMousePress(GameClickTarget::OutsideGame));
        QCoreApplication::processEvents();
        QVERIFY(popup.isVisible());

        // 2) Game: 즉시 닫힘
        QVERIFY(platform::stub::triggerOutsideMousePress(GameClickTarget::Game));
        QTRY_VERIFY(!popup.isVisible());
        presence.onPopupHidden();

        // 3) GameArea + 게임 비포그라운드 유지: 재확인 뒤에도 팝업 유지
        platform::stub::setForeground(false);
        presence.show();
        QVERIFY(platform::stub::triggerOutsideMousePress(GameClickTarget::GameArea));
        QTest::qWait(80);
        QVERIFY(popup.isVisible());

        // 4) GameArea + 재확인 시점에 게임 포그라운드: 닫힘
        QVERIFY(platform::stub::triggerOutsideMousePress(GameClickTarget::GameArea));
        QCoreApplication::processEvents();
        platform::stub::setForeground(true);
        QTRY_VERIFY_WITH_TIMEOUT(!popup.isVisible(), 300);
        presence.onPopupHidden();

        // 5) GameArea 지연 재확인 도중 숨겼다가 다시 띄우면 예전 seq 는 무시되어 팝업 유지
        platform::stub::setForeground(false);
        presence.show();
        QVERIFY(platform::stub::triggerOutsideMousePress(GameClickTarget::GameArea));
        QCoreApplication::processEvents(); // GameArea -> 40ms singleShot 예약됨

        popup.hide();
        presence.onPopupHidden();
        platform::stub::setForeground(true);
        presence.show(); // 새 seq 발급

        QTest::qWait(80); // 이전 seq 타이머 만료 후에도 새 팝업은 유지되어야 함
        QVERIFY(popup.isVisible());
    }

    void remembersUserMovedPosition()
    {
        QWidget popup;
        popup.resize(300, 200);

        PopupPresence presence(&popup);
        presence.setPolicy({QStringLiteral("center"), true});
        platform::stub::setForeground(false);
        presence.show();

        const QPoint moved(140, 120);
        popup.move(moved);
        presence.onUserMoved(moved);
        QCOMPARE(presence.policy().positionMode, QStringLiteral("last"));
        QVERIFY(presence.savedPosition().has_value());
        QCOMPARE(*presence.savedPosition(), moved);

        popup.hide();
        presence.onPopupHidden();
        presence.show();
        QCOMPARE(popup.pos(), moved);

        // 재시작 후 저장된 위치 복원 시뮬레이션
        QWidget popup2;
        popup2.resize(300, 200);
        PopupPresence presence2(&popup2);
        presence2.setSavedPosition(moved);
        presence2.setPolicy({QStringLiteral("last"), true});
        presence2.show();
        QCOMPARE(popup2.pos(), moved);
    }
};

QTEST_MAIN(TestPresence)
#include "test_presence.moc"
