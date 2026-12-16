// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/SettingsDialog.h"

#include "core/CheckedStore.h"
#include "core/QueryBuilder.h"
#include "core/TradeDb.h"
#include "ui/HotkeyEdit.h"
#include "ui/UiChoices.h"

#include <QCheckBox>
#include <QDesktopServices>
#include <QIcon>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>

namespace pts {

namespace {

template <typename Widget>
class SettingsInput : public Widget {
public:
    using Widget::Widget;

protected:
    void wheelEvent(QWheelEvent* event) override { event->ignore(); }
};

} // namespace

SettingsDialog::SettingsDialog(const Config& cfg, const GameDb* dbs, CheckedStore* checked, StatTextFn statText,
                               const QString& versionInfo,
                               const QString& appUpdateText, QWidget* parent)
    : QDialog(parent), m_cfg(cfg), m_checked(checked), m_statText(std::move(statText))
{
    setWindowTitle(QStringLiteral("설정"));
    setWindowFlags(windowFlags() | Qt::WindowStaysOnTopHint);

    auto* root = new QVBoxLayout(this);
    auto* tabs = new QTabWidget(this);
    root->addWidget(tabs, 1);

    // ---------------- 기본
    auto* basicScroll = new QScrollArea(tabs);
    basicScroll->setWidgetResizable(true);
    basicScroll->setFrameShape(QFrame::NoFrame);
    auto* basic = new QWidget(basicScroll);
    auto* columns = new QHBoxLayout(basic);
    auto* left = new QVBoxLayout;
    auto* right = new QVBoxLayout;
    columns->addLayout(left, 1);
    columns->addLayout(right, 1);
    const auto addGroup = [basic](QVBoxLayout* column, const QString& title) {
        auto* group = new QGroupBox(title, basic);
        auto* form = new QFormLayout(group);
        form->setVerticalSpacing(2);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        column->addWidget(group);
        return form;
    };
    auto* trade = addGroup(left, QStringLiteral("거래소"));
    auto* prices = addGroup(left, QStringLiteral("시세 조회"));
    left->addStretch();
    auto* filters = addGroup(right, QStringLiteral("검색 필터 기본값"));
    auto* popup = addGroup(right, QStringLiteral("팝업 및 동작"));
    auto* updates = addGroup(right, QStringLiteral("업데이트"));
    right->addStretch();

    m_game = new SettingsInput<QComboBox>(trade->parentWidget());
    m_game->addItem(QStringLiteral("자동 (게임 창 제목으로 판단)"), QStringLiteral("auto"));
    m_game->addItem(QStringLiteral("PoE1 고정"), QStringLiteral("poe1"));
    m_game->addItem(QStringLiteral("PoE2 고정"), QStringLiteral("poe2"));
    m_game->setCurrentIndex(qMax(0, m_game->findData(cfg.game)));
    trade->addRow(QStringLiteral("게임:"), m_game);

    m_league1 = new SettingsInput<QComboBox>(trade->parentWidget());
    m_league2 = new SettingsInput<QComboBox>(trade->parentWidget());
    fillLeagues(m_league1, dbs[0], cfg.league);
    fillLeagues(m_league2, dbs[1], cfg.leaguePoe2);
    trade->addRow(QStringLiteral("PoE1 리그:"), m_league1);
    trade->addRow(QStringLiteral("PoE2 리그:"), m_league2);

    m_server = new SettingsInput<QComboBox>(trade->parentWidget());
    m_server->addItem(QStringLiteral("자동 (아이템 언어)"));
    m_server->addItem(QStringLiteral("한국 (카카오)"));
    m_server->addItem(QStringLiteral("글로벌 (GGG)"));
    m_server->setCurrentIndex(qBound(0, cfg.serverType, 2));
    m_server->setToolTip(QStringLiteral("거래소 검색 및 시세 조회에 사용할 서버를 고릅니다. 자동은 아이템 언어에 따라 한국/글로벌을 선택합니다."));
    trade->addRow(QStringLiteral("검색 서버:"), m_server);

    m_status = new SettingsInput<QComboBox>(trade->parentWidget());
    for (const auto& sc : ui::tradeStatusChoices())
        m_status->addItem(sc.first, sc.second);
    m_status->setCurrentIndex(qMax(0, m_status->findData(cfg.tradeStatus)));
    trade->addRow(QStringLiteral("판매 방식:"), m_status);
    m_fallbackDirectTrade = new QCheckBox(QStringLiteral("즉시 구입 매물 0건이면 직접 거래도 조회"), trade->parentWidget());
    m_fallbackDirectTrade->setToolTip(QStringLiteral("판매 방식이 '즉시 구입만'일 때 매물이 0건이면 즉시 구입 + 직접 거래로 1회 자동 재조회하고 안내를 표시합니다"));
    m_fallbackDirectTrade->setChecked(cfg.fallbackDirectTrade);
    trade->addRow(m_fallbackDirectTrade);

    m_redirect = new QCheckBox(QStringLiteral("브라우저에서 직접 검색 (server_redirect)"), trade->parentWidget());
    m_redirect->setChecked(cfg.serverRedirect);
    trade->addRow(m_redirect);

    m_timeout = new SettingsInput<QSpinBox>(trade->parentWidget());
    m_timeout->setRange(1, 60);
    m_timeout->setValue(cfg.serverTimeout);
    m_timeout->setSuffix(QStringLiteral("초"));
    trade->addRow(QStringLiteral("서버 대기 시간:"), m_timeout);

    // 가격 화폐: 등가물이면 색채 같은 잡화폐로 올린 매물까지 다 나옴
    auto currencyBox = [&](Game g, const QString& cur) {
        auto* c = new SettingsInput<QComboBox>(prices->parentWidget());
        for (const TradeChoice& pc : priceCurrencies(g))
            c->addItem(pc.text, pc.id);
        if (c->findData(cur) < 0)
            c->addItem(cur, cur);
        c->setCurrentIndex(c->findData(cur));
        c->setToolTip(QStringLiteral("이 화폐로 가격을 올린 매물만 봅니다. 등가물 = 모든 화폐"));
        return c;
    };
    m_currency1 = currencyBox(Game::Poe1, cfg.priceCurrency);
    prices->addRow(QStringLiteral("가격 화폐 (PoE1):"), m_currency1);
    m_currency2 = currencyBox(Game::Poe2, cfg.priceCurrencyPoe2);
    prices->addRow(QStringLiteral("가격 화폐 (PoE2):"), m_currency2);

    m_beforeDay = new SettingsInput<QComboBox>(prices->parentWidget());
    for (auto p : {qMakePair(-1, QStringLiteral("자동 (즉시 구입만: 언제든 / 직접 거래 포함: 3일)")),
                   qMakePair(0, QStringLiteral("모두")), qMakePair(1, QStringLiteral("1일 이내")),
                   qMakePair(3, QStringLiteral("3일 이내")), qMakePair(7, QStringLiteral("1주 이내")),
                   qMakePair(14, QStringLiteral("2주 이내")),
                   qMakePair(30, QStringLiteral("1달 이내")), qMakePair(60, QStringLiteral("2달 이내"))})
        m_beforeDay->addItem(p.second, p.first);
    {
        int idx = 0;
        for (int i = 0; i < m_beforeDay->count(); ++i) {
            if (m_beforeDay->itemData(i).toInt() <= cfg.searchBeforeDay)
                idx = i;
        }
        m_beforeDay->setCurrentIndex(idx);
    }
    prices->addRow(QStringLiteral("등록일 제한:"), m_beforeDay);

    m_listCount = new SettingsInput<QComboBox>(prices->parentWidget());
    for (int n : {10, 20, 40, 60, 80})
        m_listCount->addItem(QStringLiteral("%1개").arg(n), n);
    m_listCount->setCurrentIndex(qMax(0, m_listCount->findData(cfg.searchListCount)));
    prices->addRow(QStringLiteral("시세 목록 수 (많을수록 느림):"), m_listCount);

    m_priceMin = new SettingsInput<QSpinBox>(prices->parentWidget());
    m_priceMin->setRange(0, 100000);
    m_priceMin->setValue(cfg.searchPriceMinimum);
    prices->addRow(QStringLiteral("시세 최소 가격 (0 = 전부):"), m_priceMin);

    m_collapse = new QCheckBox(QStringLiteral("시세 조회 시 계정별로 묶기"), prices->parentWidget());
    m_collapse->setToolTip(QStringLiteral("한 판매자의 매물이 시세 목록을 채우지 않도록 묶습니다."));
    m_collapse->setChecked(cfg.collapseListings);
    prices->addRow(m_collapse);

    m_autoPrice = new QCheckBox(QStringLiteral("창이 뜨면 바로 시세 조회"), prices->parentWidget());
    m_autoPrice->setChecked(cfg.autoPriceCheck);
    prices->addRow(m_autoPrice);
    m_autoPriceRefresh = new QCheckBox(QStringLiteral("검색 조건 변경 시 시세 다시 조회"), prices->parentWidget());
    m_autoPriceRefresh->setChecked(cfg.autoPriceRefresh);
    prices->addRow(m_autoPriceRefresh);
    m_exchangeSearch = new QCheckBox(QStringLiteral("화폐거래소 체결가 및 웹 일괄 교환 매물 조회"), prices->parentWidget());
    m_exchangeSearch->setToolTip(QStringLiteral("지원 품목은 체결가부터 표시. 옵션을 끄면 일반 웹 매물 조회."));
    m_exchangeSearch->setChecked(cfg.exchangeSearch);
    prices->addRow(m_exchangeSearch);

    m_statRange = new SettingsInput<QSpinBox>(filters->parentWidget());
    m_statRange->setRange(0, 50);
    m_statRange->setSuffix(QStringLiteral("%"));
    m_statRange->setValue(cfg.searchStatRange);
    m_statRange->setToolTip(QStringLiteral("옵션 최소값을 값의 N%만큼 낮춰서 채웁니다 (0 = 일치). 고유는 롤 범위 폭을 기준으로 합니다"));
    filters->addRow(QStringLiteral("옵션 값 완화:"), m_statRange);
    m_unique = new QCheckBox(QStringLiteral("고유 아이템은 옵션 전부 체크"), filters->parentWidget());
    m_unique->setChecked(cfg.autoCheckUnique);
    filters->addRow(m_unique);
    m_pseudo = new QCheckBox(QStringLiteral("가능하면 유사(pseudo) 옵션으로 검색"), filters->parentWidget());
    m_pseudo->setChecked(cfg.autoSelectPseudo);
    filters->addRow(m_pseudo);
    m_totalres = new QCheckBox(QStringLiteral("저항은 합산으로 검색"), filters->parentWidget());
    m_totalres->setChecked(cfg.autoCheckTotalres);
    filters->addRow(m_totalres);

    m_corrupt = new SettingsInput<QComboBox>(filters->parentWidget());
    m_corrupt->addItem(QStringLiteral("아이템 상태 따름 (비움)"), QString());
    m_corrupt->addItem(QStringLiteral("타락만 (yes)"), QStringLiteral("yes"));
    m_corrupt->addItem(QStringLiteral("비타락만 (no)"), QStringLiteral("no"));
    {
        const int ci = m_corrupt->findData(cfg.autoSelectCorrupt.trimmed().toLower());
        m_corrupt->setCurrentIndex(ci < 0 ? 0 : ci);
    }
    filters->addRow(QStringLiteral("장비 타락 기본값:"), m_corrupt);
    m_byType = new QLineEdit(cfg.autoSelectByType, filters->parentWidget());
    m_byType->setPlaceholderText(QStringLiteral("예: jewel,accessory.ring"));
    filters->addRow(QStringLiteral("유형으로 검색할 카테고리:"), m_byType);

    m_popupPos = new SettingsInput<QComboBox>(popup->parentWidget());
    m_popupPos->addItem(QStringLiteral("화면 가운데"), QStringLiteral("center"));
    m_popupPos->addItem(QStringLiteral("마우스 커서 근처"), QStringLiteral("cursor"));
    m_popupPos->addItem(QStringLiteral("마지막 위치"), QStringLiteral("last"));
    m_popupPos->setCurrentIndex(qMax(0, m_popupPos->findData(cfg.popupPosition)));
    popup->addRow(QStringLiteral("창 위치:"), m_popupPos);
    m_popupFontScale = new SettingsInput<QSpinBox>(popup->parentWidget());
    m_popupFontScale->setRange(80, 150);
    m_popupFontScale->setSingleStep(5);
    m_popupFontScale->setSuffix(QStringLiteral("%"));
    m_popupFontScale->setValue(qBound(80, cfg.popupFontScale, 150));
    m_popupFontScale->setToolTip(QStringLiteral("팝업 글자 크기 비율입니다 (QHD/4K 환경에서 크게 볼 때 조절, 기본 100%)"));
    popup->addRow(QStringLiteral("글자 크기:"), m_popupFontScale);
    m_popupOpacity = new SettingsInput<QSpinBox>(popup->parentWidget());
    m_popupOpacity->setRange(50, 100);
    m_popupOpacity->setSingleStep(5);
    m_popupOpacity->setSuffix(QStringLiteral("%"));
    m_popupOpacity->setValue(qBound(50, cfg.popupOpacity, 100));
    m_popupOpacity->setToolTip(QStringLiteral("팝업 창 불투명도입니다 (100% = 불투명)"));
    popup->addRow(QStringLiteral("창 투명도:"), m_popupOpacity);
    m_clipWatch = new QCheckBox(QStringLiteral("게임에서 Ctrl+C로 복사하면 창 띄우기"), popup->parentWidget());
    m_clipWatch->setToolTip(QStringLiteral("{Run} 단축키와 별개로 Ctrl+C 복사도 감지합니다."));
    m_clipWatch->setChecked(cfg.clipboardWatch);
    popup->addRow(m_clipWatch);
    m_outsideClose = new QCheckBox(QStringLiteral("게임 화면을 누르면 창 닫기"), popup->parentWidget());
    m_outsideClose->setToolTip(QStringLiteral("{Last} 단축키나 트레이로 다시 열 수 있습니다."));
    m_outsideClose->setChecked(cfg.closeOnOutsideClick);
    popup->addRow(m_outsideClose);
    m_runAsAdmin = new QCheckBox(QStringLiteral("항상 관리자 권한으로 실행"), popup->parentWidget());
    m_runAsAdmin->setToolTip(QStringLiteral("게임이 관리자 권한으로 실행 중이면 단축키와 게임 화면 클릭 닫기가 동작하지 않습니다.\n"
                                            "켜면 시작할 때 관리자 권한으로 다시 실행합니다. UAC 창에서 취소하면 일반 권한으로 계속 실행합니다."));
    m_runAsAdmin->setChecked(cfg.runAsAdmin);
#ifndef Q_OS_WIN
    m_runAsAdmin->setVisible(false);
#endif
    popup->addRow(m_runAsAdmin);
    m_ocrEngine = new SettingsInput<QComboBox>(popup->parentWidget());
    m_ocrEngine->addItem(QStringLiteral("자동 (Windows 먼저, 못 맞추면 PaddleOCR)"), QStringLiteral("auto"));
    m_ocrEngine->addItem(QStringLiteral("Windows 내장 OCR만"), QStringLiteral("windows"));
    m_ocrEngine->addItem(QStringLiteral("PaddleOCR만"), QStringLiteral("paddle"));
    m_ocrEngine->setCurrentIndex(qMax(0, m_ocrEngine->findData(cfg.ocrEngine)));
    m_ocrEngine->setToolTip(QStringLiteral("{OCR} 보상 목록 글자 인식 엔진입니다.\n"
                                           "자동: Windows 내장 OCR을 먼저 씁니다. 인식할 수 없거나 못 맞춘 줄·유사도가 낮은 줄이 있으면 "
                                           "PaddleOCR도 실행해 더 정확하게 맞춘 결과를 표시합니다.\n"
                                           "Windows 내장: 한국어 클라이언트는 Windows 언어 설정에서 한국어 \"광학 문자 인식\"이 필요합니다.\n"
                                           "PaddleOCR: 프로그램 안에서 읽습니다 (Windows 언어 설치 불필요, 조금 느림).\n"
                                           "PaddleOCR 모델은 처음 필요할 때 한 번 받습니다 (약 18MB). "
                                           "결과 창의 \"OCR 비교\"로 엔진을 비교할 수 있습니다."));
    popup->addRow(QStringLiteral("글자 인식 엔진:"), m_ocrEngine);
    m_ocrDebugSave = new QCheckBox(QStringLiteral("OCR 디버그용 캡처·원문 저장"), popup->parentWidget());
    m_ocrDebugSave->setToolTip(QStringLiteral("인식 문제를 확인할 때만 켜세요. 켜면 스캔할 때 data/ocr/last.png 이미지와 로그에 인식 원문을 남깁니다."));
    m_ocrDebugSave->setChecked(cfg.ocrDebugSave);
    popup->addRow(m_ocrDebugSave);

    m_appUpdate = new SettingsInput<QComboBox>(updates->parentWidget());
    m_appUpdate->addItem(QStringLiteral("새 버전 알림만"), QStringLiteral("notify"));
    m_appUpdate->addItem(QStringLiteral("자동으로 받아서 설치"), QStringLiteral("auto"));
    m_appUpdate->addItem(QStringLiteral("확인 안 함"), QStringLiteral("off"));
    m_appUpdate->setCurrentIndex(qMax(0, m_appUpdate->findData(cfg.appUpdate)));
    m_appUpdate->setToolTip(QStringLiteral("GitHub Release를 기준으로 확인합니다. 자동 설치는 배포 빌드에서만 동작합니다"));
    {
        auto* row = new QHBoxLayout;
        row->addWidget(m_appUpdate, 1);
        m_appUpdateBtn = new QPushButton(appUpdateText.isEmpty() ? QStringLiteral("지금 확인") : appUpdateText, updates->parentWidget());
        m_appUpdateBtn->setToolTip(QStringLiteral("새 버전을 확인하고, 있으면 받아서 설치합니다"));
        connect(m_appUpdateBtn, &QPushButton::clicked, this, [this]() {
            m_appUpdateBtn->setEnabled(false);
            m_appUpdateBtn->setText(QStringLiteral("진행 중... (결과는 트레이 알림)"));
            emit appUpdateRequested();
        });
        row->addWidget(m_appUpdateBtn);
        updates->addRow(QStringLiteral("프로그램 업데이트:"), row);
    }

    m_updates = new QCheckBox(QStringLiteral("시작할 때 거래소 데이터 자동 확인"), updates->parentWidget());
    m_updates->setChecked(cfg.checkUpdates);
    updates->addRow(m_updates);
    m_dataAge = new SettingsInput<QSpinBox>(updates->parentWidget());
    m_dataAge->setRange(0, 90);
    m_dataAge->setSpecialValueText(QStringLiteral("매 실행"));
    m_dataAge->setValue(cfg.dataMaxAgeDays);
    m_dataAge->setSuffix(QStringLiteral("일"));
    m_dataAge->setToolTip(QStringLiteral("매 실행(0): 시작할 때 변경된 파일만 304 조건부 요청으로 빠르게 확인합니다 (30분 이내 재실행은 생략)"));
    updates->addRow(QStringLiteral("데이터 갱신 주기:"), m_dataAge);

    auto* upd = new QHBoxLayout;
    m_dataBtn[0] = new QPushButton(QStringLiteral("PoE1 데이터 갱신"), updates->parentWidget());
    m_dataBtn[1] = new QPushButton(QStringLiteral("PoE2 데이터 갱신"), updates->parentWidget());
    connect(m_dataBtn[0], &QPushButton::clicked, this, [this]() {
        m_dataBtn[0]->setEnabled(false);
        emit updateDataRequested(0);
    });
    connect(m_dataBtn[1], &QPushButton::clicked, this, [this]() {
        m_dataBtn[1]->setEnabled(false);
        emit updateDataRequested(1);
    });
    upd->addWidget(m_dataBtn[0]);
    upd->addWidget(m_dataBtn[1]);
    updates->addRow(upd);
    auto* ver = new QLabel(versionInfo, updates->parentWidget());
    ver->setStyleSheet(QStringLiteral("color:#b4b4b4;")); // palette(mid) 는 다크 테마에서 안 보임

    // GitHub 저장소 뱃지 (라이선스·고지 문구는 README 에만 둠)
    {
        const QString home = QStringLiteral("https://github.com/%1").arg(QStringLiteral(PTS_HOMEPAGE_REPO));
        auto* row = new QHBoxLayout;
        auto* gh = new QToolButton(updates->parentWidget());
        gh->setObjectName(QStringLiteral("githubLink"));
        gh->setIcon(QIcon(QStringLiteral(":/icons/github.png")));
        gh->setIconSize(QSize(16, 16));
        gh->setText(QStringLiteral("GitHub"));
        gh->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        gh->setCursor(Qt::PointingHandCursor);
        gh->setToolTip(home);
        gh->setStyleSheet(QStringLiteral(
            "QToolButton#githubLink{background:#24292f;color:#f0f0f0;border:1px solid #3d444d;"
            "border-radius:4px;padding:3px 10px 3px 6px;font-weight:bold;}"
            "QToolButton#githubLink:hover{background:#32383f;border-color:#8b949e;}"));
        connect(gh, &QToolButton::clicked, this, [home]() { QDesktopServices::openUrl(QUrl(home)); });
        row->addWidget(ver);
        row->addStretch(1);
        row->addWidget(gh);
        updates->addRow(row);
    }
    basicScroll->setWidget(basic);
    tabs->addTab(basicScroll, QStringLiteral("기본"));

    // ---------------- 단축키
    auto* keys = new QWidget(tabs);
    auto* kl = new QVBoxLayout(keys);
    auto* help = new QLabel(QStringLiteral("PoE 창이 활성 상태일 때만 동작합니다. 게임 열로 PoE1/PoE2 전용 단축키를 나눌 수 있습니다. 값 예시:\n"
                                           "  {Run} 아이템 검색 (기본 PoE1 Alt+D / PoE2 Alt+V, Ctrl+Alt+C 를 대신 눌러 가져옵니다)   {Last} 마지막 창 다시 열기\n"
                                           "  {OCR} 복사 안 되는 보상 목록(탐험 룬 조합) 글자 인식 시세 (기본 PoE2 Alt+Shift+V, 처음엔 영역 드래그)\n"
                                           "  {Enter}/hideout{Enter} 은신처   {Enter}/exit{Enter} 로그아웃(캐릭터 선택)\n"
                                           "  ^{Enter}감사합니다{Enter} 마지막 귓속말에 답장 (키 한 번에 명령 하나)\n"
                                           "  {Pause} 일시정지   {Restart} 재시작   {Link}URL{Link} 링크 열기"),
                            keys);
    help->setStyleSheet(QStringLiteral("color:#b4b4b4;"));
    help->setWordWrap(true);
    kl->addWidget(help);
    m_shortcuts = new QTableWidget(0, 3, keys);
    m_shortcuts->setHorizontalHeaderLabels({QStringLiteral("단축키"), QStringLiteral("게임"), QStringLiteral("작업값")});
    m_shortcuts->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    m_shortcuts->setColumnWidth(0, 140);
    m_shortcuts->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
    m_shortcuts->setColumnWidth(1, 76);
    m_shortcuts->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_shortcuts->verticalHeader()->setVisible(false);
    for (const Shortcut& s : cfg.shortcuts)
        addShortcutRow(s);
    kl->addWidget(m_shortcuts, 1);
    auto* kb = new QHBoxLayout;
    auto* add = new QPushButton(QStringLiteral("추가"), keys);
    auto* del = new QPushButton(QStringLiteral("삭제"), keys);
    connect(add, &QPushButton::clicked, this, [this]() { addShortcutRow({}); });
    connect(del, &QPushButton::clicked, this, [this]() {
        const int r = m_shortcuts->currentRow();
        if (r >= 0)
            m_shortcuts->removeRow(r);
    });
    kb->addWidget(add);
    kb->addWidget(del);
    kb->addStretch(1);
    kl->addLayout(kb);
    tabs->addTab(keys, QStringLiteral("단축키"));

    // ---------------- 자동 체크
    auto* chk = new QWidget(tabs);
    auto* cl = new QVBoxLayout(chk);
    auto* ch = new QLabel(QStringLiteral("팝업에서 옵션 줄을 우클릭하면 여기에 등록됩니다 (고정 옵션 제외).\n"
                                         "Ctrl+Alt+C 고급 설명으로 복사하면 1~2등급일 때만 자동으로 체크합니다."),
                          chk);
    ch->setStyleSheet(QStringLiteral("color:#b4b4b4;"));
    ch->setWordWrap(true);
    cl->addWidget(ch);
    m_checkedList = new QListWidget(chk);
    cl->addWidget(m_checkedList, 1);
    auto* rm = new QPushButton(QStringLiteral("선택 삭제"), chk);
    connect(rm, &QPushButton::clicked, this, [this]() {
        const int r = m_checkedList->currentRow();
        if (r >= 0 && m_checked) {
            m_checked->remove(r);
            m_checked->save();
            refreshChecked();
        }
    });
    cl->addWidget(rm, 0, Qt::AlignLeft);
    tabs->addTab(chk, QStringLiteral("자동 체크"));
    refreshChecked();

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(bb);

    // 기본 탭을 한 화면에 맞추되, 작은 화면에서는 스크롤을 허용한다.
    const QSize content = basic->sizeHint();
    const QSize available = screen()->availableGeometry().size();
    resize(qMin(content.width() + 40, available.width() - 32),
           qMin(content.height() + 90, available.height() - 48));
}

void SettingsDialog::fillLeagues(QComboBox* c, const GameDb& db, const QString& current)
{
    c->setEditable(true);
    const TradeDb& d = db.loaded(Lang::En) ? db[Lang::En] : db[Lang::Ko];
    for (const auto& l : d.leagues())
        c->addItem(l.id);
    int i = c->findText(current);
    if (i < 0) {
        c->addItem(current);
        i = c->count() - 1;
    }
    c->setCurrentIndex(i);
}

void SettingsDialog::addShortcutRow(const Shortcut& s)
{
    const int r = m_shortcuts->rowCount();
    m_shortcuts->insertRow(r);
    auto* hk = new HotkeyEdit(m_shortcuts);
    hk->setHotkey(s.keycode, s.modifiers);
    m_shortcuts->setCellWidget(r, 0, hk);
    auto* gm = new SettingsInput<QComboBox>(m_shortcuts);
    gm->addItem(QStringLiteral("공통"), QString());
    gm->addItem(QStringLiteral("PoE1"), QStringLiteral("poe1"));
    gm->addItem(QStringLiteral("PoE2"), QStringLiteral("poe2"));
    gm->setCurrentIndex(qMax(0, gm->findData(s.game)));
    m_shortcuts->setCellWidget(r, 1, gm);
    m_shortcuts->setItem(r, 2, new QTableWidgetItem(s.value));
}

void SettingsDialog::refreshChecked()
{
    m_checkedList->clear();
    if (!m_checked)
        return;
    for (const auto& e : m_checked->entries()) {
        const QString t = m_statText ? m_statText(e.id) : e.id;
        m_checkedList->addItem(QStringLiteral("%1   [%2]").arg(t, e.key));
    }
}

void SettingsDialog::setAppUpdateFinished(const QString& buttonText)
{
    if (!m_appUpdateBtn)
        return;
    m_appUpdateBtn->setText(buttonText.isEmpty() ? QStringLiteral("지금 확인") : buttonText);
    m_appUpdateBtn->setEnabled(true);
}

void SettingsDialog::setDataUpdateFinished(int game)
{
    if (game >= 0 && game < 2 && m_dataBtn[game])
        m_dataBtn[game]->setEnabled(true);
}

void SettingsDialog::refreshLeagues(int game, const GameDb& db, const QString& appLeague)
{
    QComboBox* c = game == 0 ? m_league1 : game == 1 ? m_league2 : nullptr;
    if (!c)
        return;
    const TradeDb& d = db.loaded(Lang::En) ? db[Lang::En] : db[Lang::Ko];
    if (d.leagues().isEmpty())
        return;
    const QString opened = game == 0 ? m_cfg.league : m_cfg.leaguePoe2;
    const QString picked = c->currentText().trimmed();
    const bool inList = std::any_of(d.leagues().cbegin(), d.leagues().cend(), [&](const auto& l) { return l.id == picked; });
    const bool userPicked = picked != opened && inList;
    c->clear();
    fillLeagues(c, db, userPicked ? picked : appLeague);
}

Config SettingsDialog::result() const
{
    Config c = m_cfg;
    c.game = m_game->currentData().toString();
    c.league = m_league1->currentText().trimmed();
    c.leaguePoe2 = m_league2->currentText().trimmed();
    c.serverType = m_server->currentIndex();
    c.tradeStatus = m_status->currentData().toString();
    c.fallbackDirectTrade = m_fallbackDirectTrade->isChecked();
    c.priceCurrency = m_currency1->currentData().toString();
    c.priceCurrencyPoe2 = m_currency2->currentData().toString();
    c.searchBeforeDay = m_beforeDay->currentData().toInt();
    c.searchListCount = m_listCount->currentData().toInt();
    c.searchPriceMinimum = m_priceMin->value();
    c.searchStatRange = m_statRange->value();
    c.collapseListings = m_collapse->isChecked();
    c.autoPriceCheck = m_autoPrice->isChecked();
    c.autoPriceRefresh = m_autoPriceRefresh->isChecked();
    c.exchangeSearch = m_exchangeSearch->isChecked();
    c.popupPosition = m_popupPos->currentData().toString();
    c.popupFontScale = m_popupFontScale->value();
    c.popupOpacity = m_popupOpacity->value();
    c.closeOnOutsideClick = m_outsideClose->isChecked();
    c.clipboardWatch = m_clipWatch->isChecked();
    c.runAsAdmin = m_runAsAdmin->isChecked();
    const QString ocrEngine = m_ocrEngine->currentData().toString();
    if (ocrEngine != c.ocrEngine) {
        // 엔진을 바꾸면 배율/전처리도 그 엔진 기본값으로 (비교 창에서 다시 고를 수 있음)
        c.ocrEngine = ocrEngine;
        c.ocrScale = ocrEngine == QStringLiteral("paddle") ? 1 : Config::defaults().ocrScale;
        c.ocrPreprocess = 0;
    }
    c.ocrDebugSave = m_ocrDebugSave->isChecked();
    c.searchAutoDelay = c.autoPriceCheck ? qMax(c.searchAutoDelay, 1) : 0;
    c.autoCheckUnique = m_unique->isChecked();
    c.autoSelectPseudo = m_pseudo->isChecked();
    c.autoCheckTotalres = m_totalres->isChecked();
    c.autoSelectCorrupt = m_corrupt->currentData().toString();
    c.autoSelectByType = m_byType->text().trimmed();
    c.serverTimeout = m_timeout->value();
    c.serverRedirect = m_redirect->isChecked();
    c.checkUpdates = m_updates->isChecked();
    c.appUpdate = m_appUpdate->currentData().toString();
    c.dataMaxAgeDays = m_dataAge->value();
    c.shortcuts.clear();
    for (int r = 0; r < m_shortcuts->rowCount(); ++r) {
        auto* hk = qobject_cast<HotkeyEdit*>(m_shortcuts->cellWidget(r, 0));
        auto* gm = qobject_cast<QComboBox*>(m_shortcuts->cellWidget(r, 1));
        Shortcut s;
        s.keycode = hk ? hk->vk() : 0;
        s.modifiers = hk ? hk->modifiers() : 0;
        s.game = gm ? gm->currentData().toString() : QString();
        s.value = m_shortcuts->item(r, 2) ? m_shortcuts->item(r, 2)->text() : QString();
        if (s.keycode > 0 || !s.value.isEmpty())
            c.shortcuts.push_back(s);
    }
    return c;
}

} // namespace pts
