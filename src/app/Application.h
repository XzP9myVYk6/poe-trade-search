// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/CheckedStore.h"
#include "core/Config.h"
#include "core/ItemParser.h"
#include "core/Keywords.h"
#include "core/PriceEstimate.h"
#include "core/RewardOcr.h"
#include "core/TradeDb.h"
#include "net/PriceSession.h"
#include "net/TradeClient.h"

#include <QObject>
#include <QPointer>
#include <QSystemTrayIcon>
#include <QTimer>
#include <functional>
#include <memory>
#include <optional>

class QAction;
class QMenu;

namespace pts {

class CurrencyExchange;
class DataManager;
class HotkeyManager;
class IconCache;
class MainPopup;
class NinjaPrices;
class PopupPresence;
class RewardScan;
class SettingsDialog;
class TradeClient;
class Updater;

class Application : public QObject {
    Q_OBJECT
public:
    explicit Application(const QString& dataDir, QObject* parent = nullptr);
    ~Application() override;

    bool start(QString* error);

    // 개발용: 아이템 텍스트를 클립보드 거치지 않고 바로 띄움
    void devShowItem(const QString& text) { handleItemText(text); }
    QWidget* popupWidget() const;

private:
    // 트리거
    void onClipboardChanged();
    void onForegroundTick();
    void onHotkey(int id);

    // 동작
    void handleItemText(const QString& text);
    std::optional<ParsedItem> parseItem(const QString& text, Game game);
    void showParsedItem(const ParsedItem& item);
    void searchReward(const QString& text); // {OCR} 결과 줄 클릭 -> 거래소 검색 (클립보드 형식 텍스트)
    void reopenLast(); // 실수로 닫았을 때
    void openTrade();
    void priceCheck();
    void checkSettlement();
    void loadMoreListings();
    void wirePriceSession();
    void copyPriceNote(const QString& note);
    void copyText(const QString& text, const QString& message);
    void openSettings();

    // 환율은 PriceSession 이 가짐 (30분 캐시 / 실패 시 60초 뒤 재시도). 여기선 미리 받을 대상만 고름
    void prefetchRates();

    // 아이콘
    static QString iconKey(const ParsedItem& it);
    void showIconFor(const ParsedItem& it);
    void learnIcon(const ParsedItem& it, const QVector<Listing>& listings);
    void onRemember(const QString& statKey, const QString& top, bool on);

    // 데이터
    void loadGame(Game g);
    void updateGame(Game g, std::function<void()> then = nullptr, bool force = false);
    void fixLeagues();
    void recheckLeagues(Game g, const QString& rejectedLeague);
    bool fallBackToGlobal(Lang failedServer);

    Game decideGame(const QString& text) const;
    Lang serverFor(Lang itemLang) const;
    QString currencyName(Game g, Lang l, const QString& id) const;
    // 화폐 아이콘 받아서 팝업에 등록 (가격 칸/추정가에 이름 대신 아이콘)
    void loadCurrencyIcons(Game g, Lang l, const QStringList& ids);
    ParseOptions parseOptions() const;

    void registerHotkeys(Game activeGame);
    void unregisterHotkeys();
    Game activeHotkeyGame(bool found, Game detectedGame) const;
    bool syncPopupLeague();
    void resetPopupPrices();
    void refreshRateLimit();
    void applyConfig();
    void saveConfig();
    void restart();
    void restartElevated(); // UAC 거쳐 관리자 권한으로 재실행. 취소/실패면 그대로 계속 실행
    void notify(const QString& msg, QSystemTrayIcon::MessageIcon icon = QSystemTrayIcon::Information,
                bool keepUpdateNotice = false);
    void showPopupMessage(const QString& title, const QString& msg, const QUrl& tradeUrl = {});

    QString m_dataDir;
    QString m_cfgPath;
    Config m_cfg;
    bool m_freshConfig[2] = {false, false}; // 새 설정이면 리그를 현재 리그로 한 번 맞춤
    qint64 m_leagueRecheckAt[2] = {0, 0};   // 검색 거절로 리그 목록을 다시 받은 시각 (ms)
    Keywords m_kw;
    GameDb m_dbs[2];
    CheckedStore m_checked;

    TradeClient* m_client = nullptr;
    CurrencyExchange* m_exchange = nullptr;
    NinjaPrices* m_ninja = nullptr;
    RewardScan* m_rewardScan = nullptr;
    DataManager* m_data = nullptr;
    IconCache* m_icons = nullptr;
    Updater* m_updater = nullptr;
    QTimer m_updateTimer;
    QAction* m_updateAction = nullptr; // 트레이 "업데이트 확인/설치"
    QAction* m_elevatedRestartAction = nullptr;
    PriceSession* m_price = nullptr; // 시세 조회 수명 전부 (환율, 1분 캐시, 페이지, 취소)
    std::unique_ptr<ItemParser> m_parser;
    MainPopup* m_popup = nullptr;
    PopupPresence* m_presence = nullptr;
    QPointer<SettingsDialog> m_settingsDlg;
    QSystemTrayIcon* m_tray = nullptr;
    QMenu* m_menu = nullptr;
    HotkeyManager* m_hotkeys = nullptr;

    QTimer m_fgTimer;
    QTimer m_expectTimer;
    QTimer m_copyRetryTimer; // {Run} 복사가 안 들어오면 한 번 더 복사
    int m_runVk = 0;         // {Run} 단축키 글자 키 (복사 전에 뗌)
    QString m_runText;       // {Run} 으로 받은 아이템 텍스트 (재시도 복사가 늦게 들어와도 다시 띄우지 않음)
    qint64 m_runAt = 0;
    QTimer m_rateTimer;
    enum class Expect { None, Search };
    Expect m_expect = Expect::None;
    bool m_paused = false;
    bool m_customRun = false;
    bool m_ignoreClipboard = false;
    QString m_selfClipboardText;
    qint64 m_selfClipboardAt = 0;
    bool m_hotkeysOn = false;
    Game m_hotkeysGame = Game::Poe1;
    bool m_warnedGameInputPrivileges = false;
    bool m_unsupportedWarned = false;
    Game m_lastGame = Game::Poe1;
    quint64 m_openTradeToken = 0;
};

} // namespace pts
