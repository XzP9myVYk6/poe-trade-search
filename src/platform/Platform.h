// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/RewardOcr.h"
#include "core/Types.h"

#include <QRect>
#include <QString>
#include <QStringList>
#include <QVector>
#include <functional>

class QImage;
class QScreen;
class QWidget;

namespace pts::platform {

struct GameWindow {
    bool found = false;
    bool foreground = false;
    Game game = Game::Poe1; // 창 제목 "Path of Exile 2" 면 Poe2
    QString title;
};

// 현재 포그라운드 창이 PoE(클래스 POEWindowClass)인지
GameWindow foregroundGame();

struct GameCaptureArea {
    bool available = false; // 게임 창이 화면에 보이고 다른 앱에 가려지지 않음
    quintptr monitor = 0;   // Windows: HMONITOR (0 = 모름 -> 커서 화면)
    QString monitorName;    // Windows: MONITORINFOEXW.szDevice (Qt6 QScreen::name() 은 모니터 이름일 수 있어 보조로만)
    QPoint monitorTopLeft;  // Windows: 모니터 왼쪽 위 (물리 픽셀, Qt6 QScreen::geometry().topLeft() 와 같음)
    QRect clientOnMonitor;  // 모니터 왼쪽 위 기준 물리 픽셀 (비어 있으면 화면 전체)
};

// PoE 창을 앞으로
void focusGame();
// PoE 창이 있는 모니터와 그 모니터 기준 클라이언트 영역.
// 창이 없거나 최소화됐거나 다른 프로그램이 전면에 있으면 available=false
GameCaptureArea gameCaptureArea();
// area 의 모니터에 해당하는 QScreen (못 찾으면 nullptr). monitor 가 0 이면 커서가 있는 화면
QScreen* gameScreen(const GameCaptureArea& area);

// 키 입력 주입 (Windows SendInput)
// Ctrl+C / Ctrl+Alt+C. hotkeyVk = 누르고 있는 단축키 글자 키 (게임도 raw input 으로 받으므로 먼저 뗌)
void sendCopy(bool advanced, int hotkeyVk = 0);
// 채팅 명령 1개: Enter(또는 Ctrl+Enter=마지막 귓말 답장) -> 텍스트 -> Enter
void sendChat(const QString& text, bool replyToLastWhisper);

// 포커스 안 뺏는 팝업 (WS_EX_NOACTIVATE)
void setNoActivate(QWidget* w, bool on);
// 입력칸 클릭했을 때 진짜로 활성화
void activateWindow(QWidget* w);

bool isAdministrator();
bool gameRunsElevated();
bool startElevated(const QString& executable, const QString& arguments, QString* error);

// 실행 중 표시용 이름 있는 뮤텍스 (설치 프로그램 AppMutex=PoeTradeSearchQt_Running 이 확인)
void createInstanceMutex();

// 지금 마우스 버튼(좌/우/가운데)이 눌려 있는지 (전역). 팝업 바깥 클릭 감지용
bool mouseButtonDown();

enum class GameClickTarget { OutsideGame, GameArea, Game };
GameClickTarget cursorGameClickTarget();

// 팝업 밖 버튼 누름의 위치를 누른 시점에 판정. 등록 실패 시 호출자가 폴링으로 대체.
bool watchOutsideMousePress(QWidget* popup, std::function<void(GameClickTarget)> onPress);
void stopWatchingOutsideMousePress();

// Qt 키 -> Windows VK (단축키 입력 상자용). Windows 에선 nativeVirtualKey 를 우선 씀
int qtKeyToVk(int qtKey);
QString vkName(int vk);

// 화면 글자 인식 (Windows.Media.Ocr). 블로킹이라 작업 스레드에서 부를 것. lang 비우면 사용자 언어
using OcrOutput = ::pts::OcrOutput;
OcrOutput recognizeText(const QImage& image, const QString& lang);
QStringList ocrLanguages(); // 설치된 OCR 언어 태그 ("ko", "en-US" ...)
int ocrMaxImageDimension(); // 모르면 0

// 테스트 제어용 훅 (StubPlatform.cpp 에서만 구현; WinPlatform.cpp 는 변경하지 않음)
namespace stub {

struct NoActivateCall {
    QWidget* widget = nullptr;
    bool on = false;
};

struct State {
    bool overrideForeground = false;
    bool foreground = true;
    Game game = Game::Poe1;
    bool watchHookInstalled = false;
    bool overrideMouse = false;
    bool mouseDown = false;
    GameClickTarget cursorTarget = GameClickTarget::Game;

    QVector<NoActivateCall> noActivateCalls;
    QVector<QWidget*> activateWindowCalls;
    QWidget* watchedPopup = nullptr;
    int watchStartCount = 0;
    int watchStopCount = 0;
};

State& state();
void reset();
void setForeground(bool fg, Game game = Game::Poe1);
bool triggerOutsideMousePress(GameClickTarget target);
bool isWatchingOutsideMousePress();

} // namespace stub

} // namespace pts::platform
