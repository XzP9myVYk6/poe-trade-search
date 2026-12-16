// SPDX-License-Identifier: GPL-3.0-or-later
// Windows 구현 (원본 Functions.cs Native 클래스 대응)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include "platform/KeyNames.h"
#include "platform/Platform.h"
#ifdef PTS_WINOCR
#include "platform/win/WinOcr.h"
#endif

#include <QCursor>
#include <QDir>
#include <QGuiApplication>
#include <QImage>
#include <QScreen>
#include <QWidget>
#include <QtGui/qscreen_platform.h> // QNativeInterface::QWindowsScreen (HMONITOR)
#include <string>
#include <utility>
#include <vector>

namespace pts::platform {

namespace {

const wchar_t* kPoeClass = L"POEWindowClass";

QString windowTitle(HWND h)
{
    wchar_t buf[256] = {};
    const int n = GetWindowTextW(h, buf, 255);
    return QString::fromWCharArray(buf, n > 0 ? n : 0);
}

bool isPoeWindow(HWND h)
{
    if (!h)
        return false;
    wchar_t cls[64] = {};
    GetClassNameW(h, cls, 63);
    return wcscmp(cls, kPoeClass) == 0;
}

Game gameFromTitle(const QString& t)
{
    return t.contains(QStringLiteral("Path of Exile 2")) ? Game::Poe2 : Game::Poe1;
}

void pushKey(std::vector<INPUT>& v, WORD vk, bool up)
{
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    // 오른쪽 Alt/Ctrl, Win, 방향키 같은 확장 키는 EXTENDEDKEY 를 붙여야 게임이 왼쪽 키로 착각하지 않음
    // (안 붙이면 오른쪽 Alt 를 뗀 게 안 먹어서 채팅 Enter 가 Alt+Enter 로 들어감)
    const UINT sc = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX);
    in.ki.wScan = static_cast<WORD>(sc & 0xFF);
    in.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | ((sc & 0xFF00) == 0xE000 ? KEYEVENTF_EXTENDEDKEY : 0);
    v.push_back(in);
}

bool isDown(int vk)
{
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

GameClickTarget gameClickTarget(POINT point, HWND hitWindow)
{
    if (isPoeWindow(hitWindow))
        return GameClickTarget::Game;

    const HWND foreground = GetForegroundWindow();
    const bool poeForeground = isPoeWindow(foreground);
    const HWND game = poeForeground ? foreground : FindWindowW(kPoeClass, nullptr);
    RECT bounds = {};
    if (!game || !GetWindowRect(game, &bounds) || !PtInRect(&bounds, point))
        return GameClickTarget::OutsideGame;
    // 게임이 전면에 있을 때만 게임 영역 위의 항상 위 오버레이를 게임 클릭으로 판정
    if (poeForeground && hitWindow && (GetWindowLongPtrW(hitWindow, GWL_EXSTYLE) & WS_EX_TOPMOST))
        return GameClickTarget::Game;
    return GameClickTarget::GameArea;
}

HHOOK outsideMouseHook = nullptr;
HWND watchedPopup = nullptr;
std::function<void(GameClickTarget)> outsideMousePress;

LRESULT CALLBACK onMouseInput(int code, WPARAM message, LPARAM data)
{
    if (code == HC_ACTION && outsideMousePress &&
        (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN)) {
        const POINT point = reinterpret_cast<const MSLLHOOKSTRUCT*>(data)->pt;
        const HWND hitWindow = GetAncestor(WindowFromPoint(point), GA_ROOT);
        if (hitWindow != watchedPopup) {
            const auto target = gameClickTarget(point, hitWindow);
            if (target != GameClickTarget::OutsideGame)
                outsideMousePress(target);
        }
    }
    return CallNextHookEx(nullptr, code, message, data);
}

} // namespace

GameWindow foregroundGame()
{
    GameWindow w;
    HWND fg = GetForegroundWindow();
    if (isPoeWindow(fg)) {
        w.found = true;
        w.foreground = true;
        w.title = windowTitle(fg);
        w.game = gameFromTitle(w.title);
        return w;
    }
    HWND any = FindWindowW(kPoeClass, nullptr);
    if (any) {
        w.found = true;
        w.title = windowTitle(any);
        w.game = gameFromTitle(w.title);
    }
    return w;
}

void focusGame()
{
    if (HWND h = FindWindowW(kPoeClass, nullptr))
        SetForegroundWindow(h);
}

GameCaptureArea gameCaptureArea()
{
    const HWND fg = GetForegroundWindow();
    const bool fgPoe = isPoeWindow(fg);
    DWORD fgPid = 0;
    const bool fgSelf = fg && GetWindowThreadProcessId(fg, &fgPid) && fgPid == GetCurrentProcessId();
    if (!fgPoe && !fgSelf)
        return {};
    const HWND h = fgPoe ? fg : FindWindowW(kPoeClass, nullptr);
    RECT client{};
    if (!h || !IsWindowVisible(h) || IsIconic(h) || !GetClientRect(h, &client))
        return {};
    const int cw = client.right - client.left;
    const int ch = client.bottom - client.top;
    if (cw <= 0 || ch <= 0)
        return {};
    POINT origin{0, 0};
    if (!ClientToScreen(h, &origin))
        return {};
    const HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTONULL);
    if (!mon)
        return {};
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi))
        return {};
    // 창 모드라 위치가 바뀌어도 매번 다시 구함. Qt6 는 모니터별 DPI 인식이라 모두 물리 픽셀
    const QRect onMonitor(origin.x - mi.rcMonitor.left, origin.y - mi.rcMonitor.top, cw, ch);
    const QRect monitor(0, 0, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top);
    if (!onMonitor.intersects(monitor))
        return {};
    GameCaptureArea area;
    area.available = true;
    area.monitor = reinterpret_cast<quintptr>(mon);
    area.monitorName = QString::fromWCharArray(mi.szDevice);
    area.monitorTopLeft = QPoint(mi.rcMonitor.left, mi.rcMonitor.top);
    area.clientOnMonitor = onMonitor;
    return area;
}

QScreen* gameScreen(const GameCaptureArea& area)
{
    const QList<QScreen*> screens = QGuiApplication::screens();
    if (!area.monitor) {
        QScreen* s = QGuiApplication::screenAt(QCursor::pos());
        return s ? s : QGuiApplication::primaryScreen();
    }
    // 1) HMONITOR 그대로 (가장 정확)
    for (QScreen* s : screens) {
        const auto* native = s ? s->nativeInterface<QNativeInterface::QWindowsScreen>() : nullptr;
        if (native && reinterpret_cast<quintptr>(native->handle()) == area.monitor)
            return s;
    }
    // 2) 장치 이름 (Qt 버전에 따라 QScreen::name() 이 \\.\DISPLAY1 일 때)
    for (QScreen* s : screens) {
        if (s && s->name().compare(area.monitorName, Qt::CaseInsensitive) == 0)
            return s;
    }
    // 3) 모니터 왼쪽 위 (Qt6 는 화면 위치를 물리 좌표 그대로 둠)
    for (QScreen* s : screens) {
        if (s && s->geometry().topLeft() == area.monitorTopLeft)
            return s;
    }
    return nullptr;
}

void sendCopy(bool advanced, int hotkeyVk)
{
    std::vector<INPUT> v;
    // 단축키 글자 키(Alt+V 의 V 등)는 게임이 raw input 으로 눌린 채로 보므로 먼저 뗌 (EE2 도 단축키 키를 떼고 복사)
    if (hotkeyVk > 0 && isDown(hotkeyVk))
        pushKey(v, static_cast<WORD>(hotkeyVk), true);
    // 단축키 누르느라 잡고 있는 Shift/Win(+고급이 아니면 Alt)은 떼고 보냄
    for (int vk : {VK_LSHIFT, VK_RSHIFT, VK_LWIN, VK_RWIN}) {
        if (isDown(vk))
            pushKey(v, static_cast<WORD>(vk), true);
    }
    if (!advanced) {
        for (int vk : {VK_LMENU, VK_RMENU}) {
            if (isDown(vk))
                pushKey(v, static_cast<WORD>(vk), true);
        }
    }
    pushKey(v, VK_CONTROL, false);
    if (advanced)
        pushKey(v, VK_MENU, false);
    pushKey(v, 'C', false);
    pushKey(v, 'C', true);
    SendInput(static_cast<UINT>(v.size()), v.data(), sizeof(INPUT));
    // 수식키를 한꺼번에 떼면 게임이 C 를 처리할 때 Ctrl/Alt 가 이미 떨어진 상태로 볼 수 있어 잠깐 두고 뗌 (EE2: 10ms)
    Sleep(15);
    v.clear();
    if (advanced)
        pushKey(v, VK_MENU, true);
    pushKey(v, VK_CONTROL, true);
    SendInput(static_cast<UINT>(v.size()), v.data(), sizeof(INPUT));
}

void sendChat(const QString& text, bool replyToLastWhisper)
{
    std::vector<INPUT> v;
    // 단축키 누르느라 잡고 있는 수식키 떼기
    for (int vk : {VK_LSHIFT, VK_RSHIFT, VK_LMENU, VK_RMENU, VK_LCONTROL, VK_RCONTROL, VK_LWIN, VK_RWIN}) {
        if (isDown(vk))
            pushKey(v, static_cast<WORD>(vk), true);
    }
    // 채팅창 열기 (Ctrl+Enter = "@마지막귓말상대 " 가 채워진 채로 열림)
    if (replyToLastWhisper)
        pushKey(v, VK_CONTROL, false);
    pushKey(v, VK_RETURN, false);
    pushKey(v, VK_RETURN, true);
    if (replyToLastWhisper)
        pushKey(v, VK_CONTROL, true);
    SendInput(static_cast<UINT>(v.size()), v.data(), sizeof(INPUT));
    // 빈 본문이면 채팅창(귓말 답장 등)만 열고 전송 Enter 는 생략
    if (text.isEmpty())
        return;
    Sleep(40);

    v.clear();
    if (!replyToLastWhisper) {
        // 쓰다 만 글이 있으면 덮어쓰기
        pushKey(v, VK_CONTROL, false);
        pushKey(v, 'A', false);
        pushKey(v, 'A', true);
        pushKey(v, VK_CONTROL, true);
    }
    // 유니코드 직접 입력 (한글 IME 상태와 무관)
    auto unicode = [&v](char16_t ch, bool up) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = 0;
        in.ki.wScan = static_cast<WORD>(ch);
        in.ki.dwFlags = KEYEVENTF_UNICODE | (up ? KEYEVENTF_KEYUP : 0);
        v.push_back(in);
    };
    const std::u16string w = text.toStdU16String();
    for (size_t i = 0; i < w.size(); ++i) {
        const char16_t ch = w[i];
        if (ch >= 0xD800 && ch <= 0xDBFF && i + 1 < w.size()) {
            // 서로게이트 쌍은 둘 다 누르고 둘 다 뗌
            const char16_t lo = w[++i];
            unicode(ch, false);
            unicode(lo, false);
            unicode(ch, true);
            unicode(lo, true);
        } else {
            unicode(ch, false);
            unicode(ch, true);
        }
    }
    SendInput(static_cast<UINT>(v.size()), v.data(), sizeof(INPUT));
    Sleep(20);

    v.clear();
    pushKey(v, VK_RETURN, false);
    pushKey(v, VK_RETURN, true);
    SendInput(static_cast<UINT>(v.size()), v.data(), sizeof(INPUT));
}

void setNoActivate(QWidget* w, bool on)
{
    if (!w)
        return;
    w->setAttribute(Qt::WA_ShowWithoutActivating, on);
    HWND h = reinterpret_cast<HWND>(w->winId());
    const LONG_PTR old = GetWindowLongPtrW(h, GWL_EXSTYLE);
    const LONG_PTR ex = on ? (old | WS_EX_NOACTIVATE) : (old & ~static_cast<LONG_PTR>(WS_EX_NOACTIVATE));
    if (ex != old)
        SetWindowLongPtrW(h, GWL_EXSTYLE, ex);
}

void activateWindow(QWidget* w)
{
    if (!w)
        return;
    setNoActivate(w, false);
    HWND h = reinterpret_cast<HWND>(w->winId());
    if (!SetForegroundWindow(h) && GetForegroundWindow() != h) {
        // 트레이 클릭 등 다른 프로세스가 앞에 있을 때는 Windows 가 전환을 막음.
        // 앞 창의 입력 스레드에 잠깐 붙어서 전환 (붙지 못하면 그대로 둠)
        const DWORD fgThread = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
        const DWORD self = GetCurrentThreadId();
        if (fgThread && fgThread != self && AttachThreadInput(fgThread, self, TRUE)) {
            BringWindowToTop(h);
            SetForegroundWindow(h);
            AttachThreadInput(fgThread, self, FALSE);
        }
    }
    w->activateWindow();
}

bool isAdministrator()
{
    BOOL member = FALSE;
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID admins = nullptr;
    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0,
                                 &admins)) {
        CheckTokenMembership(nullptr, admins, &member);
        FreeSid(admins);
    }
    return member != FALSE;
}

bool gameRunsElevated()
{
    const HWND foreground = GetForegroundWindow();
    const HWND game = isPoeWindow(foreground) ? foreground : FindWindowW(kPoeClass, nullptr);
    DWORD pid = 0;
    if (!game || !GetWindowThreadProcessId(game, &pid))
        return false;
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return !isAdministrator() && GetLastError() == ERROR_ACCESS_DENIED;
    HANDLE token = nullptr;
    const BOOL opened = OpenProcessToken(process, TOKEN_QUERY, &token);
    const DWORD tokenErr = opened ? ERROR_SUCCESS : GetLastError();
    CloseHandle(process);
    if (!opened)
        return !isAdministrator() && tokenErr == ERROR_ACCESS_DENIED;
    TOKEN_ELEVATION elevation = {};
    DWORD size = 0;
    const BOOL read = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    CloseHandle(token);
    return read && elevation.TokenIsElevated != 0;
}

bool startElevated(const QString& executable, const QString& arguments, QString* error)
{
    const std::wstring file = QDir::toNativeSeparators(executable).toStdWString();
    const std::wstring params = arguments.toStdWString();
    SHELLEXECUTEINFOW info = {};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"runas";
    info.lpFile = file.c_str();
    info.lpParameters = params.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&info))
        return true;
    const DWORD code = GetLastError();
    if (error && code != ERROR_CANCELLED)
        *error = QString::number(code);
    return false;
}

void createInstanceMutex()
{
    // 프로세스 끝날 때까지 들고 있음 (종료 시 OS 가 정리)
    static HANDLE h = CreateMutexW(nullptr, FALSE, L"PoeTradeSearchQt_Running");
    Q_UNUSED(h);
}

bool mouseButtonDown()
{
    return isDown(VK_LBUTTON) || isDown(VK_RBUTTON) || isDown(VK_MBUTTON);
}

GameClickTarget cursorGameClickTarget()
{
    POINT point;
    if (!GetCursorPos(&point))
        return GameClickTarget::OutsideGame;
    return gameClickTarget(point, GetAncestor(WindowFromPoint(point), GA_ROOT));
}

bool watchOutsideMousePress(QWidget* popup, std::function<void(GameClickTarget)> onPress)
{
    watchedPopup = reinterpret_cast<HWND>(popup->winId());
    outsideMouseHook = SetWindowsHookExW(WH_MOUSE_LL, onMouseInput, GetModuleHandleW(nullptr), 0);
    if (!outsideMouseHook)
        return false;
    outsideMousePress = std::move(onPress);
    return true;
}

void stopWatchingOutsideMousePress()
{
    if (outsideMouseHook)
        UnhookWindowsHookEx(outsideMouseHook);
    outsideMouseHook = nullptr;
    watchedPopup = nullptr;
    outsideMousePress = {};
}

int qtKeyToVk(int qtKey)
{
    return keys::qtKeyToVk(qtKey);
}

QString vkName(int vk)
{
    return keys::vkName(vk);
}

#ifdef PTS_WINOCR
OcrOutput recognizeText(const QImage& image, const QString& lang)
{
    OcrOutput out;
    // ARGB32 는 리틀 엔디언 메모리에서 B,G,R,A 순서 = Bgra8. 32비트 형식이라 줄 여백 없음 (bytesPerLine == width*4)
    const QImage img = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (img.isNull() || img.bytesPerLine() != img.width() * 4) {
        out.error = QStringLiteral("empty image");
        return out;
    }
    const winocr::Result r = winocr::recognize(img.constBits(), img.width(), img.height(), lang.toStdWString());
    out.ok = r.ok;
    out.error = QString::fromStdWString(r.error);
    out.lang = QString::fromStdWString(r.lang);
    out.ms = r.ms;
    for (const winocr::Line& l : r.lines)
        out.lines.push_back({QString::fromStdWString(l.text), QRectF(l.x, l.y, l.w, l.h)});
    return out;
}

QStringList ocrLanguages()
{
    QStringList out;
    for (const std::wstring& l : winocr::languages())
        out << QString::fromStdWString(l);
    return out;
}

int ocrMaxImageDimension()
{
    return static_cast<int>(winocr::maxImageDimension());
}
#else
// C++/WinRT 없는 빌드 (MinGW)
OcrOutput recognizeText(const QImage&, const QString&)
{
    OcrOutput out;
    out.error = QStringLiteral("이 빌드에는 글자 인식(OCR)이 없습니다 (MSVC 빌드 필요).");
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
#endif

} // namespace pts::platform
