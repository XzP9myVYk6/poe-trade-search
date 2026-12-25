// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Config.h"
#include "core/ItemParser.h"
#include "core/SearchDefaults.h"
#include "net/CurrencyExchange.h"
#include "net/PriceSession.h"
#include "net/RateLimiter.h"

#include <QHash>
#include <QPoint>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QWidget>

class QCheckBox;
class QFrame;
class QGridLayout;
class QComboBox;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QTabBar;
class QTableWidgetItem;
class QTableWidget;
class QToolButton;
class QVBoxLayout;

namespace pts {

class FilterRow;
class PropRow;
class ToggleLabel;
class Keywords;
struct GameDb;

// 원본 WinMain 팝업
class MainPopup : public QWidget {
    Q_OBJECT
public:
    explicit MainPopup(const Keywords& kw, QWidget* parent = nullptr);

    void showItem(const ParsedItem& parsed, const GameDb* gdb, const Config& cfg, Lang server);
    // 설정 변경(서버/판매방식/가격화폐)을 열려 있는 팝업에 반영. 바뀐 값이 있으면 true
    bool syncConfig(const Config& cfg, Lang server);
    void applyAppearance(const Config& cfg); // 글자 크기 / 창 투명도 반영
    void fitToAvailableHeight(int height);
private:
    void refitHeight();      // 저장한 화면 높이 기준으로 창 높이를 내용에 다시 맞춤
    void scheduleRefit();    // 대기 중인 이벤트(새 옵션 줄 표시 등) 처리 뒤 한 번 더 맞춤
    int m_availHeight = 0;
    bool m_refitPending = false;
public:
    bool hasItem() const { return m_hasItem; }
    const ParsedItem& parsedItem() const { return m_parsed; }

    ParsedItem collectItem() const; // UI 에서 고친 값 반영
    SearchSnapshot searchSnapshot() const;
    Lang server() const;
    void setServer(Lang server) { m_serverLang = server; } // 카카오 장애 시 글로벌로 (다른 조건은 그대로)

    // 일괄 교환: 선택된 받을 화폐 static id (없으면 빈 문자열)

    void setIcon(const QString& imagePath);

    // 미감정 고유: 같은 베이스 고유 후보 중 하나를 고를 때까지 시세를 조회하지 않음 (후보가 하나면 바로 고름)
    bool awaitingUniquePick() const { return m_uniquePending; }
    int uniquePickGeneration() const { return m_pickGen; }
    QStringList uniquePickIconUrls() const; // 후보 순서대로, 그림이 없으면 빈 문자열
    void setUniquePickIcon(int generation, int index, const QString& path);
    void pickUnique(int index); // 고르면 이름 + 미확인 매물로 시세 조회
    void repickUnique();        // 다시 후보 그리드로

    // 시세 표시
    bool showingSettlement() const;
    bool settlementPending() const { return m_settlementPending; }
    void settlementLoading();
    void settlementDone(const std::optional<CurrencyExchange::Quote>& quote, bool unavailable = false);
    void priceBusy(const QString& msg);   // 새 조회 시작 (표 비움)
    void priceStatus(const QString& msg); // 진행 문구만 바꿈
    void priceColumns(const PriceColumns& cols = {});
    void priceAddRow(const PriceRow& row);
    // ×N 묶기 기준: 등록 시간(agoText)만 빼고 모든 칸 + 구분 + 반올림 전 가격·화폐
    static QString priceGroupKey(const PriceRow& row);
    void priceDone(const QString& summary, const QString& count, const QString& tooltip = QString(),
                   double noteAmount = 0, const QString& noteCurrency = QString(), bool fellBack = false,
                   int total = -1);
    void pricePageStatus(bool hasMore, int loaded, int total, const QString& status = {}, int exchangeCount = -1,
                         bool fellBack = false);
    void priceIdle(const QString& msg, const QString& detail = QString()); // detail: 오류 원문 (툴팁)
    bool usingFallbackDirectTrade() const { return m_fallbackActive && !m_priceStale; }
    void showCopyFeedback(const QString& msg, bool ok = true);
    void setRateLimitStatus(const RateLimiter::Status& status);
    void clearPrices();
    void setSearchBusy(bool busy);
    void setTradeRateLimited(bool limited);
    void setDirectTradeSearch(const QUrl& url);
    QUrl directTradeSearch() const { return m_directTradeSearch; }

    void setLeagueTitle(const QString& league);
    QString leagueTitle() const { return m_leagueText; }
    // 화폐 이름(카오스/디바인/전체 이름) 아이콘. 가격 칸과 추정가에 이름 대신 아이콘
    void setUnitIcon(const QString& unitName, const QString& path);
    // 영향/엘드리치/분열 배지 아이콘: (게임 이름판 문양 이름, 못 받았을 때 쓸 거래소 정적 데이터 id)
    QVector<QPair<QString, QString>> badgeIconSources() const;
    void setBadgeSymbol(const QString& symbol, const QString& path);
    void setBadgeIcon(const QString& staticId, const QString& path);

signals:
    void openTradeRequested();
    void priceCheckRequested();
    void moreListingsRequested();
    void priceFiltersChanged();
    void settingsRequested();
    void leagueRequested(Game game, const QString& league);
    void rememberToggled(const QString& statKey, const QString& top, bool on);
    void copyPriceNoteRequested(const QString& note);
    void copyTextRequested(const QString& text, const QString& message);
    void popupMoved(const QPoint& pos);
    void popupHidden();

protected:
    void keyPressEvent(QKeyEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void paintEvent(QPaintEvent* e) override;
    void closeEvent(QCloseEvent* e) override;
    void hideEvent(QHideEvent* e) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void showItemImpl(const ParsedItem& parsed, const GameDb* gdb, Lang server);
    void renderNameHeader();
    void buildUniquePick();
    void updateUniquePickView();
    void resetPriceSource();
    void updatePriceView();
    void renderSettlementPrice();

    void buildUi();
    void clearRows();
    void installActivator(QWidget* w);
    void markStale();
    void updateTradeButton();
    void applyPresetAndRender();
    void applyRangeAndRender();
    void copyWarrantEnglish();
    void renderRows();
    void updateSelectAll();
    void renderMisc(const ItemFilterState& st);
    void applyRarityColor(const ParsedItem& it);
    void setPriceText(const QString& plain, const QString& color = QString());
    void setFallbackNotice(bool active, bool empty = false);
    QString withUnitIcons(const QString& plain) const;
    void applyUnitIcon(QTableWidgetItem* item) const;
    void copyRowPriceNote(int row);
    void showPriceContextMenu(const QPoint& pos);
    void fitPriceColumns();
    void refreshCurrencyCombo(); // 화폐 콤보를 아이콘으로 (폭 줄이기)
    void fitRowsArea(); // 속성 줄 + 옵션 줄 높이에 맞춰 영역 크기
    void relayoutPropRows(); // 보이는 속성 줄만 2열로 다시 배치 + 이름 폭 맞춤
    int filterViewportCap() const; // 화면 높이에서 옵션 영역 말고 나머지를 뺀 옵션 영역 최대 높이
    void fillLeagueCombo();
    int rangePct() const;
    ItemFilterState collectState() const;
    QString tradeStatus() const;
    QString priceCurrency() const;

    const Keywords& m_kw;
    const GameDb* m_gdb = nullptr;
    ParsedItem m_parsed; // 파서 결과 그대로
    ParsedItem m_item;   // 프리셋/범위 적용된 것 (행 렌더 기준)
    bool m_hasItem = false;
    QString m_idleText;
    int m_cfgRange = 10;
    Config m_cfg;
    QFont m_baseFont;
    double m_baseFontPt = 9.0;
    int m_fontScale = 100;


    QComboBox* m_rarity;
    QComboBox* m_preset;
    QComboBox* m_range;
    QComboBox* m_league = nullptr; // 검색할 리그
    QString m_leagueText;
    bool m_dragging = false;
    bool m_dragMoved = false;
    QPoint m_dragOffset;
    QPoint m_dragStartPos;
    QPoint m_dragTargetPos;
    Lang m_serverLang = Lang::Ko; // 검색 서버 (설정 > 기본 > 검색 서버)
    QPushButton* m_settings;
    QLabel* m_icon;
    QFrame* m_header;   // 이름/베이스 띠
    ToggleLabel* m_useName; // 고유 이름 (켜짐 = 검색에 넣음)
    ToggleLabel* m_useType; // 베이스 (끄면 유형으로 검색)
    // 헤더 양쪽 배지 (영향/엘드리치/분열/결합). 눌러서 검색 조건에 넣고 뺌
    QWidget* m_badgeBoxL;
    QWidget* m_badgeBoxR;
    enum class BadgeKind { Influence, Searing, Tangled, Fractured, Synthesised };
    struct Badge {
        QString symbol; // 게임 이름판 문양 (fractured / shaper / searing ...)
        QString iconId; // 문양을 못 받았을 때 쓸 거래소 정적 데이터 id
        QString name;   // 글자 배지에 쓰는 짧은 이름
        QString color;  // 테두리 / 글자 배지 색
        QString title;  // 툴팁용 이름 (작열의 총주교 아이템 ...)
        BadgeKind kind = BadgeKind::Influence;
        int inflIndex = -1; // Keywords::influences() 인덱스 (영향만)
    };
    QVector<Badge> m_badges;
    QVector<QToolButton*> m_badgeBtns; // 왼쪽 + 오른쪽 (대칭 배지는 두 번)
    QVector<int> m_badgeOrder;         // 버튼마다 m_badges 번호
    QHash<QString, QString> m_badgeIcons; // 정적 id -> 아이콘 파일
    bool m_searingChecked = false;
    bool m_tangledChecked = false;
    bool m_fracturedChecked = false;
    bool m_synthesisedChecked = false;
    void rebuildBadgeButtons(); // 아이템이 바뀔 때만 버튼을 다시 만듦
    void renderBadges();        // 켜짐/꺼짐, 아이콘, 폭만 갱신
    bool badgeOn(const Badge& b) const;
    void toggleBadge(int index);
    QLabel* m_name;     // 희귀 이름 표시용
    QLabel* m_info;
    ToggleLabel* m_all;
    QHBoxLayout* m_filterHeader;
    QWidget* m_filterHeaderWidget; // 옵션 머리줄 (m_rowsLayout 안, 구분선 아래)
    QLabel* m_minHeader;
    QLabel* m_maxHeader;

    QScrollArea* m_scroll;
    struct PropWidgets {
        QString key;
        QString label;
        PropRow* row = nullptr;
    };
    QVector<PropWidgets> m_props; // 아이템 속성 줄 (방어도/DPS/지도 속성 ...)
    QWidget* m_propRows;          // 옵션 목록 위 속성 줄 묶음 (2열)
    QGridLayout* m_propGrid;
    QWidget* m_propSep;
    PropRow* m_rarityRow;
    PropRow* m_lvRow;
    PropRow* m_qRow;
    PropRow* m_sockRow;
    PropRow* m_linkRow;
    PropRow* m_mirrorRow; // 복제된 아이템
    PropRow* m_notFracRow; // 분열 속성 없음
    PropRow* m_emptyPrefixRow;
    PropRow* m_emptySuffixRow;
    QWidget* m_rowsBox;
    QVBoxLayout* m_rowsLayout;
    QVector<FilterRow*> m_rows;
    QVector<QWidget*> m_rowSeps;
    QLabel* m_detail;


    QLineEdit* m_lvMin;
    QLineEdit* m_lvMax;
    QLineEdit* m_qMin;
    QLineEdit* m_qMax;
    QLineEdit* m_sMin;
    QLineEdit* m_sMax;
    QLineEdit* m_lMin;
    QLineEdit* m_lMax;
    // 아이템 상태 조건: 속성 2열 칸 + 콤보 (값 칸은 누를 수 없는 상태 글자)
    QComboBox* m_corrupt; // 모두 / 예 / 아니요 / 한 번만 / 두 번 / 수정 가능(제작 대상만)
    QComboBox* m_mutated; // 삿된(PoE1) / 함양된 바알(PoE2): 모두 / 예 / 아니요
    QComboBox* m_blight;  // PoE1 지도: 모두 / 역병 / 역병 침식
    QComboBox* m_split;   // 분할됨 (분할된 아이템만 보임)
    QComboBox* m_mirror;  // 복제된 (복제된 아이템만 보임)
    QComboBox* m_fracture;   // 분열된 아이템 (분열 안 된 비고유 장비·주얼만 보임)
    QComboBox* m_identified; // 식별됨 (미감정 아이템만 보임)
    QComboBox* m_alt;     // 강탈 가치 / 결전 보상
    PropRow* m_corruptRow;
    PropRow* m_mutatedRow;
    PropRow* m_blightRow;
    PropRow* m_splitRow;
    PropRow* m_altRow; // 문구가 길어서 2열 합침
    void updateCorruptStatus(); // 타락 콤보 빨강 + 수정 가능이면 복제 줄 잠금
    int m_mirrorBeforeLock = -1; // 수정 가능으로 잠그기 전 복제 콤보 선택 (풀면 되돌림)
    QVector<int> m_selectedInfluences; // 헤더 영향 배지로 켠 영향 (Keywords::influences() 인덱스, 아이템 순서)

    QTabBar* m_priceTabs;
    QWidget* m_settlementPanel;
    QLabel* m_settlementPrice;
    QLabel* m_settlementDetails;
    QLabel* m_settlementNotice;
    QLabel* m_fallbackNotice = nullptr;
    bool m_fallbackActive = false;
    QWidget* m_itemFilters;
    QWidget* m_webPriceControls;
    QWidget* m_webPriceFooter;
    QString m_settlementText;
    bool m_hasSettlement = false;
    bool m_defaultSettlement = false;
    bool m_settlementPending = false;
    bool m_webLookupStarted = false;
    QLabel* m_price; // 추정가 줄 (누르면 시세 조회)
    QPushButton* m_refresh = nullptr; // 다시 검색
    int m_lastPriceCol = -1;
    QString m_lastRowKey; // 같은 판매자·같은 가격 묶기
    int m_lastRowCount = 0;
    QString m_priceText, m_priceColor;
    bool m_priceStale = false;
    double m_estimateAmount = 0;
    QString m_estimateCurrency;
    QTimer m_copyFeedbackTimer;
    QHash<QString, QString> m_unitIcons; // 화폐 이름 -> 아이콘 파일
    QTableWidget* m_prices;
    bool m_priceMoreAvailable = false;
    QLineEdit* m_priceMin;
    QComboBox* m_listCount;
    QComboBox* m_status;
    QComboBox* m_currency;
    QComboBox* m_indexed;
    bool m_indexedAuto = true; // 등록일이 판매 방식을 따라가는 중
    QCheckBox* m_collapse;
    QLabel* m_priceCount;
    QLabel* m_rateLimit = nullptr; // "요청 가능 4/5" / "요청 대기 7초" (호버 시 3구간 상세)

    QPushButton* m_search;
    bool m_searchBusy = false;
    bool m_tradeRateLimited = false;
    QUrl m_directTradeSearch;
    QPushButton* m_copyEnglish;

    // 미감정 고유 후보 (매물 표 자리)
    QVector<UniqueCandidate> m_uniqueCands;
    bool m_uniquePending = false;
    int m_pickGen = 0;
    int m_pickContentHeight = 0;
    QWidget* m_pickBox;
    QScrollArea* m_pickScroll;
    QWidget* m_pickGrid;
    QGridLayout* m_pickLayout;
    QVector<QLabel*> m_pickIcons;
    QStringList m_pickIconPaths;
    QPushButton* m_repick;
    PropRow* m_unidRow; // 미확인 매물만
};

} // namespace pts
