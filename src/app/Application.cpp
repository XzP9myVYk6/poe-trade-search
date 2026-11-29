// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/Application.h"

#include "core/PriceSummary.h"
#include "core/QueryBuilder.h"
#include "core/SearchDefaults.h"
#include "net/DataManager.h"
#include "net/Endpoints.h"
#include "net/IconCache.h"
#include "net/TradeClient.h"
#include "net/Updater.h"
#include "platform/HotkeyManager.h"
#include "platform/Platform.h"
#include "ui/MainPopup.h"
#include "ui/SettingsDialog.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QScreen>
#include <QUrlQuery>

namespace pts {

namespace {
constexpr int kEscId = 99;
constexpr int kShortcutBase = 100;
const QString kRun = QStringLiteral("{run}");
const QString kEnter = QStringLiteral("{enter}");
const QString kPause = QStringLiteral("{pause}");
const QString kRestart = QStringLiteral("{restart}");
const QString kLink = QStringLiteral("{link}");
} // namespace

Application::Application(const QString& dataDir, QObject* parent) : QObject(parent), m_dataDir(dataDir)
{
}

QWidget* Application::popupWidget() const
{
    return m_popup;
}

Application::~Application()
{
    platform::stopWatchingOutsideMousePress();
    if (m_hotkeys)
        m_hotkeys->clear();
    delete m_popup;
    delete m_menu;
}

bool Application::start(QString* error)
{
    QDir().mkpath(m_dataDir);

    // ---- 설정 (원본 Config.txt 그대로 읽힘)
    m_cfgPath = QDir(m_dataDir).filePath(QStringLiteral("Config.txt"));
    if (QFileInfo::exists(m_cfgPath)) {
        QString e;
        if (!m_cfg.load(m_cfgPath, &e)) {
            QMessageBox::warning(nullptr, QStringLiteral("설정 오류"),
                                 QStringLiteral("Config.txt를 읽지 못해 기본값으로 시작합니다.\n%1").arg(e));
            m_cfg = Config::defaults();
        } else if (m_cfg.migrated) {
            saveConfig();
        }
    } else {
        m_cfg = Config::defaults();
        m_freshConfig[0] = m_freshConfig[1] = true;
        saveConfig();
    }
    m_checked.load(QDir(m_dataDir).filePath(QStringLiteral("Checked.txt")));
    if (!QFileInfo::exists(m_checked.path()))
        m_checked.save();

    // ---- 키워드 (데이터 폴더에 parser.json 있으면 그걸 우선)
    const QString userParser = QDir(m_dataDir).filePath(QStringLiteral("parser.json"));
    QString e;
    if (!(QFileInfo::exists(userParser) && m_kw.load(userParser, &e)) &&
        !m_kw.load(QStringLiteral(":/data/parser.json"), &e)) {
        if (error)
            *error = QStringLiteral("parser.json을 읽지 못했습니다: ") + e;
        return false;
    }

    m_client = new TradeClient(this);
    m_data = new DataManager(m_dataDir, m_client, this);
    m_icons = new IconCache(QDir(m_dataDir).filePath(QStringLiteral("cache/icons")), this);
    m_updater = new Updater(QStringLiteral(PTS_UPDATE_REPO), QDir(m_dataDir).filePath(QStringLiteral("update")), this);
    m_parser = std::make_unique<ItemParser>(m_kw, m_dbs, &m_checked);
    m_hotkeys = new HotkeyManager(this);
    connect(m_hotkeys, &HotkeyManager::activated, this, &Application::onHotkey);
    m_price = new PriceSession(m_client, this);
    m_price->setNameFn([this](Game g, Lang l, const QString& id) { return currencyName(g, l, id); });

    // ---- 팝업
    m_popup = new MainPopup(m_kw);
    wirePriceSession();
    connect(m_popup, &MainPopup::openTradeRequested, this, &Application::openTrade);
    connect(m_popup, &MainPopup::priceCheckRequested, this, &Application::priceCheck);
    connect(m_popup, &MainPopup::moreListingsRequested, this, &Application::loadMoreListings);
    connect(m_popup, &MainPopup::priceFiltersChanged, this,
            [this]() { m_price->onFiltersChanged(m_cfg.autoPriceRefresh, m_popup->isVisible()); });
    connect(m_popup, &MainPopup::settingsRequested, this, &Application::openSettings);
    connect(m_popup, &MainPopup::leagueRequested, this, [this](Game game, const QString& league) {
        if (m_cfg.leagueFor(game) == league)
            return;
        m_cfg.setLeague(game, league);
        saveConfig();
        syncPopupLeague();
        prefetchRates();
    });
    connect(m_popup, &MainPopup::rememberToggled, this, &Application::onRemember);
    connect(m_popup, &MainPopup::copyPriceNoteRequested, this, &Application::copyPriceNote);
    connect(m_popup, &MainPopup::copyTextRequested, this, &Application::copyText);
    connect(m_popup, &MainPopup::popupHidden, this, [this]() {
        m_price->onPopupHidden();
        ++m_popupSeq;
        m_popupPos = m_popup->pos();
        platform::stopWatchingOutsideMousePress();
        m_clickTimer.stop();
        m_client->cancel(m_openTradeToken);
        m_openTradeToken = 0;
        if (m_hotkeys->has(kEscId))
            m_hotkeys->remove(kEscId);
    });
    m_clickTimer.setInterval(30);
    connect(&m_clickTimer, &QTimer::timeout, this, &Application::checkOutsideClick);

    // ---- 트레이
    const QIcon appIcon(QStringLiteral(":/icons/app.png"));
    QApplication::setWindowIcon(appIcon);
    m_tray = new QSystemTrayIcon(appIcon, this);
    m_tray->setToolTip(QStringLiteral("Poe Trade Search %1").arg(QStringLiteral(PTS_VERSION)));
    connect(m_tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
        if (r == QSystemTrayIcon::Trigger)
            reopenLast();
    });
    // 트레이 메뉴는 최소한만. 데이터 갱신 / 프로그램 업데이트는 설정 창에
    // 마지막 창 다시 열기는 트레이 아이콘 왼쪽 클릭 / {Last} 단축키로
    m_menu = new QMenu;
    m_menu->addAction(QStringLiteral("설정"), this, &Application::openSettings);
    m_elevatedRestartAction = m_menu->addAction(QStringLiteral("관리자 권한으로 다시 실행"), this, [this]() {
        m_elevatedRestartAction->setEnabled(false);
        const QString args = QStringLiteral("--wait-shutdown --restart-data-dir \"%1\"").arg(QDir(m_dataDir).absolutePath());
        QString error;
        if (platform::startElevated(QCoreApplication::applicationFilePath(), args, &error)) {
            qApp->quit();
            return;
        }
        m_elevatedRestartAction->setEnabled(true);
        if (!error.isEmpty())
            notify(QStringLiteral("관리자 권한 재실행 실패 (Windows 오류 %1)").arg(error), QSystemTrayIcon::Warning);
    });
    m_elevatedRestartAction->setVisible(false);
    // 업데이트: 새 버전을 모르면 확인(있으면 바로 설치), 알면 설치
    m_updateAction = m_menu->addAction(QStringLiteral("업데이트 확인 (현재 %1)").arg(Updater::currentVersion()));
    connect(m_updateAction, &QAction::triggered, this, [this]() {
        if (m_newTag.isEmpty())
            checkForUpdate(true);
        else
            installUpdate();
    });
    m_menu->addSeparator();
    m_menu->addAction(QStringLiteral("종료"), qApp, &QApplication::quit);
    // 새 버전 알림을 누르면 바로 설치 (설치 못 하는 환경이면 릴리즈 페이지)
    connect(m_tray, &QSystemTrayIcon::messageClicked, this, [this]() {
        if (m_updateNoticeShown && !m_newTag.isEmpty())
            installUpdate();
    });
    m_tray->setContextMenu(m_menu);
    m_tray->show();

    // ---- 데이터
    for (Game g : {Game::Poe1, Game::Poe2}) {
        if (m_data->hasCache(g))
            loadGame(g);
    }
    for (Game g : {Game::Poe1, Game::Poe2}) {
        if (!m_data->hasCache(g) || (m_cfg.checkUpdates && m_data->isStale(g, m_cfg.dataMaxAgeDays)))
            updateGame(g);
    }
    connect(m_data, &DataManager::progress, this, [this](const QString& m) { m_tray->setToolTip(m); });

    // ---- 트리거
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, &Application::onClipboardChanged);
    m_fgTimer.setInterval(500);
    connect(&m_fgTimer, &QTimer::timeout, this, &Application::onForegroundTick);
    m_fgTimer.start();
    m_expectTimer.setSingleShot(true);
    connect(&m_expectTimer, &QTimer::timeout, this, [this]() { m_expect = Expect::None; });

    applyConfig();

    // ---- 프로그램 업데이트: 시작 15초 뒤 한 번, 이후 6시간마다
    m_updateTimer.setSingleShot(true);
    connect(&m_updateTimer, &QTimer::timeout, this, [this]() {
        checkForUpdate(false);
        m_updateTimer.start(6 * 60 * 60 * 1000);
    });
    m_updateTimer.start(15000);
    const QStringList args = QCoreApplication::arguments();
    if (args.contains(QStringLiteral("--updated")))
        return true; // 업데이트 뒤 재실행: 알림 없이 조용히 (시작 안내도 생략)
    if (args.contains(QStringLiteral("--update-failed"))) {
        notify(QStringLiteral("업데이트에 실패해 기존 버전으로 실행했습니다. 로그: %1").arg(QDir::toNativeSeparators(m_updater->logPath())),
               QSystemTrayIcon::Warning);
        return true;
    }

    notify(QStringLiteral("프로그램을 시작합니다.\n사용법: 게임에서 아이템에 마우스를 올리고 Ctrl + C\n종료: 트레이 아이콘 우클릭 → 종료"));
    return true;
}

// ------------------------------------------------------------ 데이터

void Application::loadGame(Game g)
{
    QString err;
    GameDb fresh;
    if (m_data->load(g, &fresh, m_kw, &err)) {
        m_dbs[gi(g)] = fresh;
        fixLeagues();
        prefetchRates(); // 데이터(리그 목록)가 준비되면 환율을 미리 받아 둠
    } else {
        qWarning() << "data load failed" << gameKey(g) << err;
    }
}

void Application::updateGame(Game g, std::function<void()> then)
{
    m_data->update(g, [this, g, then](bool ok, const QString& err) {
        if (ok) {
            loadGame(g);
            m_tray->setToolTip(QStringLiteral("Poe Trade Search %1").arg(QStringLiteral(PTS_VERSION)));
        } else {
            notify(QStringLiteral("%1 거래소 데이터를 업데이트하지 못했습니다.\n%2")
                       .arg(g == Game::Poe1 ? QStringLiteral("PoE1") : QStringLiteral("PoE2"), err),
                   QSystemTrayIcon::Warning);
        }
        if (m_settingsDlg)
            m_settingsDlg->setDataUpdateFinished(gi(g));
        if (then)
            then();
    });
}

void Application::fixLeagues()
{
    // 설정의 리그가 목록에 없으면(지난 리그) 현재 첫 리그로
    bool changed = false;
    for (Game g : {Game::Poe1, Game::Poe2}) {
        const GameDb& db = m_dbs[gi(g)];
        const TradeDb& d = db.loaded(Lang::En) ? db[Lang::En] : db[Lang::Ko];
        if (d.leagues().isEmpty())
            continue;
        const QString cur = m_cfg.leagueFor(g);
        bool found = false;
        for (const auto& l : d.leagues())
            found = found || l.id == cur;
        const bool fresh = m_freshConfig[gi(g)];
        m_freshConfig[gi(g)] = false;
        if (!found || (fresh && cur == QStringLiteral("Standard"))) {
            m_cfg.setLeague(g, d.leagues().first().id);
            changed = true;
            if (!found)
                notify(QStringLiteral("설정된 리그 '%1'을(를) 찾을 수 없어 '%2'(으)로 변경했습니다.").arg(cur, d.leagues().first().id));
        }
    }
    if (changed) {
        saveConfig();
        syncPopupLeague();
    }
}

// ------------------------------------------------------------ 트리거

Game Application::decideGame(const QString& text) const
{
    if (m_cfg.game == QStringLiteral("poe1"))
        return Game::Poe1;
    if (m_cfg.game == QStringLiteral("poe2"))
        return Game::Poe2;
    const platform::GameWindow w = platform::foregroundGame();
    if (w.found && !w.title.isEmpty() && w.title != QStringLiteral("stub"))
        return w.game;
    return m_parser->guessGame(text, w.found ? w.game : m_lastGame);
}

Lang Application::serverFor(Lang itemLang) const
{
    if (m_cfg.serverType == 1)
        return Lang::Ko;
    if (m_cfg.serverType == 2)
        return Lang::En;
    return itemLang;
}

void Application::onClipboardChanged()
{
    if (m_ignoreClipboard)
        return;
    const QString text = QGuiApplication::clipboard()->text();
    if (!m_selfClipboardText.isEmpty() && text == m_selfClipboardText) {
        // 앱이 복사한 가격 노트가 클립보드 감시를 다시 트리거하지 않게 무시
        if (QDateTime::currentMSecsSinceEpoch() - m_selfClipboardAt < 2000)
            return;
        m_selfClipboardText.clear();
    }
    if (m_expect != Expect::None) {
        if (text.trimmed().isEmpty())
            return; // 우리가 비운 것
        m_expect = Expect::None;
        m_expectTimer.stop();
        handleItemText(text);
        return;
    }
    if (m_paused || m_customRun)
        return;
    if (!platform::foregroundGame().foreground)
        return;
    handleItemText(text);
}

void Application::onForegroundTick()
{
    const platform::GameWindow w = platform::foregroundGame();
    if (w.found)
        m_lastGame = w.game;
    if (w.foreground) {
        if (!m_hotkeysOn) {
            registerHotkeys();
            const bool needsElevation = !platform::isAdministrator() && platform::gameRunsElevated();
            m_elevatedRestartAction->setVisible(needsElevation);
            if (needsElevation && !m_warnedGameInputPrivileges) {
                m_warnedGameInputPrivileges = true;
                notify(QStringLiteral("게임은 관리자 권한, PoeTradeSearch는 일반 권한으로 실행 중\n"
                                      "게임 화면 클릭 닫기와 단축키를 쓰려면 트레이 메뉴에서 ‘관리자 권한으로 다시 실행’ 선택"),
                       QSystemTrayIcon::Warning);
            }
        }
    } else if (m_hotkeysOn) {
        unregisterHotkeys();
    }
    // 게임이 내려가 있으면 팝업을 보통 창처럼 클릭해서 활성화할 수 있게 함 (그래야 Esc 가 팝업에 들어감).
    // 게임 위에 다시 띄울 때 showPopup 이 포커스 안 뺏는 상태로 되돌림
    if (!w.foreground && m_popup->isVisible())
        platform::setNoActivate(m_popup, false);
    updateEscHotkey(w.foreground);
}

void Application::updateEscHotkey(bool gameForeground)
{
    // ESC: 팝업 떠 있고 게임이 앞에 있을 때만 가로챔 (콤보 펼침/대화상자 열려 있으면 넘겨줌)
    const bool modalOrCombo = QApplication::activePopupWidget() || QApplication::activeModalWidget();
    const bool wantEsc = gameForeground && m_popup->isVisible() && !modalOrCombo;
    if (wantEsc && !m_hotkeys->has(kEscId)) {
        if (!m_hotkeys->add(kEscId, 0, 0x1B))
            qWarning() << "ESC hotkey register failed";
    } else if (!wantEsc && m_hotkeys->has(kEscId)) {
        m_hotkeys->remove(kEscId);
    }
}

void Application::registerHotkeys()
{
    m_hotkeysOn = true;
    for (int i = 0; i < m_cfg.shortcuts.size(); ++i) {
        const Shortcut& s = m_cfg.shortcuts[i];
        if (s.keycode > 0 && !s.value.trimmed().isEmpty()) {
            const bool ok = m_hotkeys->add(kShortcutBase + i, s.modifiers, s.keycode);
#ifdef Q_OS_WIN
            if (!ok)
                qWarning() << "hotkey register failed (다른 프로그램이 이미 사용 중일 수 있습니다)" << s.keycode
                           << s.modifiers << s.value;
#else
            Q_UNUSED(ok);
#endif
        }
    }
}

void Application::unregisterHotkeys()
{
    for (int i = 0; i < m_cfg.shortcuts.size(); ++i)
        m_hotkeys->remove(kShortcutBase + i);
    m_hotkeysOn = false;
}

void Application::onHotkey(int id)
{
    if (id == kEscId) {
        if (QApplication::activePopupWidget() || QApplication::activeModalWidget())
            return;
        m_popup->hide();
        return;
    }
    const int idx = id - kShortcutBase;
    if (idx < 0 || idx >= m_cfg.shortcuts.size())
        return;
    const QString value = m_cfg.shortcuts[idx].value.trimmed();
    const QString lower = value.toLower();

    if (lower.startsWith(kPause)) {
        m_paused = !m_paused;
        notify(m_paused ? QStringLiteral("일시 정지했습니다. 같은 단축키를 한 번 더 누르면 다시 시작합니다.")
                        : QStringLiteral("다시 시작했습니다."));
        return;
    }
    if (lower.startsWith(kRestart)) {
        restart();
        return;
    }
    if (lower.startsWith(QStringLiteral("{last}"))) {
        reopenLast();
        return;
    }
    if (m_paused)
        return;
    if (lower.startsWith(kRun)) {
        m_selfClipboardText.clear();
        m_expect = Expect::Search;
        QGuiApplication::clipboard()->clear();
        m_expectTimer.start(1500);
        // {Run} 은 Ctrl+Alt+C(고급 설명)로 복사해서 등급까지 가져옴
        platform::sendCopy(true);
        return;
    }
    if (lower.startsWith(kEnter) || lower.startsWith(QStringLiteral("^") + kEnter)) {
        // 채팅 명령: "{Enter}/hideout{Enter}", "^{Enter}고마워{Enter}" (^ = 마지막 귓말 답장)
        // 한 번 누르면 명령 하나만 보냄 (GGG 1키 1동작 원칙)
        const bool reply = lower.startsWith(QLatin1Char('^'));
        QString body = value.mid(reply ? 1 + kEnter.size() : kEnter.size());
        const int end = body.toLower().indexOf(kEnter);
        if (end >= 0)
            body = body.left(end);
        body = body.trimmed();
        if (!body.isEmpty() || reply)
            platform::sendChat(body, reply);
        return;
    }
    if (lower.startsWith(kLink)) {
        QString url = value.mid(kLink.size());
        const int end = url.toLower().indexOf(kLink);
        if (end >= 0)
            url = url.left(end);
        if (!url.trimmed().isEmpty())
            QDesktopServices::openUrl(QUrl(url.trimmed()));
        return;
    }
    if (!m_unsupportedWarned) {
        m_unsupportedWarned = true;
        notify(QStringLiteral("지원하지 않는 단축키 명령입니다: %1").arg(value), QSystemTrayIcon::Warning);
    }
}

// ------------------------------------------------------------ 동작

ParseOptions Application::parseOptions() const
{
    ParseOptions o;
    o.statRangePct = m_cfg.searchStatRange;
    o.autoSelectPseudo = m_cfg.autoSelectPseudo;
    o.autoCheckTotalRes = m_cfg.autoCheckTotalres;
    o.autoCheckUnique = m_cfg.autoCheckUnique;
    o.autoSelectCorrupt = m_cfg.autoSelectCorrupt.toLower();
    o.autoSelectByType = m_cfg.byTypeList();
    return o;
}

void Application::handleItemText(const QString& text)
{
    if (!m_parser->looksLikeItem(text))
        return;
    const Game g = decideGame(text);
    m_lastGame = g;
    if (auto item = parseItem(text, g)) {
        showParsedItem(*item);
    }
}

std::optional<ParsedItem> Application::parseItem(const QString& text, Game g)
{
    QString err;
    auto it = m_parser->parse(text, g, parseOptions(), &err);
    if (!it) {
        if (err == QStringLiteral("data not loaded")) {
            if (!m_data->isUpdating(g)) {
                notify(QStringLiteral("거래소 데이터를 받는 중입니다. 완료되면 다시 검색해 주세요 (Alt+E)."));
                updateGame(g);
            } else {
                notify(QStringLiteral("거래소 데이터를 받는 중입니다. 잠시 기다려 주세요."));
            }
        } else {
            qWarning() << "parse failed" << err;
        }
    }
    return it;
}

void Application::showParsedItem(const ParsedItem& it)
{
    const Game g = it.game;
    m_price->onNewItem(); // 앞 아이템 시세 조회 중이면 끊고 "더 불러오기" 상태도 버림
    m_client->cancel(m_openTradeToken);
    m_openTradeToken = 0;
    // 화폐 콤보/가격 칸 아이콘 (받아둔 파일이면 바로 붙음)
    loadCurrencyIcons(g, it.lang, {QStringLiteral("chaos"), QStringLiteral("divine"), QStringLiteral("exalted")});
    m_popup->showItem(it, &m_dbs[gi(g)], m_cfg, serverFor(it.lang));
    showIconFor(it);
    // 영향/엘드리치/분열 배지: 게임 이름판 문양 먼저, 못 받으면 오브 아이콘 (영향 엑잘티드 오브, 섬뜩한 불씨/영액, 분열의 오브)
    auto badgeSources = m_popup->badgeIconSources();
    if (g == Game::Poe1 && !m_influenceIconsRequested) {
        // 영향 콤보 아이콘: 처음 한 번만 요청 (받은 파일은 아이콘 캐시에 남음)
        m_influenceIconsRequested = true;
        badgeSources += m_popup->influenceIconSources();
    }
    for (const auto& src : badgeSources) {
        const QString symbol = src.first, id = src.second;
        const StaticEntry* s = m_dbs[gi(g)][it.lang].staticById(id);
        const QString orb = s ? s->image : QString();
        auto fallback = [this, id, orb]() {
            if (!orb.isEmpty())
                m_icons->get(orb, [this, id](const QString& path) { m_popup->setBadgeIcon(id, path); });
        };
        const QString url = endpoints::itemSymbol(symbol);
        if (url.isEmpty()) {
            fallback();
            continue;
        }
        m_icons->get(url, [this, symbol, fallback](const QString& path) {
            if (path.isEmpty()) {
                qWarning() << "item symbol download failed" << symbol;
                fallback();
                return;
            }
            m_popup->setBadgeSymbol(symbol, path);
        });
    }
    showPopup();

    if (m_cfg.autoPriceCheck)
        priceCheck();
}

void Application::showPopup()
{
    const bool centered = m_cfg.popupPosition == QStringLiteral("center");
    const bool nearCursor = m_cfg.popupPosition == QStringLiteral("cursor");
    const QPoint cursor = QCursor::pos();
    QPoint position = m_popup->isVisible() ? m_popup->pos() : m_popupPos;
    QScreen* screen = nullptr;
    if (centered || nearCursor)
        screen = QGuiApplication::screenAt(cursor);
    else if (!position.isNull())
        screen = QGuiApplication::screenAt(position);
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (!screen) // 원격 데스크톱 전환 등으로 화면이 잠깐 없을 때
        return;
    const QRect area = screen->availableGeometry();
    m_popup->fitToAvailableHeight(qMax(1, area.height()));
    const QSize size = m_popup->size();
    if (centered) {
        position = area.center() - QPoint(size.width() / 2, size.height() / 2);
    } else if (nearCursor) {
        // 커서 오른쪽에 공간이 없으면 왼쪽에 표시
        int x = cursor.x() + 24;
        if (x + size.width() > area.right() + 1)
            x = cursor.x() - 24 - size.width();
        position = QPoint(x, cursor.y() - size.height() / 3);
    } else if (position.isNull() || !area.contains(position)) {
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
    watchPopupClicks();
}

void Application::reopenLast()
{
    if (!m_popup->hasItem()) {
        notify(QStringLiteral("다시 열 창이 없습니다."));
        return;
    }
    showPopup();
}

void Application::watchPopupClicks()
{
    const quint64 seq = ++m_popupSeq;
    platform::stopWatchingOutsideMousePress();
    m_clickTimer.stop();
    if (!m_cfg.closeOnOutsideClick)
        return;
    if (!platform::watchOutsideMousePress(m_popup, [this, seq](platform::GameClickTarget target) {
            if (QApplication::activePopupWidget() || QApplication::activeModalWidget())
                return;
            QMetaObject::invokeMethod(this, [this, target, seq]() { onOutsideClick(target, seq); }, Qt::QueuedConnection);
        })) {
        m_mouseWasDown = platform::mouseButtonDown();
        m_clickTimer.start();
    }
}

void Application::checkOutsideClick()
{
    const bool down = platform::mouseButtonDown();
    const bool pressed = down && !m_mouseWasDown;
    m_mouseWasDown = down;
    if (pressed && !m_popup->frameGeometry().contains(QCursor::pos()))
        onOutsideClick(platform::cursorGameClickTarget(), m_popupSeq);
}

void Application::onOutsideClick(platform::GameClickTarget target, quint64 popupSeq)
{
    using platform::GameClickTarget;
    if (popupSeq != m_popupSeq || !m_popup->isVisible() ||
        QApplication::activePopupWidget() || QApplication::activeModalWidget())
        return;
    if (target == GameClickTarget::Game) {
        qInfo() << "outside game click -> close";
        m_popup->hide();
    } else if (target == GameClickTarget::GameArea) {
        // 게임과 겹치는 창은 클릭 뒤 게임이 활성화됐을 때만 닫음
        QTimer::singleShot(150, this, [this, popupSeq]() {
            if (platform::foregroundGame().foreground)
                onOutsideClick(platform::GameClickTarget::Game, popupSeq);
        });
    }
}

void Application::showPopupMessage(const QString& title, const QString& msg)
{
    QMessageBox box(QMessageBox::Information, title, msg, QMessageBox::Ok, m_popup->isVisible() ? m_popup : nullptr);
    box.setWindowFlags(box.windowFlags() | Qt::WindowStaysOnTopHint);
    box.exec();
    if (m_popup->isVisible()) {
        const bool gameFg = platform::foregroundGame().foreground;
        if (!gameFg)
            platform::activateWindow(m_popup);
        updateEscHotkey(gameFg);
    }
}

void Application::openTrade()
{
    if (!m_popup->hasItem())
        return;
    m_client->cancel(m_openTradeToken);
    m_openTradeToken = m_client->newToken();
    const quint64 token = m_openTradeToken;

    const ParsedItem it = m_popup->collectItem();
    const Game g = it.game;
    const QString league = m_cfg.leagueFor(g);
    const Lang server = m_popup->server();

    // 쌓이는 화폐는 즉시 구입 일반 검색 매물이 거의 없어 교환 페이지를 엶 (초대장 등 안 쌓이는 건 일반 검색)
    const bool exchangePage = m_cfg.exchangeSearch && !it.exchangeId.isEmpty() && it.stackSize > 0;
    if (exchangePage) {
        const QString want = Rates::exchangePayFor(g, it.exchangeId);
        m_popup->setSearchBusy(true);
        // 시세 조회와 같은 방향: 화폐를 내고 이 아이템을 받는 판매 매물
        m_client->exchange(
            g, server, league, want, it.exchangeId,
            [this, token, g, server, league](const TradeClient::ExchangeResult& r) {
                if (token != m_openTradeToken)
                    return;
                m_openTradeToken = 0;
                m_popup->setSearchBusy(false);
                if (!r.error.isEmpty() || r.id.isEmpty()) {
                    showPopupMessage(QStringLiteral("검색 실패"), r.error);
                    return;
                }
                QDesktopServices::openUrl(endpoints::webExchange(g, server, league, r.id));
                m_popup->hide();
            },
            token);
        return;
    }

    RequestContext ctx;
    ctx.server = server;
    ctx.league = m_cfg.leagueFor(g);
    ctx.status = m_popup->tradeStatus();
    ctx.indexed = m_popup->indexed();
    ctx.priceOption = m_popup->priceCurrency();
    ctx.forBrowser = true;
    QString warn;
    const SearchRequest req = makeRequest(it, m_popup->collectState(), m_kw, &m_dbs[gi(g)], ctx, &warn);
    if (!warn.isEmpty())
        notify(warn, QSystemTrayIcon::Warning);
    const QJsonObject q = QueryBuilder::build(req, &m_dbs[gi(g)][req.lang]);

    if (m_cfg.serverRedirect) {
        m_openTradeToken = 0;
        QDesktopServices::openUrl(endpoints::redirectSearch(g, req.lang, league, QJsonDocument(q).toJson(QJsonDocument::Compact)));
        m_popup->hide();
        return;
    }
    m_popup->setSearchBusy(true);
    m_client->search(
        g, req.lang, league, q,
        [this, token, g, lang = req.lang, league](const TradeClient::SearchResult& r) {
            if (token != m_openTradeToken)
                return;
            m_openTradeToken = 0;
            m_popup->setSearchBusy(false);
            if (!r.error.isEmpty()) {
                showPopupMessage(QStringLiteral("검색 실패"),
                                 QStringLiteral("거래소 검색에 실패했습니다: %1\n한국/글로벌 거래소에 접속되는지 확인한 뒤 다시 시도해 주세요.").arg(r.error));
                return;
            }
            QDesktopServices::openUrl(endpoints::webSearch(g, lang, league, r.id));
            m_popup->hide();
        },
        token);
}

QString Application::currencyName(Game g, Lang l, const QString& id) const
{
    const TradeDb& db = m_dbs[gi(g)][l];
    if (const StaticEntry* s = db.staticById(id))
        return s->text;
    return id;
}

void Application::loadCurrencyIcons(Game g, Lang l, const QStringList& ids)
{
    const TradeDb& db = m_dbs[gi(g)][l];
    for (const QString& id : ids) {
        const StaticEntry* s = db.staticById(id);
        if (!s || s->image.isEmpty())
            continue;
        const QString shortName = shortCurrencyName(id), fullName = s->text;
        m_icons->get(s->image, [this, shortName, fullName](const QString& path) {
            if (path.isEmpty())
                return;
            m_popup->setUnitIcon(shortName, path);
            m_popup->setUnitIcon(fullName, path);
        });
    }
}

// ------------------------------------------------------------ 프로그램 업데이트

QString Application::appUpdateButtonText() const
{
    if (m_newTag.isEmpty())
        return QStringLiteral("지금 확인");
    return Updater::canSelfInstall() ? QStringLiteral("%1 설치").arg(m_newTag)
                                     : QStringLiteral("%1 릴리즈 페이지 열기").arg(m_newTag);
}

void Application::checkForUpdate(bool manual)
{
    if (!manual && m_cfg.appUpdate == QStringLiteral("off"))
        return;
    if (!m_updater->enabled() || m_updater->busy()) {
        if (manual && m_settingsDlg)
            m_settingsDlg->setAppUpdateFinished(appUpdateButtonText());
        return;
    }
    m_updater->check([this, manual](const Updater::Release* rel, const QString& error) {
        if (!error.isEmpty()) {
            qWarning() << "update check failed" << error;
            if (manual)
                notify(QStringLiteral("업데이트를 확인하지 못했습니다: %1").arg(error), QSystemTrayIcon::Warning);
            if (m_settingsDlg)
                m_settingsDlg->setAppUpdateFinished(appUpdateButtonText());
            return;
        }
        if (!rel) {
            if (manual)
                notify(QStringLiteral("최신 버전입니다 (%1).").arg(Updater::currentVersion()));
            if (m_settingsDlg)
                m_settingsDlg->setAppUpdateFinished(appUpdateButtonText());
            return;
        }
        const bool firstSeen = m_newTag != rel->tag;
        if (firstSeen)
            m_downloadedZip.clear(); // 받아 둔 건 이전 버전 -> 새 버전으로 다시 받음
        m_newRelease = *rel;
        m_newTag = rel->tag;
        m_newPage = rel->page;
        QString why;
        const bool canInstall = Updater::canSelfInstall(&why);
        if (m_updateAction)
            m_updateAction->setText(canInstall ? QStringLiteral("업데이트 설치 (%1 → %2)").arg(Updater::currentVersion(), rel->tag)
                                               : QStringLiteral("새 버전 %1 릴리즈 페이지 열기").arg(rel->tag));
        if (canInstall && (manual || m_cfg.appUpdate == QStringLiteral("auto"))) {
            if (manual)
                notify(QStringLiteral("새 버전(%1)을 받아서 설치합니다.").arg(rel->tag));
            installUpdate();
            return;
        }
        if (manual) {
            notify(QStringLiteral("새 버전(%1)이 있습니다 (%2). 릴리즈 페이지를 엽니다.").arg(rel->tag, why));
            installUpdate();
            return;
        }
        if (firstSeen) {
            notify(canInstall ? QStringLiteral("새 버전(%1)이 있습니다. 이 알림을 누르거나 트레이 메뉴 / 설정 > 프로그램 업데이트에서 설치하세요.").arg(rel->tag)
                              : QStringLiteral("새 버전(%1)이 있습니다 (%2). 이 알림을 누르면 릴리즈 페이지를 엽니다.").arg(rel->tag, why));
            m_updateNoticeShown = true;
        }
        if (m_settingsDlg)
            m_settingsDlg->setAppUpdateFinished(appUpdateButtonText());
    });
}

void Application::installUpdate()
{
    if (m_newTag.isEmpty()) {
        if (m_settingsDlg)
            m_settingsDlg->setAppUpdateFinished(appUpdateButtonText());
        return;
    }
    QString why;
    if (!Updater::canSelfInstall(&why)) {
        QDesktopServices::openUrl(QUrl(m_newPage));
        if (m_settingsDlg)
            m_settingsDlg->setAppUpdateFinished(appUpdateButtonText());
        return;
    }
    if (!m_downloadedZip.isEmpty()) {
        applyDownloadedUpdate();
        return;
    }
    if (m_updater->busy()) // 이미 받는 중이면 끝나고 알아서 설치함
        return;
    const Updater::Release rel = m_newRelease;
    m_updater->download(rel, [this](const QString& zip, const QString& error) {
        if (!error.isEmpty()) {
            notify(QStringLiteral("업데이트를 받지 못했습니다: %1").arg(error), QSystemTrayIcon::Warning);
            if (m_settingsDlg)
                m_settingsDlg->setAppUpdateFinished(appUpdateButtonText());
            return;
        }
        m_downloadedZip = zip;
        if (m_settingsDlg)
            m_settingsDlg->setAppUpdateFinished(appUpdateButtonText());
        applyDownloadedUpdate();
    });
}

void Application::applyDownloadedUpdate()
{
    // 팝업이나 설정 같은 모달 대화상자가 열려 있으면 닫힐 때까지 기다렸다가 교체
    // 기다리는 타이머는 하나만 (설치를 여러 번 눌러도 설치 프로그램이 두 번 뜨지 않게)
    if (m_updateApplying)
        return;
    if (m_popup->isVisible() || QApplication::activeModalWidget()) {
        if (!m_updateApplyPending) {
            m_updateApplyPending = true;
            QTimer::singleShot(2000, this, [this]() {
                m_updateApplyPending = false;
                applyDownloadedUpdate();
            });
        }
        return;
    }
    // 받고 나면 알림 없이 바로 설치 후 재실행 (실패할 때만 알림)
    QString err;
    if (!m_updater->install(m_downloadedZip, &err, QDir(m_dataDir).absolutePath())) {
        notify(QStringLiteral("업데이트를 설치하지 못했습니다: %1").arg(err), QSystemTrayIcon::Warning);
        return;
    }
    m_updateApplying = true;
    m_hotkeys->clear();
    qApp->quit();
}

// ------------------------------------------------------------ 환율

void Application::prefetchRates()
{
    // 프로그램을 켤 때 / 설정·리그가 바뀔 때 미리 받아 둠 (게임마다 일괄 교환 요청 2개, 30분 안에는 다시 안 받음)
    // 서버 자동이면 아이템 언어를 아직 모르므로 시스템 언어로 짐작
    const Lang server = m_cfg.serverType == 1   ? Lang::Ko
                        : m_cfg.serverType == 2 ? Lang::En
                        : QLocale::system().language() == QLocale::Korean ? Lang::Ko
                                                                          : Lang::En;
    QVector<PriceSession::Target> targets;
    for (Game g : {Game::Poe1, Game::Poe2}) {
        const QString league = m_cfg.leagueFor(g).trimmed();
        if (league.isEmpty() || !m_dbs[gi(g)].loaded(server))
            continue;
        targets.push_back({g, server, league});
    }
    m_price->prefetchRates(targets);
}

// ------------------------------------------------------------ 시세

void Application::wirePriceSession()
{
    connect(m_price, &PriceSession::refreshDue, this, &Application::priceCheck);
    connect(m_price, &PriceSession::busy, m_popup, &MainPopup::priceBusy);
    connect(m_price, &PriceSession::status, m_popup, &MainPopup::priceStatus);
    connect(m_price, &PriceSession::idle, m_popup, &MainPopup::priceIdle);
    connect(m_price, &PriceSession::columns, m_popup, [this](const PriceColumns& c) { m_popup->priceColumns(c); });
    connect(m_price, &PriceSession::row, m_popup, &MainPopup::priceAddRow);
    connect(m_price, &PriceSession::done, m_popup, [this](const PriceOutcome& o) {
        m_popup->priceDone(o.summary, o.count, o.tooltip, o.note.amount, o.note.currency);
    });
    connect(m_price, &PriceSession::pageStatus, m_popup, [this](const PricePageStatus& p) {
        m_popup->pricePageStatus(p.hasMore, p.loaded, p.total, p.message, p.exchangeCount);
    });
    connect(m_price, &PriceSession::currenciesNeeded, this,
            [this](Game g, Lang l, const QStringList& ids) { loadCurrencyIcons(g, l, ids); });
    connect(m_price, &PriceSession::listingsForIcon, this, &Application::learnIcon);
}

void Application::priceCheck()
{
    m_price->stopRefresh();
    if (!m_popup->hasItem())
        return;
    const Game g = m_popup->parsedItem().game;
    const PriceSession::Target target{g, m_popup->server(), m_cfg.leagueFor(g)};
    loadCurrencyIcons(g, target.server, {QStringLiteral("chaos"), QStringLiteral("divine"), QStringLiteral("exalted"),
                                         QStringLiteral("mirror")});
    // 환율 대기 뒤 옵션(collectItem)과 속성(collectState)을 같은 시점에 읽음
    m_price->startLookup(target, [this, target]() -> std::optional<PriceSession::Request> {
        if (!m_popup->hasItem())
            return std::nullopt;
        const Game game = target.game;
        PriceSession::Request r;
        r.item = m_popup->collectItem();
        const ItemFilterState state = m_popup->collectState();
        RequestContext ctx;
        ctx.server = target.server;
        ctx.league = target.league;
        ctx.status = m_popup->tradeStatus();
        ctx.indexed = m_popup->indexed();
        ctx.priceMin = m_popup->priceMin();
        ctx.priceOption = m_popup->priceCurrency();
        ctx.collapse = m_popup->collapse();
        ctx.forBrowser = false;
        const SearchRequest req = makeRequest(r.item, state, m_kw, &m_dbs[gi(game)], ctx);
        r.query = QueryBuilder::build(req, &m_dbs[gi(game)][req.lang]);
        r.lang = req.lang;
        r.count = m_popup->listCount();
        if (m_cfg.exchangeSearch)
            r.exchangeId = r.item.exchangeId;
        return r;
    });
}

void Application::loadMoreListings()
{
    if (m_popup->isVisible())
        m_price->loadMore();
}

void Application::copyPriceNote(const QString& note)
{
    copyText(note, QStringLiteral("가격 노트를 복사했습니다: %1").arg(note));
}

// 앱이 넣은 클립보드 내용은 아이템 감지에서 무시
void Application::copyText(const QString& text, const QString& message)
{
    if (text.isEmpty())
        return;
    m_selfClipboardText = text;
    m_selfClipboardAt = QDateTime::currentMSecsSinceEpoch();
    m_ignoreClipboard = true;
    QGuiApplication::clipboard()->setText(text);
    m_ignoreClipboard = false;
    if (m_popup)
        m_popup->showCopyFeedback(message);
}

// ------------------------------------------------------------ 아이콘

QString Application::iconKey(const ParsedItem& it)
{
    // 고유는 이름별, 나머지는 베이스별 그림 (언어마다 이름이 달라서 언어도 키에 포함)
    const bool unique = it.rarityId == QStringLiteral("unique") && !it.name.isEmpty();
    return QStringLiteral("%1|%2|%3").arg(gameKey(it.game), langKey(it.lang),
                                          unique ? QStringLiteral("u:") + it.name + QLatin1Char('|') + it.type
                                                 : QStringLiteral("b:") + it.type + QLatin1Char('|') + it.disc);
}

void Application::showIconFor(const ParsedItem& it)
{
    QString url;
    if (!it.exchangeId.isEmpty()) {
        if (const StaticEntry* s = m_dbs[gi(it.game)][it.lang].staticById(it.exchangeId))
            url = s->image;
    }
    if (url.isEmpty())
        url = m_icons->urlFor(iconKey(it));
    if (url.isEmpty())
        return; // 처음 보는 아이템: 시세 조회하면 그때 배움
    const QString key = iconKey(it);
    m_icons->get(url, [this, key](const QString& path) {
        if (!path.isEmpty() && m_popup->hasItem() && iconKey(m_popup->collectItem()) == key)
            m_popup->setIcon(path);
    });
}

void Application::learnIcon(const ParsedItem& it, const QVector<Listing>& listings)
{
    const bool unique = it.rarityId == QStringLiteral("unique") && !it.name.isEmpty();
    for (const Listing& l : listings) {
        if (l.icon.isEmpty())
            continue;
        // 유형으로 검색 등으로 다른 베이스가 섞일 수 있으니 같은 아이템일 때만
        if (it.transfigured || l.baseType == it.type) {
            if (unique && l.itemName != it.name)
                continue;
            m_icons->remember(iconKey(it), l.icon);
            showIconFor(it);
            return;
        }
    }
}

void Application::onRemember(const QString& statKey, const QString& top, bool on)
{
    m_checked.toggle(statKey, top, on);
    m_checked.save();
}

void Application::openSettings()
{
    if (m_settingsDlg) {
        m_settingsDlg->raise();
        m_settingsDlg->activateWindow();
        return;
    }
    auto statText = [this](const QString& key) {
        for (Game g : {Game::Poe1, Game::Poe2}) {
            for (Lang l : {Lang::Ko, Lang::En}) {
                const TradeDb& db = m_dbs[gi(g)][l];
                if (!db.isLoaded())
                    continue;
                for (const QString& grp : {QStringLiteral("explicit"), QStringLiteral("pseudo")}) {
                    const int i = db.findStat(grp + QLatin1Char('.') + key);
                    if (i >= 0)
                        return db.stat(i).text;
                }
            }
        }
        return key;
    };
    QString ver = QStringLiteral("버전 %1").arg(QStringLiteral(PTS_VERSION));
    for (Game g : {Game::Poe1, Game::Poe2}) {
        const QDateTime t = m_data->updatedAt(g);
        ver += QStringLiteral("\n%1 데이터: %2").arg(g == Game::Poe1 ? QStringLiteral("PoE1") : QStringLiteral("PoE2"),
                                                   t.isValid() ? t.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"))
                                                               : QStringLiteral("없음"));
    }
    ver += QStringLiteral("\n데이터 폴더: %1").arg(QDir::toNativeSeparators(m_dataDir));

    // 프로그램 업데이트 버튼: 새 버전을 알면 설치, 모르면 확인 (찾으면 바로 설치)
    SettingsDialog dlg(m_cfg, m_dbs, &m_checked, statText, ver, appUpdateButtonText(), m_popup->isVisible() ? m_popup : nullptr);
    m_settingsDlg = &dlg;
    connect(&dlg, &SettingsDialog::updateDataRequested, this,
            [this](int g) { updateGame(g == 0 ? Game::Poe1 : Game::Poe2); });
    connect(&dlg, &SettingsDialog::appUpdateRequested, this, [this]() {
        if (m_newTag.isEmpty())
            checkForUpdate(true);
        else
            installUpdate();
    });
    const int rc = dlg.exec();
    m_settingsDlg = nullptr;
    if (rc == QDialog::Accepted) {
        unregisterHotkeys();
        m_cfg = dlg.result();
        saveConfig();
        applyConfig();
    }
    if (m_popup->isVisible()) {
        const bool gameFg = platform::foregroundGame().foreground;
        if (!gameFg)
            platform::activateWindow(m_popup);
        updateEscHotkey(gameFg);
    }
}

void Application::resetPopupPrices()
{
    m_price->reset();
    m_client->cancel(m_openTradeToken);
    m_openTradeToken = 0;
    m_popup->setSearchBusy(false);
    m_popup->clearPrices();
    if (m_popup->isVisible() && m_cfg.autoPriceCheck)
        priceCheck();
}

bool Application::syncPopupLeague()
{
    if (!m_popup || !m_popup->hasItem())
        return false;
    const QString next = m_cfg.leagueFor(m_popup->parsedItem().game).trimmed();
    if (m_popup->leagueTitle() == next)
        return false;
    m_popup->setLeagueTitle(next);
    resetPopupPrices();
    return true;
}

void Application::applyConfig()
{
    if (!m_cfg.autoPriceRefresh)
        m_price->stopRefresh();
    m_client->setTimeoutSec(m_cfg.serverTimeout);
    m_customRun = !m_cfg.clipboardWatch; // Ctrl+C 감시 끔 ({Run} 단축키는 그대로 동작)
    if (m_hotkeysOn) {
        unregisterHotkeys();
        registerHotkeys();
    }
    const bool syncedCfg = m_popup && m_popup->hasItem()
                               ? m_popup->syncConfig(m_cfg, serverFor(m_popup->parsedItem().lang))
                               : false;
    const bool syncedLeague = syncPopupLeague();
    if (syncedCfg && !syncedLeague)
        resetPopupPrices();
    prefetchRates();
    if (m_popup && m_popup->isVisible())
        watchPopupClicks();
}

void Application::saveConfig()
{
    QString e;
    if (!m_cfg.save(m_cfgPath, &e))
        qWarning() << "config save failed" << e;
}

void Application::restart()
{
    QProcess::startDetached(QCoreApplication::applicationFilePath(),
                            {QStringLiteral("--wait-shutdown"), QStringLiteral("--restart-data-dir"),
                             QDir(m_dataDir).absolutePath()});
    qApp->quit();
}

void Application::notify(const QString& msg, QSystemTrayIcon::MessageIcon icon)
{
    m_updateNoticeShown = false; // 마지막 알림이 새 버전 알림일 때만 눌러서 설치
    if (m_tray && QSystemTrayIcon::supportsMessages())
        m_tray->showMessage(QStringLiteral("Poe Trade Search"), msg, icon, 5000);
    qInfo().noquote() << msg;
}

} // namespace pts
