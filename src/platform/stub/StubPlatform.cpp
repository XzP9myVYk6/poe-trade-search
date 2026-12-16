// SPDX-License-Identifier: GPL-3.0-or-later
// Windows 아닌 환경(개발/테스트용). 게임 감지/키 주입 없음.
#include "platform/KeyNames.h"
#include "platform/Platform.h"

#include <QCursor>
#include <QGuiApplication>
#include <QScreen>
#include <QWidget>
#include <utility>

namespace pts::platform {

namespace {

stub::State g_state;
std::function<void(GameClickTarget)> g_outsideMousePress;

} // namespace

namespace stub {

State& state()
{
    return g_state;
}

void reset()
{
    g_state = State{};
    g_outsideMousePress = {};
}

void setForeground(bool fg, Game game)
{
    g_state.overrideForeground = true;
    g_state.foreground = fg;
    g_state.game = game;
}

bool triggerOutsideMousePress(GameClickTarget target)
{
    if (!g_outsideMousePress)
        return false;
    auto cb = g_outsideMousePress;
    cb(target);
    return true;
}

bool isWatchingOutsideMousePress()
{
    return static_cast<bool>(g_outsideMousePress);
}

} // namespace stub

GameWindow foregroundGame()
{
    // 개발 환경에선 항상 "게임 창 활성"으로 취급해서 클립보드 감시가 돌게 함
    GameWindow w;
    w.found = true;
    if (g_state.overrideForeground) {
        w.foreground = g_state.foreground;
        w.game = g_state.game;
    } else {
        w.foreground = qEnvironmentVariableIsSet("PTS_STUB_FOREGROUND") ? qEnvironmentVariableIntValue("PTS_STUB_FOREGROUND") != 0 : true;
        w.game = qEnvironmentVariable("PTS_STUB_GAME") == QStringLiteral("poe2") ? Game::Poe2 : Game::Poe1;
    }
    w.title = QStringLiteral("stub");
    return w;
}

void focusGame() {}
void sendCopy(bool, int) {}
void sendChat(const QString&, bool) {}

void setNoActivate(QWidget* w, bool on)
{
    g_state.noActivateCalls.push_back({w, on});
    if (w)
        w->setAttribute(Qt::WA_ShowWithoutActivating, on);
}

void activateWindow(QWidget* w)
{
    g_state.activateWindowCalls.push_back(w);
    if (w) {
        w->setAttribute(Qt::WA_ShowWithoutActivating, false);
        w->raise();
        w->activateWindow();
    }
}

bool isAdministrator()
{
    return false;
}

bool gameRunsElevated()
{
    return false;
}

bool startElevated(const QString&, const QString&, QString*)
{
    return false;
}

void createInstanceMutex() {}

GameClickTarget cursorGameClickTarget()
{
    return g_state.cursorTarget;
}

bool watchOutsideMousePress(QWidget* popup, std::function<void(GameClickTarget)> onPress)
{
    ++g_state.watchStartCount;
    if (!g_state.watchHookInstalled)
        return false;
    g_state.watchedPopup = popup;
    g_outsideMousePress = std::move(onPress);
    return true;
}

void stopWatchingOutsideMousePress()
{
    ++g_state.watchStopCount;
    g_state.watchedPopup = nullptr;
    g_outsideMousePress = {};
}

bool mouseButtonDown()
{
    if (g_state.overrideMouse)
        return g_state.mouseDown;
    // 전역 마우스 상태를 못 읽음 -> 우리 창 위 클릭만 앎
    return QGuiApplication::mouseButtons() != Qt::NoButton;
}

int qtKeyToVk(int qtKey)
{
    return keys::qtKeyToVk(qtKey);
}

QString vkName(int vk)
{
    return keys::vkName(vk);
}

GameCaptureArea gameCaptureArea()
{
    const GameWindow fg = foregroundGame();
    GameCaptureArea area;
    area.available = fg.found && fg.foreground;
    return area;
}

QScreen* gameScreen(const GameCaptureArea&)
{
    QScreen* s = QGuiApplication::screenAt(QCursor::pos());
    return s ? s : QGuiApplication::primaryScreen();
}

OcrOutput recognizeText(const QImage&, const QString&)
{
    OcrOutput out;
    out.error = QStringLiteral("글자 인식(OCR)은 Windows 에서만 됩니다.");
    return out;
}

QStringList ocrLanguages()
{
    return {};
}

int ocrMaxImageDimension()
{
    return 0;
}

} // namespace pts::platform
