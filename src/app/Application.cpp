// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/Application.h"
#include "app/PopupPresence.h"
#include "app/RewardScan.h"

#include "core/ErrorText.h"
#include "core/PriceSummary.h"
#include "core/QueryBuilder.h"
#include "core/SearchDefaults.h"
#include "net/CurrencyExchange.h"
#include "net/DataManager.h"
#include "net/Endpoints.h"
#include "net/IconCache.h"
#include "net/NinjaPrices.h"
#include "net/TradeClient.h"
#include "net/Updater.h"
#include "platform/HotkeyManager.h"
#include "platform/Platform.h"
#include "ui/MainPopup.h"
#include "ui/SettingsDialog.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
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
const QString kOcr = QStringLiteral("{ocr}");

bool usesExchangePage(const Config& config, const ParsedItem& item)
{
    // 쌓이는 화폐는 즉시 구입 일반 검색 매물이 거의 없어 교환 페이지를 엶 (초대장 등 안 쌓이는 건 일반 검색)
    return config.exchangeSearch && !item.exchangeId.isEmpty() && item.stackSize > 0;
}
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
    if (m_presence) {
        m_presence->stopWatchingOutsideClicks();
        delete m_presence;
        m_presence = nullptr;
    }
    if (m_hotkeys)
        m_hotkeys->clear();
    if (m_popup)
        m_popup->disconnect(this);
    if (m_exchange)
        m_exchange->disconnect(this);
    delete m_rewardScan; // 결과 창(최상위 창)도 같이 지움
    m_rewardScan = nullptr;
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
            // 다음 저장이 원본을 덮기 전에 따로 보관 (단축키·설정을 손으로 살릴 수 있게)
            const QString broken = QDir(m_dataDir).filePath(
                QStringLiteral("Config.broken-%1.txt").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));
            const bool kept = QFile::copy(m_cfgPath, broken);
            QMessageBox::warning(nullptr, QStringLiteral("설정 오류"),
                                 QStringLiteral("Config.txt를 읽지 못해 기본값으로 시작합니다.\n%1%2")
                                     .arg(e, kept ? QStringLiteral("\n원래 파일은 %1 로 보관했습니다.")
                                                        .arg(QDir::toNativeSeparators(broken))
                                                  : QString()));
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
    m_exchange = new CurrencyExchange(this);
    m_data = new DataManager(m_dataDir, m_client, this);
    m_icons = new IconCache(QDir(m_dataDir).filePath(QStringLiteral("cache/icons")), this);
    Updater::Hooks updateHooks;
    updateHooks.dataDir = QDir(m_dataDir).absolutePath();
    updateHooks.isSafeToApply = [this]() {
        return (!m_popup || !m_popup->isVisible()) && !QApplication::activeModalWidget();
    };
    m_updater = new Updater(QStringLiteral(PTS_UPDATE_REPO), QDir(m_dataDir).filePath(QStringLiteral("update")),
                            std::move(updateHooks), this);
    connect(m_updater, &Updater::stateChanged, this, [this]() {
        if (m_updateAction)
            m_updateAction->setText(m_updater->trayActionText());
        if (m_settingsDlg && !m_updater->busy())
            m_settingsDlg->setAppUpdateFinished(m_updater->buttonText());
    });
    connect(m_updater, &Updater::notification, this, [this](const QString& msg, bool warning, bool clickable) {
        notify(msg, warning ? QSystemTrayIcon::Warning : QSystemTrayIcon::Information, clickable);
    });
    connect(m_updater, &Updater::openPageRequested, this, [](const QUrl& url) { QDesktopServices::openUrl(url); });
    connect(m_updater, &Updater::quitRequested, this, [this]() {
        if (m_hotkeys)
            m_hotkeys->clear();
        qApp->quit();
    });
    m_parser = std::make_unique<ItemParser>(m_kw, m_dbs, &m_checked);
    m_hotkeys = new HotkeyManager(this);
    connect(m_hotkeys, &HotkeyManager::activated, this, &Application::onHotkey);
    m_price = new PriceSession(m_client, this);
    m_price->setNameFn([this](Game g, Lang l, const QString& id) { return currencyName(g, l, id); });

    // ---- 팝업
    m_popup = new MainPopup(m_kw);
    m_popup->applyAppearance(m_cfg);
    wirePriceSession();
    connect(m_exchange, &CurrencyExchange::finished, this, [this](Game game) {
        if (m_popup->settlementPending() && m_popup->showingSettlement() && m_popup->parsedItem().game == game)
            checkSettlement();
    });
    connect(m_client, &TradeClient::rateLimitChanged, this, &Application::refreshRateLimit);
    m_rateTimer.setInterval(1000);
    connect(&m_rateTimer, &QTimer::timeout, this, &Application::refreshRateLimit);
    PopupPresence::Hooks presenceHooks;
    presenceHooks.fitToAvailableHeight = [this](int h) { m_popup->fitToAvailableHeight(h); };
    presenceHooks.registerEsc = [this]() { return m_hotkeys->add(kEscId, 0, 0x1B); };
    presenceHooks.unregisterEsc = [this]() { m_hotkeys->remove(kEscId); };
    presenceHooks.hasEsc = [this]() { return m_hotkeys->has(kEscId); };
    m_presence = new PopupPresence(m_popup, std::move(presenceHooks), this);
    m_presence->setSavedPosition(m_cfg.popupPos);
    connect(m_popup, &MainPopup::popupMoved, this, [this](const QPoint& pos) {
        if (m_presence)
            m_presence->onUserMoved(pos);
        m_cfg.popupPosition = QStringLiteral("last");
        m_cfg.popupPos = pos;
        saveConfig();
    });
    connect(m_popup, &MainPopup::openTradeRequested, this, &Application::openTrade);
    connect(m_popup, &MainPopup::priceCheckRequested, this, &Application::priceCheck);
    connect(m_popup, &MainPopup::moreListingsRequested, this, &Application::loadMoreListings);
    connect(m_popup, &MainPopup::priceFiltersChanged, this,
            [this]() { m_price->onFiltersChanged(m_cfg.autoPriceRefresh,
                                                m_popup->isVisible() && !m_popup->showingSettlement()); });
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
    // ---- 보상 목록 OCR ({OCR})
    m_ninja = new NinjaPrices(this);
    RewardScan::Deps rewardDeps;
    rewardDeps.cfg = &m_cfg;
    rewardDeps.saveConfig = [this]() { saveConfig(); };
    rewardDeps.db = [this]() -> const GameDb* { return &m_dbs[gi(Game::Poe2)]; };
    rewardDeps.ninja = m_ninja;
    rewardDeps.dataDir = m_dataDir;
    rewardDeps.search = [this](const QString& itemText) { searchReward(itemText); };
    rewardDeps.notify = [this](const QString& msg) { notify(msg); };
    m_rewardScan = new RewardScan(std::move(rewardDeps), this);

    connect(m_popup, &MainPopup::popupHidden, this, [this]() {
        m_rateTimer.stop();
        m_price->onPopupHidden();
        if (m_presence)
            m_presence->onPopupHidden();
        m_client->cancel(m_openTradeToken);
        m_openTradeToken = 0;
    });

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
    m_elevatedRestartAction =
        m_menu->addAction(QStringLiteral("관리자 권한으로 다시 실행"), this, &Application::restartElevated);
    m_elevatedRestartAction->setVisible(false);
    // 업데이트: 새 버전을 모르면 확인(있으면 바로 설치), 알면 설치
    m_updateAction = m_menu->addAction(m_updater->trayActionText());
    connect(m_updateAction, &QAction::triggered, m_updater, &Updater::triggerManual);
    m_menu->addSeparator();
    // 문제가 생겼을 때 바로 다시 켜기 ({Restart} 단축키와 같음, 같은 데이터 폴더·권한으로)
    m_menu->addAction(QStringLiteral("다시 시작"), this, &Application::restart);
    m_menu->addAction(QStringLiteral("종료"), qApp, &QApplication::quit);
    // 새 버전 알림을 누르면 바로 설치 (설치 못 하는 환경이면 릴리즈 페이지)
    connect(m_tray, &QSystemTrayIcon::messageClicked, m_updater, &Updater::onNoticeClicked);
    m_tray->setContextMenu(m_menu);
    m_tray->show();

    // ---- 데이터
    for (Game g : {Game::Poe1, Game::Poe2}) {
        if (m_data->hasCache(g))
            loadGame(g);
    }
    for (Game g : {Game::Poe1, Game::Poe2}) {
        if (m_cfg.game == QStringLiteral("poe1") && g != Game::Poe1)
            continue;
        if (m_cfg.game == QStringLiteral("poe2") && g != Game::Poe2)
            continue;
        if (!m_data->hasCache(g))
            updateGame(g, nullptr, true);
        else if (m_cfg.checkUpdates && m_data->isStale(g, m_cfg.dataMaxAgeDays))
            updateGame(g, nullptr, false);
    }
    connect(m_data, &DataManager::progress, this, [this](const QString& m) { m_tray->setToolTip(m); });

    // ---- 트리거
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, &Application::onClipboardChanged);
    m_fgTimer.setInterval(500);
    connect(&m_fgTimer, &QTimer::timeout, this, &Application::onForegroundTick);
    m_fgTimer.start();
    m_expectTimer.setSingleShot(true);
    connect(&m_expectTimer, &QTimer::timeout, this, [this]() {
        if (m_expect == Expect::Search)
            qWarning() << "item copy timed out (clipboard unchanged)";
        m_expect = Expect::None;
        m_copyRetryTimer.stop();
    });
    // 게임이 첫 복사 입력을 놓치면 아무 일도 안 일어나 단축키를 두 번 눌러야 했음 -> 한 번만 다시 보냄
    m_copyRetryTimer.setSingleShot(true);
    connect(&m_copyRetryTimer, &QTimer::timeout, this, [this]() {
        if (m_expect != Expect::Search || !platform::foregroundGame().foreground)
            return;
        qInfo() << "item copy retry";
        platform::sendCopy(true, m_runVk);
    });

    applyConfig();

    // ---- 프로그램 업데이트: 시작 15초 뒤 한 번, 이후 6시간마다
    m_updateTimer.setSingleShot(true);
    connect(&m_updateTimer, &QTimer::timeout, this, [this]() {
        m_updater->checkForUpdate(false);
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

    const QString hint = m_cfg.runShortcutHint();
    const QString usage = hint.isEmpty()
                              ? QStringLiteral("사용법: 설정 > 단축키에서 아이템 검색 단축키를 지정하세요")
                              : QStringLiteral("사용법: 게임에서 아이템에 마우스를 올리고 %1").arg(hint);
    notify(QStringLiteral("프로그램을 시작합니다.\n%1\n종료: 트레이 아이콘 우클릭 → 종료").arg(usage));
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

void Application::updateGame(Game g, std::function<void()> then, bool force)
{
    m_data->update(g, [this, g, then](bool ok, bool changed, const QString& err) {
        if (ok) {
            const bool loaded = m_dbs[gi(g)].loaded(Lang::Ko) || m_dbs[gi(g)].loaded(Lang::En);
            if (changed || !loaded)
                loadGame(g);
            m_tray->setToolTip(QStringLiteral("Poe Trade Search %1").arg(QStringLiteral(PTS_VERSION)));
        } else {
            notify(QStringLiteral("%1 거래소 데이터를 업데이트하지 못했습니다.\n%2")
                       .arg(g == Game::Poe1 ? QStringLiteral("PoE1") : QStringLiteral("PoE2"), err),
                   QSystemTrayIcon::Warning);
        }
        if (m_settingsDlg) {
            // fixLeagues() 가 바꾼 리그를 설정창 OK 가 예전 값으로 덮지 않게 목록부터 다시 채움
            if (ok)
                m_settingsDlg->refreshLeagues(gi(g), m_dbs[gi(g)], m_cfg.leagueFor(g));
            m_settingsDlg->setDataUpdateFinished(gi(g));
        }
        if (then)
            then();
    }, force);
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

// 거래소가 검색을 "Invalid query"(code 2)로 거절함. 끝난 리그로 검색해도 이렇게 오는데,
// 데이터(리그 목록)는 시작할 때만 받으므로 켜 둔 채 새 리그가 열리면 지난 리그가 그대로 남음.
// 리그 목록을 다시 받아 fixLeagues() 가 지금 리그로 바꾸게 함 (바뀌면 팝업이 알아서 다시 조회).
// 진짜 잘못된 쿼리일 수도 있으니 게임당 10분에 한 번만.
void Application::recheckLeagues(Game g, const QString& rejectedLeague)
{
    if (rejectedLeague != m_cfg.leagueFor(g) || m_data->isUpdating(g))
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    qint64& last = m_leagueRecheckAt[gi(g)];
    if (last > 0 && now - last < 10 * 60 * 1000)
        return;
    last = now;
    // 목록이 이미 최신(304)이라 다시 읽지 않아도 설정 리그가 목록에 없으면 바꾸도록 끝나고 한 번 더 확인
    updateGame(g, [this]() { fixLeagues(); });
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
    const Lang s = m_cfg.serverType == 1 ? Lang::Ko : m_cfg.serverType == 2 ? Lang::En : itemLang;
    // 카카오가 응답하지 않는 동안(TradeClient::kDownMs)은 글로벌로. 리그 id 와 매물은 같은 realm 이라 같음
    if (s == Lang::Ko && m_client && m_client->isServerDown(Lang::Ko))
        return Lang::En;
    return s;
}

// 카카오 검색이 응답 없음으로 실패했으면 팝업을 글로벌로 돌림. 이번에 카카오 -> 글로벌로 바꿨을 때만 true.
// 이미 글로벌인데 카카오로 갔다면(이름을 영어로 못 바꿔 buildTradeQuery 가 아이템 언어 서버로 되돌림)
// 다시 검색해도 또 카카오로 가므로 false (안 그러면 실패 -> 재검색이 끝없이 돎)
bool Application::fallBackToGlobal(Lang failedServer)
{
    if (failedServer != Lang::Ko || !m_client->isServerDown(Lang::Ko) || !m_popup->hasItem() ||
        m_popup->server() != Lang::Ko)
        return false;
    m_popup->setServer(serverFor(m_popup->parsedItem().lang));
    return m_popup->server() == Lang::En;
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
        m_copyRetryTimer.stop();
        m_runText = text;
        m_runAt = QDateTime::currentMSecsSinceEpoch();
        handleItemText(text);
        return;
    }
    // 재시도 복사가 늦게 들어온 같은 아이템은 무시
    if (!m_runText.isEmpty() && text == m_runText && QDateTime::currentMSecsSinceEpoch() - m_runAt < 1500)
        return;
    if (m_paused || m_customRun)
        return;
    if (!platform::foregroundGame().foreground)
        return;
    handleItemText(text);
}

Game Application::activeHotkeyGame(bool found, Game detectedGame) const
{
    if (m_cfg.game == QStringLiteral("poe1"))
        return Game::Poe1;
    if (m_cfg.game == QStringLiteral("poe2"))
        return Game::Poe2;
    return found ? detectedGame : m_lastGame;
}

void Application::onForegroundTick()
{
    const platform::GameWindow w = platform::foregroundGame();
    if (w.found)
        m_lastGame = w.game;
    if (w.foreground) {
        const Game activeGame = activeHotkeyGame(w.found, w.game);
        if (!m_hotkeysOn || m_hotkeysGame != activeGame) {
            if (m_hotkeysOn)
                unregisterHotkeys();
            registerHotkeys(activeGame);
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
    m_presence->onForegroundChanged(w.foreground);
}

void Application::registerHotkeys(Game activeGame)
{
    m_hotkeysOn = true;
    m_hotkeysGame = activeGame;
    for (int i = 0; i < m_cfg.shortcuts.size(); ++i) {
        const Shortcut& s = m_cfg.shortcuts[i];
        if (s.keycode > 0 && !s.value.trimmed().isEmpty() && s.matchesGame(activeGame)) {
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
        m_presence->onEscHotkey();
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
    if (lower.startsWith(kOcr)) {
        const platform::GameWindow w = platform::foregroundGame();
        if (!w.found || !w.foreground)
            return;
        if (w.game != Game::Poe2) {
            notify(QStringLiteral("{OCR} 보상 목록 인식은 PoE2 전용입니다."));
            return;
        }
        m_rewardScan->trigger();
        return;
    }
    if (lower.startsWith(kRun)) {
        m_selfClipboardText.clear();
        m_runText.clear();
        m_expect = Expect::Search;
        QGuiApplication::clipboard()->clear();
        m_expectTimer.start(1500);
        m_copyRetryTimer.start(350);
        // {Run} 은 Ctrl+Alt+C(고급 설명)로 복사해서 등급까지 가져옴
        m_runVk = m_cfg.shortcuts[idx].keycode;
        platform::sendCopy(true, m_runVk);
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
                const QString hint = m_cfg.runShortcutHint();
                const QString suffix = hint.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(hint);
                notify(QStringLiteral("거래소 데이터를 받는 중입니다. 완료되면 다시 검색해 주세요%1.").arg(suffix));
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
    // 미감정 고유 후보 그림 (poecdn, 거래소 요청 제한과 별개)
    {
        const QStringList urls = m_popup->uniquePickIconUrls();
        const int generation = m_popup->uniquePickGeneration();
        for (int i = 0; i < urls.size(); ++i) {
            if (!urls[i].isEmpty())
                m_icons->get(urls[i], [this, generation, i](const QString& path) {
                    m_popup->setUniquePickIcon(generation, i, path);
                });
        }
    }
    // 영향/엘드리치/분열 배지: 게임 이름판 문양 먼저, 못 받으면 오브 아이콘 (영향 엑잘티드 오브, 섬뜩한 불씨/영액, 분열의 오브)
    auto badgeSources = m_popup->badgeIconSources();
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
    m_presence->show();
    refreshRateLimit();

    if (m_cfg.autoPriceCheck)
        priceCheck();
}

void Application::searchReward(const QString& text)
{
    // OCR 로 맞춘 보상 아이템을 클립보드 텍스트처럼 만든 것을 기존 검색 창으로
    platform::focusGame();
    m_lastGame = Game::Poe2;
    if (auto item = parseItem(text, Game::Poe2)) {
        if (item->isGem && item->level > 0)
            item->checkLevel = true;
        showParsedItem(*item);
    }
}

void Application::reopenLast()
{
    if (!m_popup->hasItem()) {
        notify(QStringLiteral("다시 열 창이 없습니다."));
        return;
    }
    m_presence->show();
    refreshRateLimit();
    if (m_cfg.autoPriceCheck && m_popup->showingSettlement())
        checkSettlement();
}

void Application::refreshRateLimit()
{
    if (!m_client || !m_popup)
        return;
    const RateLimiter::Status st = m_client->rateLimitStatus(TradeClient::Policy::Search);
    m_popup->setRateLimitStatus(st);
    const bool exchangeWaiting = m_popup->hasItem() && usesExchangePage(m_cfg, m_popup->parsedItem()) &&
                                 m_client->waitMs(TradeClient::Policy::Exchange) > 0;
    m_popup->setTradeRateLimited(st.waitMs > 0 || exchangeWaiting);
    if (m_popup->isVisible() && (st.hasActivity() || exchangeWaiting)) {
        if (!m_rateTimer.isActive())
            m_rateTimer.start();
    } else {
        m_rateTimer.stop();
    }
}

void Application::showPopupMessage(const QString& title, const QString& msg, const QUrl& tradeUrl)
{
    const bool offerDirectSearch = !tradeUrl.isEmpty();
    QMessageBox box(QMessageBox::Information, title, msg,
                    offerDirectSearch ? QMessageBox::Cancel : QMessageBox::Ok,
                    m_popup->isVisible() ? m_popup : nullptr);
    box.setWindowFlags(box.windowFlags() | Qt::WindowStaysOnTopHint);
    QPushButton* openTrade = nullptr;
    if (offerDirectSearch) {
        openTrade = box.addButton(QStringLiteral("거래소에서 직접 검색"), QMessageBox::AcceptRole);
        box.button(QMessageBox::Cancel)->setText(QStringLiteral("취소"));
        box.setDefaultButton(openTrade);
    }
    box.exec();
    m_presence->afterModalClosed();
    if (openTrade && box.clickedButton() == openTrade)
        QDesktopServices::openUrl(tradeUrl);
}

void Application::openTrade()
{
    if (!m_popup->hasItem())
        return;
    m_client->cancel(m_openTradeToken);
    m_openTradeToken = 0;
    m_popup->setSearchBusy(false);
    auto openBrowser = [this](const QUrl& url) {
        if (QDesktopServices::openUrl(url))
            m_popup->hide();
    };
    const QUrl fallback = m_popup->directTradeSearch();
    if (!fallback.isEmpty()) {
        openBrowser(fallback);
        return;
    }

    const SearchSnapshot snapshot = m_popup->searchSnapshot();
    const ParsedItem& it = snapshot.item;
    const Game g = it.game;
    const QString league = m_cfg.leagueFor(g);
    const Lang server = snapshot.server;
    const bool searchWaiting = m_client->waitMs(TradeClient::Policy::Search) > 0;

    if (usesExchangePage(m_cfg, it)) {
        const QString want = Rates::exchangePayFor(g, it.exchangeId);
        const QUrl directUrl = endpoints::redirectExchange(
            g, server, league, QJsonDocument(TradeClient::exchangeQuery(want, it.exchangeId)).toJson(QJsonDocument::Compact));
        if (searchWaiting || m_client->waitMs(TradeClient::Policy::Exchange) > 0) {
            openBrowser(directUrl);
            return;
        }
        const quint64 token = m_openTradeToken = m_client->newToken();
        m_popup->setSearchBusy(true);
        // 시세 조회와 같은 방향: 화폐를 내고 이 아이템을 받는 판매 매물
        m_client->exchange(
            g, server, league, want, it.exchangeId,
            [this, token, g, server, league, directUrl](const TradeClient::ExchangeResult& r) {
                if (token != m_openTradeToken)
                    return;
                m_openTradeToken = 0;
                m_popup->setSearchBusy(false);
                if (r.rateLimited) {
                    showPopupMessage(QStringLiteral("거래소 요청 제한"), QStringLiteral("거래소가 요청을 제한했습니다."), directUrl);
                    return;
                }
                if (!r.error.isEmpty() && fallBackToGlobal(server)) {
                    openTrade(); // 카카오 응답 없음 -> 글로벌 거래소로
                    return;
                }
                if (!r.error.isEmpty() || r.id.isEmpty()) {
                    showPopupMessage(QStringLiteral("검색 실패"),
                                     QStringLiteral("거래소 교환 검색 실패: %1").arg(r.error.isEmpty() ? QStringLiteral("결과 없음") : briefError(r.error)));
                    return;
                }
                QDesktopServices::openUrl(endpoints::webExchange(g, server, league, r.id));
                m_popup->hide();
            },
            token);
        return;
    }

    RequestContext tradeCtx = snapshot.requestContext(league, true);
    if (m_popup->usingFallbackDirectTrade() && snapshot.tradeStatus == QStringLiteral("securable")) {
        tradeCtx.status = QStringLiteral("available");
        if (snapshot.indexedAuto)
            tradeCtx.indexed = QueryBuilder::indexedDefault(m_cfg.searchBeforeDay, tradeCtx.status);
    }
    const TradeQuery req = buildTradeQuery(it, snapshot.state, m_kw, &m_dbs[gi(g)], tradeCtx);
    if (!req.warning.isEmpty())
        notify(req.warning, QSystemTrayIcon::Warning);
    const QJsonObject& q = req.query;
    const QUrl directUrl = endpoints::redirectSearch(g, req.server, league, QJsonDocument(q).toJson(QJsonDocument::Compact));

    if (m_cfg.serverRedirect || searchWaiting) {
        openBrowser(directUrl);
        return;
    }
    const quint64 token = m_openTradeToken = m_client->newToken();
    m_popup->setSearchBusy(true);
    m_client->search(
        g, req.server, league, q,
        [this, token, g, lang = req.server, league, directUrl](const TradeClient::SearchResult& r) {
            if (token != m_openTradeToken)
                return;
            m_openTradeToken = 0;
            m_popup->setSearchBusy(false);
            if (r.rateLimited) {
                showPopupMessage(QStringLiteral("거래소 요청 제한"), QStringLiteral("거래소가 요청을 제한했습니다."), directUrl);
                return;
            }
            if (r.tooComplex) {
                showPopupMessage(QStringLiteral("검색 조건이 너무 복잡합니다"),
                                 QStringLiteral("선택한 필터 조합이 비로그인 검색 한도를 넘었습니다.\n"
                                                "거래소에 로그인한 브라우저에서 같은 조건으로 검색할 수 있습니다."),
                                 directUrl);
                return;
            }
            if (!r.error.isEmpty() && r.unreachable && fallBackToGlobal(lang)) {
                openTrade(); // 카카오 응답 없음 -> 글로벌 거래소로
                return;
            }
            if (!r.error.isEmpty()) {
                if (r.invalidQuery)
                    recheckLeagues(g, league); // 끝난 리그일 수 있음
                showPopupMessage(QStringLiteral("검색 실패"),
                                 QStringLiteral("거래소 검색 실패: %1\n한국/글로벌 거래소에 접속되는지 확인한 뒤 다시 시도해 주세요.").arg(briefError(r.error)));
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
    connect(m_price, &PriceSession::searchTooComplex, m_popup,
            [this](Game game, Lang server, const QString& league, const QJsonObject& query) {
                m_popup->setDirectTradeSearch(
                    endpoints::redirectSearch(game, server, league, QJsonDocument(query).toJson(QJsonDocument::Compact)));
            });
    connect(m_price, &PriceSession::columns, m_popup, [this](const PriceColumns& c) { m_popup->priceColumns(c); });
    connect(m_price, &PriceSession::row, m_popup, &MainPopup::priceAddRow);
    connect(m_price, &PriceSession::done, m_popup, [this](const PriceOutcome& o) {
        m_popup->priceDone(o.summary, o.count, o.tooltip, o.note.amount, o.note.currency, o.fellBack, o.total);
    });
    connect(m_price, &PriceSession::pageStatus, m_popup, [this](const PricePageStatus& p) {
        m_popup->pricePageStatus(p.hasMore, p.loaded, p.total, p.message, p.exchangeCount, p.fellBack);
    });
    connect(m_price, &PriceSession::currenciesNeeded, this,
            [this](Game g, Lang l, const QStringList& ids) { loadCurrencyIcons(g, l, ids); });
    connect(m_price, &PriceSession::listingsForIcon, this, &Application::learnIcon);
    connect(m_price, &PriceSession::searchRejected, this, &Application::recheckLeagues);
    // 카카오가 응답하지 않으면 같은 조건으로 글로벌에서 다시 조회
    connect(m_price, &PriceSession::serverUnreachable, this, [this](Game, Lang server) {
        if (fallBackToGlobal(server) && m_popup->isVisible())
            priceCheck();
    });
    connect(m_client, &TradeClient::serverUnavailable, this, [this](Lang server) {
        if (server == Lang::Ko)
            notify(QStringLiteral("카카오 거래소가 응답하지 않아 %1분 동안 글로벌(GGG) 거래소로 검색합니다.")
                       .arg(TradeClient::kDownMs / 60000));
    });
}

void Application::priceCheck()
{
    m_price->stopRefresh();
    if (!m_popup->hasItem() || m_popup->awaitingUniquePick()) // 미감정 고유는 후보를 고른 뒤에 조회
        return;
    if (m_popup->showingSettlement()) {
        checkSettlement();
        return;
    }
    const Game g = m_popup->parsedItem().game;
    const PriceSession::Target target{g, m_popup->server(), m_cfg.leagueFor(g)};
    loadCurrencyIcons(g, target.server, {QStringLiteral("chaos"), QStringLiteral("divine"), QStringLiteral("exalted"),
                                         QStringLiteral("mirror")});
    // 환율 대기 뒤 팝업 스냅샷을 한 시점에 읽음
    m_price->startLookup(target, [this, target]() -> std::optional<PriceSession::Request> {
        if (!m_popup->hasItem())
            return std::nullopt;
        const Game game = target.game;
        const SearchSnapshot snapshot = m_popup->searchSnapshot();
        const TradeQuery req =
            buildTradeQuery(snapshot.item, snapshot.state, m_kw, &m_dbs[gi(game)], snapshot.requestContext(target.league, false));
        PriceSession::Request r;
        r.item = snapshot.item;
        r.query = req.query;
        if (m_cfg.fallbackDirectTrade && snapshot.tradeStatus == QStringLiteral("securable")) {
            RequestContext fbCtx = snapshot.requestContext(target.league, false);
            fbCtx.status = QStringLiteral("available");
            if (snapshot.indexedAuto)
                fbCtx.indexed = QueryBuilder::indexedDefault(m_cfg.searchBeforeDay, fbCtx.status);
            r.fallbackQuery = buildTradeQuery(snapshot.item, snapshot.state, m_kw, &m_dbs[gi(game)], fbCtx).query;
        }
        r.lang = req.server;
        r.count = snapshot.listCount;
        if (m_cfg.exchangeSearch)
            r.exchangeId = r.item.exchangeId;
        return r;
    });
}

void Application::checkSettlement()
{
    const ParsedItem& item = m_popup->parsedItem();
    const auto status = m_exchange->ensureLatest(item.game);
    if (status == CurrencyExchange::Status::Loading) {
        m_popup->settlementLoading();
        return;
    }
    m_popup->settlementDone(m_exchange->quote(item.game, m_cfg.leagueFor(item.game), item.exchangeId),
                            status == CurrencyExchange::Status::Unavailable);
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
    SettingsDialog dlg(m_cfg, m_dbs, &m_checked, statText, ver, m_updater->buttonText(), m_popup->isVisible() ? m_popup : nullptr);
    m_settingsDlg = &dlg;
    connect(&dlg, &SettingsDialog::updateDataRequested, this,
            [this](int g) { updateGame(g == 0 ? Game::Poe1 : Game::Poe2, nullptr, true); });
    connect(&dlg, &SettingsDialog::appUpdateRequested, m_updater, &Updater::triggerManual);
    const int rc = dlg.exec();
    m_settingsDlg = nullptr;
    if (rc == QDialog::Accepted) {
        unregisterHotkeys();
        const bool wasRunAsAdmin = m_cfg.runAsAdmin;
        m_cfg = dlg.result();
        saveConfig();
        applyConfig();
        // 방금 켰으면 다음 실행까지 기다리지 않고 바로 관리자 권한으로 재실행
        if (m_cfg.runAsAdmin && !wasRunAsAdmin && !platform::isAdministrator()) {
            m_presence->afterModalClosed();
            restartElevated();
            return;
        }
    }
    m_presence->afterModalClosed();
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
        const platform::GameWindow w = platform::foregroundGame();
        registerHotkeys(activeHotkeyGame(w.found, w.game));
    }
    if (m_popup && !m_popup->hasItem())
        m_popup->applyAppearance(m_cfg);
    const bool syncedCfg = m_popup && m_popup->hasItem()
                               ? m_popup->syncConfig(m_cfg, serverFor(m_popup->parsedItem().lang))
                               : false;
    const bool syncedLeague = syncPopupLeague();
    if (syncedCfg && !syncedLeague)
        resetPopupPrices();
    prefetchRates();
    if (m_updater)
        m_updater->setMode(Updater::parseMode(m_cfg.appUpdate));
    if (m_presence)
        m_presence->setPolicy({m_cfg.popupPosition, m_cfg.closeOnOutsideClick});
}

void Application::saveConfig()
{
    QString e;
    if (!m_cfg.save(m_cfgPath, &e))
        qWarning() << "config save failed" << e;
}

void Application::restart()
{
    // 새 프로세스를 못 띄우면 지금 것을 끄지 않음 (꺼진 채로 남지 않게)
    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(),
                                 {QStringLiteral("--wait-shutdown"), QStringLiteral("--restart-data-dir"),
                                  QDir(m_dataDir).absolutePath()})) {
        notify(QStringLiteral("다시 시작하지 못했습니다. 프로그램을 직접 다시 실행해 주세요."), QSystemTrayIcon::Warning);
        return;
    }
    qApp->quit();
}

void Application::restartElevated()
{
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
}

void Application::notify(const QString& msg, QSystemTrayIcon::MessageIcon icon, bool keepUpdateNotice)
{
    if (!keepUpdateNotice && m_updater)
        m_updater->clearNoticeShown(); // 마지막 알림이 새 버전 알림일 때만 눌러서 설치
    if (m_tray && QSystemTrayIcon::supportsMessages())
        m_tray->showMessage(QStringLiteral("Poe Trade Search"), msg, icon, 5000);
    qInfo().noquote() << msg;
}

} // namespace pts
