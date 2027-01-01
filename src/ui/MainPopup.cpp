// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/MainPopup.h"

#include "core/Keywords.h"
#include "core/PriceEstimate.h"
#include "core/PriceSummary.h"
#include "core/TradeDb.h"
#include "platform/Platform.h"
#include "ui/FilterRow.h"
#include "ui/LineIcons.h"
#include "ui/ToggleLabel.h"
#include "ui/UiChoices.h"

#include <QAbstractTextDocumentLayout>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QCursor>
#include <QFontInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHash>
#include <QMenu>
#include <QPainter>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QScreen>
#include <QIcon>
#include <QLayout>
#include <QToolTip>
#include <QUrl>
#include <QRegularExpression>
#include <QStyledItemDelegate>
#include <QSet>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabBar>
#include <QTableWidget>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace pts {

namespace {

const QString kRangeTip = QStringLiteral("옵션 값 완화: 최소값을 N% 낮춰서 검색 (고유는 롤 범위 폭 기준)");
// 화면 높이를 아직 모를 때(fitToAvailableHeight 전) 옵션 영역 최대 높이
constexpr int kDefaultFilterViewportCap = 720;
constexpr int kPriceAmountRole = Qt::UserRole + 1;
constexpr int kPriceCurrencyRole = Qt::UserRole + 2;
constexpr int kBaseTooltipRole = Qt::UserRole + 3;

QString appendTooltipLine(const QString& base, const QString& extra, const QString& color = QString())
{
    if (extra.isEmpty())
        return base;
    if (base.startsWith(QLatin1Char('<'))) {
        const QString styled =
            color.isEmpty()
                ? QStringLiteral("<div style=\"margin-top:4px;\">%1</div>").arg(extra.toHtmlEscaped())
                : QStringLiteral("<div style=\"color:%1; margin-top:4px;\">%2</div>").arg(color, extra.toHtmlEscaped());
        if (base.endsWith(QStringLiteral("</div>")))
            return base.left(base.size() - 6) + styled + QStringLiteral("</div>");
        return base + styled;
    }
    return base.isEmpty() ? extra : base + QLatin1Char('\n') + extra;
}

class FilterScrollArea : public QScrollArea {
public:
    using QScrollArea::QScrollArea;

    QSize sizeHint() const override
    {
        QSize hint = QScrollArea::sizeHint();
        hint.setHeight(maximumHeight()); // fitRowsArea 가 내용 높이(화면 안 넘게)로 맞춰 둠
        return hint;
    }
};

class PriceSummaryLabel : public QLabel {
public:
    using QLabel::QLabel;

protected:
    void paintEvent(QPaintEvent* event) override
    {
        if (textFormat() != Qt::RichText) {
            QLabel::paintEvent(event);
            return;
        }

        if (m_html != text() || m_document.defaultFont() != font()) {
            m_html = text();
            m_document.documentLayout()->setPaintDevice(this);
            m_document.setDocumentMargin(0);
            m_document.setDefaultFont(font());
            m_document.setHtml(m_html);
        }
        auto* layout = m_document.documentLayout();
        const QSizeF size = layout->documentSize();
        const QTextLayout* textLayout = m_document.firstBlock().layout();
        const QTextLine line = textLayout->lineAt(0);
        if (!line.isValid()) {
            QLabel::paintEvent(event);
            return;
        }

        // 아이콘이 줄 높이를 늘려도 글자는 옆의 일반 라벨과 같은 기준선에 둠
        const QRect area = contentsRect();
        const QFontMetricsF metrics(font(), this);
        const qreal baseline = area.top() + (area.height() - metrics.height()) / 2 + metrics.ascent();
        const qreal richBaseline = textLayout->position().y() + line.y() + line.ascent();
        QPainter painter(this);
        painter.setClipRect(QRect(area.left(), 0, area.width(), height()));
        painter.translate(area.right() + 1 - size.width(), qRound(baseline - richBaseline));
        QAbstractTextDocumentLayout::PaintContext context;
        context.palette = palette();
        context.palette.setColor(QPalette::Text, palette().color(foregroundRole()));
        layout->draw(&painter, context);
    }

private:
    QTextDocument m_document;
    QString m_html;
};

void setPriceLabelColor(QLabel* label, const QColor& color)
{
    QPalette palette;
    if (color.isValid())
        palette.setColor(QPalette::WindowText, color);
    label->setPalette(palette);
}

QLineEdit* numEdit(QWidget* parent, int w = 34)
{
    auto* e = new QLineEdit(parent);
    e->setFixedWidth(w);
    e->setAlignment(Qt::AlignRight);
    e->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("^-?\\d*(\\.\\d*)?$")), e));
    return e;
}

OptDouble toOpt(const QLineEdit* e)
{
    bool ok = false;
    const double v = e->text().trimmed().toDouble(&ok);
    return ok ? OptDouble(v) : std::nullopt;
}

QString num(double v)
{
    return QString::number(v, 'f', 1).remove(QRegularExpression(QStringLiteral("\\.0$")));
}

// 버튼 아이콘 색 (팝업 글자색과 같은 흰색)
const QColor kButtonIconColor(0xe6, 0xe6, 0xe6);

// 타락 콤보의 "수정 가능" 항목 data (타락 아님 + 복제 아님, 제작 대상만)
constexpr int kModifiableCorrupt = -1;

QFrame* hline(QWidget* parent, const QString& color = QStringLiteral("#3a3a3a"))
{
    auto* f = new QFrame(parent);
    f->setFrameShape(QFrame::NoFrame);
    f->setFixedHeight(1);
    f->setStyleSheet(QStringLiteral("background:%1; border:none;").arg(color));
    return f;
}

void setBold(QWidget* w, bool on, const QString& color = QString())
{
    QFont f = w->font();
    f.setBold(on);
    w->setFont(f);
    w->setStyleSheet(on && !color.isEmpty() ? QStringLiteral("color:%1;").arg(color) : QString());
}

QColor dimColor(const QPalette& pal)
{
    const QColor fg = pal.color(QPalette::WindowText);
    const QColor bg = pal.color(QPalette::Window);
    return QColor((fg.red() * 3 + bg.red() * 2) / 5, (fg.green() * 3 + bg.green() * 2) / 5,
                  (fg.blue() * 3 + bg.blue() * 2) / 5);
}

// 게임 안 아이템 이름 색 (레어도별)
QColor rarityColor(const ParsedItem& it)
{
    const QString& r = it.rarityId;
    if (it.isGem || r == QStringLiteral("gem"))
        return QColor(0x1b, 0xa2, 0x9b);
    if (it.isCurrency || r == QStringLiteral("currency"))
        return QColor(0xaa, 0x9e, 0x82);
    if (it.isCard || r == QStringLiteral("card"))
        return QColor(0x0e, 0xba, 0xff);
    if (r == QStringLiteral("unique"))
        return QColor(0xaf, 0x60, 0x25);
    if (r == QStringLiteral("rare"))
        return QColor(0xff, 0xff, 0x77);
    if (r == QStringLiteral("magic"))
        return QColor(0x88, 0x88, 0xff);
    return QColor(0xc8, 0xc8, 0xc8); // 일반
}
// 표 칸 아이콘을 글자 오른쪽에 ("1 [카오스]")
class IconRightDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

protected:
    void initStyleOption(QStyleOptionViewItem* o, const QModelIndex& idx) const override
    {
        QStyledItemDelegate::initStyleOption(o, idx);
        o->decorationPosition = QStyleOptionViewItem::Right;
    }
};
} // namespace

void MainPopup::applyRarityColor(const ParsedItem& it)
{
    // 밝은 테마에서도 노랑/회색이 보이게 배경은 게임처럼 어둡게 고정. 체크 끈 쪽은 흐리게
    const QColor c = rarityColor(it);
    // 타락된 아이템은 테두리를 빨강으로 (희귀도는 이름 색으로 그대로 보임)
    const QColor border = it.corrupted ? QColor(0xe0, 0x66, 0x66).darker(130) : c.darker(220);
    m_header->setStyleSheet(QStringLiteral("QFrame#itemHeader { background:#151311; border:1px solid %1; border-radius:3px; }")
                                .arg(border.name()));
    m_name->setStyleSheet(QStringLiteral("QLabel{color:%1; background:transparent; padding:1px 5px;}").arg(c.name()));
    m_useName->setColor(c);
    m_useType->setColor(c);
}

MainPopup::MainPopup(const Keywords& kw, QWidget* parent) : QWidget(parent), m_kw(kw)
{
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    // 게임 포커스를 안 뺏는 비활성 창이라도 툴팁은 보여 줌 (Qt 기본은 활성 창에서만 툴팁)
    setAttribute(Qt::WA_AlwaysShowToolTips, true);
    setWindowTitle(QStringLiteral("Poe Trade Search"));
    m_baseFont = font();
    m_baseFontPt = m_baseFont.pointSizeF() > 0 ? m_baseFont.pointSizeF() : QFontInfo(m_baseFont).pointSizeF();
    if (m_baseFontPt <= 0)
        m_baseFontPt = 9.0;
    buildUi();
}

namespace {
// 영향 문양(게임 이름판) / 오브 아이콘(거래소 정적 id) / 글자 배지 색
struct InflIcon {
    const char* symbol;
    const char* id;
    const char* color;
};

InflIcon inflIconFor(const QString& flag)
{
    static const QHash<QString, InflIcon> map = {
        {QStringLiteral("shaper_item"), {"shaper", "shapers-exalted-orb", "#7fa8f0"}},
        {QStringLiteral("elder_item"), {"elder", "elders-exalted-orb", "#b98be6"}},
        {QStringLiteral("crusader_item"), {"crusader", "crusaders-exalted-orb", "#e8d27a"}},
        {QStringLiteral("redeemer_item"), {"redeemer", "redeemers-exalted-orb", "#7fd3e6"}},
        {QStringLiteral("hunter_item"), {"hunter", "hunters-exalted-orb", "#8fd36b"}},
        {QStringLiteral("warlord_item"), {"warlord", "warlords-exalted-orb", "#ec7a62"}},
    };
    return map.value(flag, {"", "", "#cccccc"});
}
} // namespace

void MainPopup::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(14, 10, 14, 12);
    root->setSpacing(6);

    // ---- 상단: 희귀도 / 프리셋 / 범위 / 서버 / 설정
    auto* top = new QHBoxLayout;
    m_rarity = new QComboBox(this);
    const QList<QPair<QString, QString>> rar = {{QStringLiteral("모두"), QString()},
                                                {QStringLiteral("일반"), QStringLiteral("normal")},
                                                {QStringLiteral("마법"), QStringLiteral("magic")},
                                                {QStringLiteral("희귀"), QStringLiteral("rare")},
                                                {QStringLiteral("고유"), QStringLiteral("unique")},
                                                {QStringLiteral("고유 (반짝이 버전)"), QStringLiteral("uniquefoil")},
                                                {QStringLiteral("고유 제외"), QStringLiteral("nonunique")}};
    for (const auto& r : rar)
        m_rarity->addItem(r.first, r.second);
    m_rarity->setToolTip(QStringLiteral("검색할 희귀도"));

    m_preset = new QComboBox(this);
    m_preset->addItem(QStringLiteral("프리셋: 기본"), static_cast<int>(Preset::Default));
    m_preset->addItem(QStringLiteral("프리셋: 정확"), static_cast<int>(Preset::Exact));
    m_preset->addItem(QStringLiteral("프리셋: 베이스"), static_cast<int>(Preset::Base));
    m_preset->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_preset->setToolTip(QStringLiteral("기본: pseudo 우선 / 자동 체크\n"
                                        "정확: 원래 옵션, T1~T2 만 체크 (등급 모르면 일반 옵션 전부), 값 일치\n"
                                        "베이스: 옵션을 모두 끄고 아이템 레벨·영향 위주로 검색"));
    m_range = new QComboBox(this); // 옵션 머리줄 "최소" 바로 왼쪽 (옵션 최소값을 정하는 콤보)
    m_range->setToolTip(kRangeTip);
    m_range->setSizeAdjustPolicy(QComboBox::AdjustToContents);

    m_league = new QComboBox(this);
    m_league->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_league->setToolTip(QStringLiteral("검색할 리그. 바꾸면 설정에도 저장합니다."));
    connect(m_league, &QComboBox::activated, this, [this](int) {
        const QString next = m_league->currentText().trimmed();
        if (m_hasItem && !next.isEmpty() && next != m_leagueText)
            emit leagueRequested(m_parsed.game, next);
    });

    // 설정: 톱니바퀴 아이콘 (흰색, OS 기본 아이콘 색에 안 끌려감)
    m_settings = new QPushButton(icons::gear(kButtonIconColor), QString(), this);
    m_settings->setToolTip(QStringLiteral("설정"));
    m_settings->setAccessibleName(QStringLiteral("설정"));
    m_settings->setCursor(Qt::PointingHandCursor);
    top->addWidget(m_preset);
    top->addStretch(1); // 빈 곳을 끌어서 창 이동
    top->addWidget(m_league); // 리그는 설정 옆 (서버는 설정 > 기본 > 검색 서버)
    {
        const int h = m_league->sizeHint().height();
        m_settings->setFixedSize(h + 4, h);
        m_settings->setIconSize(QSize(16, 16));
    }
    top->addWidget(m_settings);
    root->addLayout(top);

    // 이름/베이스: 게임 아이템 헤더처럼 어두운 띠 + 레어도 색. 체크 = 검색에 넣음
    m_header = new QFrame(this);
    m_header->setObjectName(QStringLiteral("itemHeader"));
    // 게임 아이템 헤더처럼 [영향]  [아이콘][이름 / 베이스 두 줄]  [영향] (항상 팝업 전체 폭으로 좌우 대칭)
    auto* hh = new QHBoxLayout(m_header);
    hh->setContentsMargins(6, 4, 6, 4);
    hh->setSpacing(4);
    m_badgeBoxL = new QWidget(m_header);
    m_badgeBoxR = new QWidget(m_header);
    for (QWidget* b : {m_badgeBoxL, m_badgeBoxR}) {
        auto* bl = new QHBoxLayout(b);
        bl->setContentsMargins(0, 0, 0, 0);
        bl->setSpacing(2);
        bl->setAlignment(Qt::AlignCenter);
        b->setVisible(false);
    }
    m_icon = new QLabel(m_header);
    m_icon->setObjectName(QStringLiteral("itemIcon"));
    m_icon->setFixedSize(42, 42);
    m_icon->setAlignment(Qt::AlignCenter);
    m_icon->setVisible(false);
    auto* hl = new QVBoxLayout;
    hl->setSpacing(1);
    m_useName = new ToggleLabel(m_header);
    m_useName->setToolTip(QStringLiteral("고유 이름으로 검색 (누르면 켜고 끕니다)"));
    m_name = new QLabel(m_header); // 희귀 이름 (검색엔 못 씀)
    m_useType = new ToggleLabel(m_header);
    m_useType->setToolTip(QStringLiteral("베이스로 검색. 끄면 아이템 유형(한손 검 등)으로 검색합니다 (누르면 켜고 끕니다)"));
    QFont nf = m_name->font();
    nf.setBold(true);
    nf.setPointSizeF(nf.pointSizeF() + 2);
    for (QWidget* w : std::initializer_list<QWidget*>{m_useName, m_name, m_useType})
        w->setFont(nf);
    for (QWidget* w : std::initializer_list<QWidget*>{m_useName, m_name, m_useType})
        hl->addWidget(w, 0, Qt::AlignHCenter);
    auto* center = new QHBoxLayout;
    center->setSpacing(8);
    center->addStretch(1);
    center->addWidget(m_icon, 0, Qt::AlignVCenter);
    center->addLayout(hl);
    center->addStretch(1);
    hh->addWidget(m_badgeBoxL, 0, Qt::AlignVCenter);
    hh->addLayout(center, 1);
    hh->addWidget(m_badgeBoxR, 0, Qt::AlignVCenter);
    root->addWidget(m_header);


    // ---- 본문 (옵션 / 교환 / 기타 필터)
    auto* page1 = new QWidget(this);
    page1->setObjectName(QStringLiteral("itemFilters"));
    m_itemFilters = page1;
    auto* p1 = new QVBoxLayout(page1);
    p1->setContentsMargins(0, 2, 0, 2);
    p1->setSpacing(3);

    auto* scroll = new FilterScrollArea(page1);
    m_scroll = scroll;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_rowsBox = new QWidget(scroll);
    m_rowsLayout = new QVBoxLayout(m_rowsBox);
    m_rowsLayout->setContentsMargins(0, 0, 6, 0); // 오른쪽 여유 (스크롤바/테두리에 안 잘리게)
    m_rowsLayout->setSpacing(2);
    m_detail = new QLabel(m_rowsBox);
    m_detail->setWordWrap(true);
    m_detail->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_rowsLayout->addWidget(m_detail);
    m_rowsLayout->addStretch(1);
    scroll->setWidget(m_rowsBox);
    scroll->viewport()->installEventFilter(this);
    // 떠 있는 동안 옵션 줄 높이가 바뀌면(글꼴 폴백, 늦은 polish 등) 다시 맞춤 -> 넘침 보정이 다시 돎
    m_rowsBox->installEventFilter(this);
    p1->addWidget(scroll, 1);

    QFrame* miscSep = hline(page1);
    miscSep->setObjectName(QStringLiteral("miscSep"));
    p1->addWidget(miscSep);

    // ---- 아이템 속성 줄 (옵션 목록 위 2열 그리드)
    //  레어도 / 아이템 레벨(젬 레벨, 지도 등급) / 퀄리티 / 홈 / 링크 / 방어도·DPS·지도 속성
    m_propRows = new QWidget(m_rowsBox);
    {
        // 2열 (A 배치): 보이는 줄만 relayoutPropRows 가 의미 짝대로 채움
        m_propGrid = new QGridLayout(m_propRows);
        m_propGrid->setContentsMargins(0, 0, 0, 0);
        m_propGrid->setColumnStretch(0, 1);
        m_propGrid->setColumnStretch(1, 1);
        m_propGrid->setHorizontalSpacing(14);
        m_propGrid->setVerticalSpacing(2);
        auto addRow = [&]() {
            auto* r = new PropRow(m_propRows);
            m_propGrid->addWidget(r, m_propGrid->rowCount(), 0);
            return r;
        };
        m_rarityRow = addRow(); // 켜면 콤보의 레어도로, 끄면 레어도 조건 없이
        m_rarityRow->setExtra(m_rarity);
        m_lvRow = addRow();
        m_qRow = addRow();
        m_sockRow = addRow();
        m_linkRow = addRow();
        m_lvMin = m_lvRow->minEdit();
        m_lvMax = m_lvRow->maxEdit();
        m_qMin = m_qRow->minEdit();
        m_qMax = m_qRow->maxEdit();
        m_sMin = m_sockRow->minEdit();
        m_sMax = m_sockRow->maxEdit();
        m_lMin = m_linkRow->minEdit();
        m_lMax = m_linkRow->maxEdit();
        const QList<QPair<QString, QString>> keys = {
            {QStringLiteral("ilvl"), QStringLiteral("아이템 레벨")},
            // 2열 짝: 아이템 수량 | 아이템 희귀도, 몬스터 무리 규모 | 아틀라스 획득물
            {QStringLiteral("map_iiq"), QStringLiteral("아이템 수량")}, {QStringLiteral("map_iir"), QStringLiteral("아이템 희귀도")},
            {QStringLiteral("map_packsize"), QStringLiteral("몬스터 무리 규모")}, {QStringLiteral("map_bonus"), QStringLiteral("아틀라스 획득물")},
            {QStringLiteral("ar"), QStringLiteral("방어도")},       {QStringLiteral("ev"), QStringLiteral("회피")},
            {QStringLiteral("es"), QStringLiteral("에너지 보호막")}, {QStringLiteral("ward"), QStringLiteral("수호")},
            {QStringLiteral("block"), QStringLiteral("막기 확률")},   {QStringLiteral("spirit"), QStringLiteral("정신력")},
            {QStringLiteral("dps"), QStringLiteral("DPS")},          {QStringLiteral("pdps"), QStringLiteral("물리 DPS")},
            {QStringLiteral("edps"), QStringLiteral("원소 DPS")}};
        for (const auto& k : keys) {
            PropWidgets pw;
            pw.key = k.first;
            pw.label = k.second;
            pw.row = addRow();
            m_props.push_back(pw);
        }
        m_emptyPrefixRow = addRow();
        m_emptySuffixRow = addRow();
        for (PropRow* r : {m_emptyPrefixRow, m_emptySuffixRow}) {
            r->setEditsVisible(true, false);
            r->minEdit()->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[1-9][0-9]*")), r));
        }
        // 아이템 상태 조건: [거래소 필터 이름][콤보 모두/예/아니요]. 이름이 곧 상태라 값 칸은 비워 둠
        constexpr int kStateComboWidth = 2 * kFilterValueWidth + kFilterColumnSpacing; // 최소+최대 칸과 끝 맞춤
        auto yesNoCombo = [this](const QString& tip) {
            auto* c = new QComboBox(m_propRows);
            c->addItem(QStringLiteral("모두"), 0); // 거래소 사이트 표기
            c->addItem(QStringLiteral("예"), 1);
            c->addItem(QStringLiteral("아니요"), 2);
            c->setToolTip(tip);
            return c;
        };
        // 복제된 (복제된 아이템만 보임, 기본 예)
        m_mirror = yesNoCombo(QStringLiteral("예 = 복제된 매물만 / 아니요 = 복제 안 된 매물만"));
        m_mirrorRow = addRow();
        m_mirrorRow->setExtra(m_mirror, kStateComboWidth);
        // 분열된 아이템 (분열 안 된 비고유 장비·주얼만 보임, 기본 아니요: 분열된 제작 베이스는 비쌈)
        m_fracture = yesNoCombo(QStringLiteral("아니요 = 분열된 매물(분열 옵션이 있는 제작 베이스) 제외"));
        m_notFracRow = addRow();
        m_notFracRow->setExtra(m_fracture, kStateComboWidth);
        // 식별됨 (미감정 아이템만 보임. 고유는 기본 아니요 = 미확인 매물끼리)
        m_identified = yesNoCombo(QStringLiteral("아니요 = 미확인(감정 안 된) 매물만"));
        m_unidRow = addRow();
        m_unidRow->setExtra(m_identified, kStateComboWidth);
        m_corrupt = new QComboBox(m_propRows);
        // data = 타락 + 두 번 타락*10 (각각 0 무관 / 1 예 / 2 아니요), kModifiableCorrupt = 수정 가능
        m_corrupt->addItem(QStringLiteral("모두"), 0); // 거래소 사이트 표기
        m_corrupt->addItem(QStringLiteral("예"), 1);
        m_corrupt->addItem(QStringLiteral("아니요"), 2);
        m_corrupt->addItem(QStringLiteral("한 번만"), 1 + 2 * 10);
        m_corrupt->addItem(QStringLiteral("두 번"), 1 + 1 * 10);
        m_corrupt->setItemData(3, QStringLiteral("두 번 타락 제외"), Qt::ToolTipRole);
        m_corrupt->setItemData(4, QStringLiteral("두 번 타락만"), Qt::ToolTipRole);
        m_corrupt->setToolTip(QStringLiteral("타락 조건. 수정 가능 = 타락·복제되지 않은 매물만 (제작 베이스 비교용)"));
        m_corruptRow = addRow();
        m_corruptRow->setExtra(m_corrupt, kStateComboWidth);
        m_mutated = yesNoCombo(QString()); // 이름은 게임별로 renderMisc 에서
        m_mutatedRow = addRow();
        m_mutatedRow->setExtra(m_mutated, kStateComboWidth);
        // 역병 / 역병 침식은 한 지도에 같이 붙지 않음 (둘 다 켜면 매물 0건) -> 콤보 하나
        m_blight = new QComboBox(m_propRows);
        m_blight->addItem(QStringLiteral("모두"), 0);
        m_blight->addItem(QStringLiteral("역병"), 1);
        m_blight->addItem(QStringLiteral("역병 침식"), 2);
        m_blightRow = addRow();
        m_blightRow->setExtra(m_blight, kStateComboWidth);
        // 분할됨: 분할된 아이템일 때만 보임 (분할 안 된 아이템은 칸 없이 분할 매물 제외)
        m_split = yesNoCombo(QStringLiteral("예 = 분할된 매물만 / 아니요 = 분할 안 된 매물만"));
        m_splitRow = addRow();
        m_splitRow->setExtra(m_split, kStateComboWidth);
        m_alt = new QComboBox(m_propRows);
        m_alt->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        m_alt->setMinimumContentsLength(18);
        m_altRow = addRow();
        m_altRow->setExtra(m_alt, 240);
        for (PropRow* r : {m_mirrorRow, m_notFracRow, m_unidRow, m_corruptRow, m_mutatedRow, m_blightRow, m_splitRow, m_altRow})
            r->setStatus(QString(), QColor(0xc8, 0xc8, 0xc8)); // 누를 수 없는 빈 값 칸 (열 맞춤용)
    }
    m_rowsLayout->insertWidget(0, m_propRows);
    // 속성 칸과 옵션 머리줄 사이 구분선: 위아래로 조금 띄움 (선이 속성 입력칸·머리줄에 붙어 보이지 않게)
    m_propSep = new QWidget(m_rowsBox);
    m_propSep->setObjectName(QStringLiteral("propSepBox"));
    {
        auto* sl = new QVBoxLayout(m_propSep);
        sl->setContentsMargins(0, 4, 0, 4);
        sl->setSpacing(0);
        QFrame* line = hline(m_propSep);
        line->setObjectName(QStringLiteral("propSep"));
        sl->addWidget(line);
    }
    m_rowsLayout->insertWidget(1, m_propSep);

    // 옵션 머리줄: 구분선 아래, 옵션 줄 바로 위 (옵션 줄과 같은 레이아웃이라 여백/폭이 똑같음)
    m_filterHeaderWidget = new QWidget(m_rowsBox);
    m_filterHeaderWidget->setObjectName(QStringLiteral("filterHeader"));
    m_filterHeader = new QHBoxLayout(m_filterHeaderWidget);
    m_filterHeader->setContentsMargins(0, 0, 0, 0);
    m_filterHeader->setSpacing(kFilterColumnSpacing);
    m_info = new QLabel(QStringLiteral("옵션"), m_filterHeaderWidget);
    m_minHeader = new QLabel(QStringLiteral("최소"), m_filterHeaderWidget);
    m_maxHeader = new QLabel(QStringLiteral("최대"), m_filterHeaderWidget);
    for (QLabel* l : {m_minHeader, m_maxHeader}) {
        l->setFixedWidth(kFilterValueWidth);
        l->setAlignment(Qt::AlignCenter);
    }
    m_all = new ToggleLabel(m_filterHeaderWidget);
    m_all->setText(QStringLiteral("전체"));
    m_all->setToolTip(QStringLiteral("일반 옵션 전체 선택/해제 (고정·제작 옵션 제외)"));
    m_filterHeader->addWidget(m_info);
    m_filterHeader->addWidget(m_all);
    m_filterHeader->addStretch(1);
    m_range->setParent(m_filterHeaderWidget);
    m_filterHeader->addWidget(m_range);
    m_filterHeader->addWidget(m_minHeader);
    m_filterHeader->addWidget(m_maxHeader);
    m_rowsLayout->insertWidget(2, m_filterHeaderWidget);



    root->addWidget(page1);

    m_priceTabs = new QTabBar(this);
    m_priceTabs->setObjectName(QStringLiteral("priceSources"));
    m_priceTabs->setAccessibleName(QStringLiteral("시세 출처"));
    m_priceTabs->setExpanding(false);
    m_priceTabs->addTab(QStringLiteral("화폐거래소 체결"));
    m_priceTabs->addTab(QStringLiteral("웹 매물"));
    m_priceTabs->hide();
    root->addWidget(m_priceTabs);
    connect(m_priceTabs, &QTabBar::currentChanged, this, [this]() {
        m_defaultSettlement = false;
        updatePriceView();
        if (showingSettlement() || !m_webLookupStarted || m_priceStale)
            emit priceCheckRequested();
    });

    auto* settlementPanel = new QFrame(this);
    settlementPanel->setFrameShape(QFrame::StyledPanel);
    m_settlementPanel = settlementPanel;
    auto* settlement = new QVBoxLayout(settlementPanel);
    settlement->setContentsMargins(10, 8, 10, 8);
    auto* quoteLine = new QHBoxLayout;
    m_settlementPrice = new QLabel(settlementPanel);
    m_settlementPrice->setObjectName(QStringLiteral("settlementPrice"));
    QFont quoteFont = m_settlementPrice->font();
    quoteFont.setBold(true);
    quoteFont.setPointSizeF(quoteFont.pointSizeF() + 2);
    m_settlementPrice->setFont(quoteFont);
    quoteLine->addWidget(m_settlementPrice, 1);
    auto* settlementRefresh = new QPushButton(icons::reload(kButtonIconColor), QString(), settlementPanel);
    settlementRefresh->setToolTip(QStringLiteral("최근 체결 집계를 확인합니다"));
    settlementRefresh->setAccessibleName(QStringLiteral("체결 집계 확인"));
    connect(settlementRefresh, &QPushButton::clicked, this, &MainPopup::priceCheckRequested);
    quoteLine->addWidget(settlementRefresh);
    settlement->addLayout(quoteLine);
    m_settlementDetails = new QLabel(settlementPanel);
    m_settlementDetails->setObjectName(QStringLiteral("settlementDetails"));
    m_settlementDetails->setWordWrap(true);
    settlement->addWidget(m_settlementDetails);
    m_settlementPanel->hide();
    root->addWidget(m_settlementPanel);
    m_settlementNotice = new QLabel(this);
    m_settlementNotice->setObjectName(QStringLiteral("settlementNotice"));
    m_settlementNotice->hide();
    root->addWidget(m_settlementNotice);

    // 웹 매물 목록
    m_prices = new QTableWidget(this);
    m_prices->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_prices->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_prices->verticalHeader()->setVisible(false);
    m_prices->verticalHeader()->setDefaultSectionSize(20);
    m_prices->horizontalHeader()->setStretchLastSection(false);
    m_prices->setShowGrid(false);
    m_prices->setAlternatingRowColors(true);
    m_prices->setWordWrap(false);
    m_prices->setMinimumHeight(170);
    m_prices->setIconSize(QSize(18, 18));
    m_prices->verticalHeader()->setDefaultSectionSize(22);
    m_prices->viewport()->installEventFilter(this);
    m_prices->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_prices, &QTableWidget::cellClicked, this, [this](int row, int col) {
        if (col == 0)
            copyRowPriceNote(row);
    });
    connect(m_prices, &QWidget::customContextMenuRequested, this, &MainPopup::showPriceContextMenu);
    auto* listingScrollBar = m_prices->verticalScrollBar();
    connect(listingScrollBar, &QScrollBar::valueChanged, this, [this, listingScrollBar](int value) {
        if (!showingSettlement() && m_priceMoreAvailable && value == listingScrollBar->maximum() &&
            value > listingScrollBar->minimum())
            emit moreListingsRequested();
    });
    {
        auto* d = new IconRightDelegate(m_prices);
        m_prices->setItemDelegateForColumn(0, d);
        m_prices->setItemDelegateForColumn(1, d);
    }
    m_priceCount = new QLabel(this);

    // 거래 조건 줄. 거래소 사이트 순서: 화폐 / 판매 방식 / 등록 기간
    m_webPriceControls = new QWidget(this);
    auto* pr = new QHBoxLayout(m_webPriceControls);
    pr->setContentsMargins(0, 0, 0, 0);
    m_currency = new QComboBox(this); // 게임별 목록은 setItem 에서 채움
    m_currency->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_currency->setToolTip(QStringLiteral("가격 화폐 (등가물 = 모든 화폐. 색채의 오브 같은 화폐로 올린 매물을 제외하려면 기준 화폐 또는 신성한 오브를 고르세요)"));
    pr->addWidget(m_currency);
    connect(m_currency, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() { refreshCurrencyCombo(); });
    m_status = new QComboBox(this);
    for (const auto& sc : ui::tradeStatusChoices())
        m_status->addItem(sc.first, sc.second);
    m_status->setToolTip(QStringLiteral("판매 방식"));
    pr->addWidget(m_status);
    m_indexed = new QComboBox(this);
    for (const TradeChoice& c : indexedChoices())
        m_indexed->addItem(c.text, c.id);
    m_indexed->setToolTip(QStringLiteral("등록 기간 (기본값은 설정 > 등록일 제한)"));
    pr->addWidget(m_indexed);
    pr->addStretch(1);
    m_collapse = new QCheckBox(QStringLiteral("계정별 묶기"), this);
    pr->addWidget(m_collapse);
    pr->addWidget(new QLabel(QStringLiteral("최소:"), this));
    m_priceMin = numEdit(this, 44);
    m_priceMin->setToolTip(QStringLiteral("최소 가격 (PoE1 카오스 / PoE2 엑잘티드 환산)"));
    pr->addWidget(m_priceMin);
    m_listCount = new QComboBox(this);
    for (int n : {10, 20, 40, 60, 80})
        m_listCount->addItem(QStringLiteral("%1개").arg(n), n);
    m_listCount->setToolTip(QStringLiteral("첫 조회 매물 수. 목록 끝에서 더 불러올 수 있습니다"));
    pr->addWidget(m_listCount);
    root->addWidget(m_webPriceControls);
    m_fallbackNotice = new QLabel(this);
    m_fallbackNotice->setObjectName(QStringLiteral("fallbackNotice"));
    m_fallbackNotice->setWordWrap(true);
    m_fallbackNotice->setStyleSheet(QStringLiteral(
        "QLabel#fallbackNotice{background:rgba(210,137,30,0.16); color:#f0c060; "
        "border:1px solid rgba(210,137,30,0.45); border-radius:3px; padding:3px 8px;}"));
    m_fallbackNotice->hide();
    root->addWidget(m_fallbackNotice);
    root->addWidget(m_prices, 1);

    // 미감정 고유 후보: 고를 때까지 매물 표 대신 보임
    m_pickBox = new QWidget(this);
    m_pickBox->setObjectName(QStringLiteral("uniquePick"));
    {
        auto* pv = new QVBoxLayout(m_pickBox);
        pv->setContentsMargins(0, 0, 0, 0);
        pv->setSpacing(4);
        auto* title = new QLabel(QStringLiteral("어떤 아이템을 검색할까요?"), m_pickBox);
        title->setObjectName(QStringLiteral("uniquePickTitle"));
        QFont tf = title->font();
        tf.setBold(true);
        title->setFont(tf);
        m_pickScroll = new QScrollArea(m_pickBox);
        m_pickScroll->setWidgetResizable(true);
        m_pickScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_pickGrid = new QWidget(m_pickScroll);
        m_pickLayout = new QGridLayout(m_pickGrid);
        m_pickLayout->setContentsMargins(4, 4, 4, 4);
        m_pickLayout->setSpacing(4);
        m_pickScroll->setWidget(m_pickGrid);
        pv->addWidget(title);
        pv->addWidget(m_pickScroll);
    }
    m_pickBox->setVisible(false);
    root->addWidget(m_pickBox);

    // 시세 줄
    m_price = new PriceSummaryLabel(this); // 누르면 시세 조회 또는 가격 노트 복사
    m_price->setCursor(Qt::PointingHandCursor);
    m_price->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_price->setContentsMargins(4, 2, 4, 2);
    m_price->setMinimumHeight(26);
    m_price->setToolTip(QStringLiteral("누르면 시세를 다시 조회합니다"));
    m_price->installEventFilter(this);
    m_price->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_price, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        const QString note = m_priceStale ? QString() : PriceSummary::priceNote(m_estimateAmount, m_estimateCurrency);
        if (note.isEmpty() && !m_priceStale)
            return;
        QMenu menu(this);
        QAction* copyAct = note.isEmpty() ? nullptr : menu.addAction(QStringLiteral("가격 노트 복사 (%1)").arg(note));
        QAction* refreshAct = menu.addAction(QStringLiteral("시세 다시 조회"));
        QAction* picked = menu.exec(m_price->mapToGlobal(pos));
        if (copyAct && picked == copyAct)
            emit copyPriceNoteRequested(note);
        else if (picked == refreshAct)
            emit priceCheckRequested();
    });
    m_copyFeedbackTimer.setSingleShot(true);
    connect(&m_copyFeedbackTimer, &QTimer::timeout, this, [this]() { setPriceText(m_priceText, m_priceColor); });
    m_idleText = QStringLiteral("시세를 검색하려면 클릭하세요");
    setPriceText(m_idleText);
    m_refresh = new QPushButton(icons::reload(kButtonIconColor), QString(), this); // Windows 기본 아이콘은 파랑이라 흰색으로
    m_refresh->setToolTip(QStringLiteral("새로고침: 지금 조건으로 시세를 다시 조회합니다"));
    m_refresh->setCursor(Qt::PointingHandCursor);
    connect(m_refresh, &QPushButton::clicked, this, &MainPopup::priceCheckRequested);
    m_rateLimit = new QLabel(this);
    m_rateLimit->setObjectName(QStringLiteral("rateLimitLabel"));
    m_rateLimit->setVisible(false);
    {
        m_webPriceFooter = new QWidget(this);
        auto* pl = new QHBoxLayout(m_webPriceFooter);
        pl->setContentsMargins(0, 0, 0, 0);
        pl->addWidget(m_priceCount);
        pl->addWidget(m_rateLimit);
        pl->addWidget(m_price, 1);
        // 거래소 버튼도 이 줄에 둠 (닫기 버튼 줄은 뺌: Esc 나 게임 화면 클릭으로 닫힘, 팝업 높이 절약)
        m_search = new QPushButton(QStringLiteral("거래소에서 찾기"), this);
        m_search->setToolTip(QStringLiteral("지금 조건으로 거래소 웹 페이지를 엽니다. 팝업은 Esc 로 닫습니다"));
        m_search->setCursor(Qt::PointingHandCursor);
        // 용병 소환장만: 영문 문구로 복사 (영문 시세 사이트에 붙여 넣기용)
        m_copyEnglish = new QPushButton(QStringLiteral("영문 복사"), this);
        m_copyEnglish->setToolTip(QStringLiteral("소환장 내용을 영문 게임 문구로 바꿔 클립보드에 복사합니다"));
        m_copyEnglish->setCursor(Qt::PointingHandCursor);
        m_copyEnglish->hide();
        connect(m_copyEnglish, &QPushButton::clicked, this, &MainPopup::copyWarrantEnglish);
        // 미감정 고유만: 다른 후보로 다시 고르기
        m_repick = new QPushButton(QStringLiteral("다시 고르기"), this);
        m_repick->setToolTip(QStringLiteral("미감정 고유 후보를 다시 고릅니다"));
        m_repick->setCursor(Qt::PointingHandCursor);
        m_repick->hide();
        connect(m_repick, &QPushButton::clicked, this, &MainPopup::repickUnique);
        pl->addWidget(m_refresh);
        pl->addWidget(m_repick);
        pl->addWidget(m_copyEnglish);
        pl->addWidget(m_search);
        root->addWidget(m_webPriceFooter);
    }

    setMinimumWidth(660);

    // ---- 연결
    connect(m_search, &QPushButton::clicked, this, &MainPopup::openTradeRequested);
    connect(m_settings, &QPushButton::clicked, this, &MainPopup::settingsRequested);
    connect(m_all, &ToggleLabel::toggled, this, [this](bool on) {
        for (FilterRow* r : m_rows) {
            if (r->canSelectAll()) {
                const QSignalBlocker block(r);
                r->setChecked(on);
            }
        }
        markStale();
    });
    auto stale = [this]() { markStale(); };
    connect(m_priceMin, &QLineEdit::textEdited, this, stale);
    for (QComboBox* c : {m_rarity, m_corrupt, m_mutated, m_blight, m_split, m_mirror, m_fracture, m_identified, m_alt,
                         m_status, m_currency, m_indexed, m_listCount})
        connect(c, qOverload<int>(&QComboBox::currentIndexChanged), this, stale);
    connect(m_collapse, &QCheckBox::toggled, this, stale);
    // 수정 가능은 타락 아님 + 복제 아님이라 고르면 복제 줄 잠금, 상태 글자로 뜻을 보여 줌
    connect(m_corrupt, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() { updateCorruptStatus(); });
    for (PropRow* r : {m_rarityRow, m_lvRow, m_qRow, m_sockRow, m_linkRow,
                       m_emptyPrefixRow, m_emptySuffixRow})
        connect(r, &PropRow::changed, this, stale);
    // 레어도 콤보를 고르면 레어도 줄도 켬 ("모두"면 끔)
    connect(m_rarity, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this]() { m_rarityRow->setChecked(!m_rarity->currentData().toString().isEmpty()); });
    for (ToggleLabel* t : {m_useName, m_useType})
        connect(t, &ToggleLabel::toggled, this, stale);
    // 등록일 자동: 판매 방식을 바꾸면 따라감 (등록일을 직접 고르면 그때부터 고정)
    connect(m_status, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() {
        if (!m_indexedAuto)
            return;
        QSignalBlocker b(m_indexed);
        const int i = m_indexed->findData(QueryBuilder::indexedDefault(-1, tradeStatus()));
        m_indexed->setCurrentIndex(i < 0 ? 0 : i);
    });
    connect(m_indexed, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() { m_indexedAuto = false; });
    for (const PropWidgets& pw : m_props)
        connect(pw.row, &PropRow::changed, this, stale);
    connect(m_preset, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() {
        applyPresetAndRender();
        markStale();
    });
    connect(m_range, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() {
        applyRangeAndRender();
        markStale();
    });
    for (QWidget* w : findChildren<QWidget*>()) {
        if (qobject_cast<QLineEdit*>(w) || qobject_cast<QComboBox*>(w))
            installActivator(w);
    }
}

void MainPopup::installActivator(QWidget* w)
{
    w->installEventFilter(this);
    if (auto* edit = qobject_cast<QLineEdit*>(w))
        connect(edit, &QLineEdit::returnPressed, this, &MainPopup::priceCheckRequested);
}

bool MainPopup::eventFilter(QObject* o, QEvent* e)
{
    if (o == m_rowsBox && e->type() == QEvent::LayoutRequest && isVisible())
        scheduleRefit();
    if (e->type() == QEvent::Wheel && m_priceMoreAvailable && o == m_prices->viewport()) {
        const auto* wheel = static_cast<const QWheelEvent*>(e);
        const auto* bar = m_prices->verticalScrollBar();
        if ((wheel->angleDelta().y() < 0 || wheel->pixelDelta().y() < 0) && bar->value() == bar->maximum())
            emit moreListingsRequested();
    }
    if (e->type() == QEvent::MouseButtonPress) {
        if (o == m_price && static_cast<QMouseEvent*>(e)->button() == Qt::LeftButton) {
            const QString note = m_priceStale ? QString() : PriceSummary::priceNote(m_estimateAmount, m_estimateCurrency);
            if (!note.isEmpty())
                emit copyPriceNoteRequested(note);
            else
                emit priceCheckRequested();
            return true;
        }
        if ((qobject_cast<QLineEdit*>(o) || qobject_cast<QComboBox*>(o)) && !isActiveWindow()) {
            // 포커스 안 뺏고 떠 있다가 입력칸/콤보를 누르면 그때 활성화 (원본 WS_EX_NOACTIVATE 토글).
            // 콤보 펼침이 게임에서 포커스를 뺏은 뒤 닫힐 때 포커스 공백으로 ESC가 안 먹는 것도 방지
            platform::activateWindow(this);
        }
    }
    return QWidget::eventFilter(o, e);
}

void MainPopup::clearRows()
{
    for (FilterRow* r : m_rows) {
        m_rowsLayout->removeWidget(r);
        r->deleteLater();
    }
    m_rows.clear();
    for (QWidget* sep : m_rowSeps) {
        m_rowsLayout->removeWidget(sep);
        sep->deleteLater();
    }
    m_rowSeps.clear();
}

void MainPopup::markStale()
{
    setDirectTradeSearch({});
    m_priceMoreAvailable = false;
    emit priceFiltersChanged();
    if (m_uniquePending)
        return;
    // 조건을 바꿨으면 지금 시세는 옛 조건 결과라 색으로 표시하고 클릭 시 재조회
    if (m_priceText != m_idleText && !m_priceText.endsWith(QStringLiteral("..."))) {
        m_priceStale = true;
        setPriceText(m_priceText, QStringLiteral("#e75480"));
        m_price->setToolTip(QStringLiteral("조건이 변경되었습니다. 클릭하면 시세를 다시 조회합니다."));
    }
}

void MainPopup::setLeagueTitle(const QString& league)
{
    m_leagueText = league.trimmed();
    setWindowTitle(m_leagueText.isEmpty() ? QStringLiteral("Poe Trade Search")
                                          : QStringLiteral("Poe Trade Search - %1").arg(m_leagueText));
    fillLeagueCombo();
}

void MainPopup::fillLeagueCombo()
{
    if (!m_league)
        return;
    QSignalBlocker b(m_league);
    m_league->clear();
    if (m_gdb) {
        const auto& english = (*m_gdb)[Lang::En].leagues();
        for (const auto& l : english.isEmpty() ? (*m_gdb)[Lang::Ko].leagues() : english)
            m_league->addItem(l.id);
    }
    if (!m_leagueText.isEmpty() && m_league->findText(m_leagueText) < 0)
        m_league->addItem(m_leagueText);
    m_league->setCurrentIndex(qMax(0, m_league->findText(m_leagueText)));
    m_league->setVisible(m_league->count() > 0);
}

int MainPopup::rangePct() const
{
    return m_range->currentData().toInt();
}

void MainPopup::showItem(const ParsedItem& parsed, const GameDb* gdb, const Config& cfg, Lang server)
{
    m_cfg = cfg;
    applyAppearance(cfg);
    showItemImpl(parsed, gdb, server);
}

void MainPopup::applyAppearance(const Config& cfg)
{
    setWindowOpacity(qBound(50, cfg.popupOpacity, 100) / 100.0);
    const int scale = qBound(80, cfg.popupFontScale, 150);
    if (scale == m_fontScale)
        return;
    m_fontScale = scale;
    QFont base = m_baseFont;
    base.setPointSizeF(m_baseFontPt * scale / 100.0);
    setFont(base);

    QFont headerFont = base;
    headerFont.setBold(true);
    headerFont.setPointSizeF(base.pointSizeF() + 2.0 * scale / 100.0);
    for (QWidget* w : std::initializer_list<QWidget*>{m_useName, m_name, m_useType, m_settlementPrice})
        w->setFont(headerFont);

    const int lineH = QFontMetrics(base).height();
    m_prices->verticalHeader()->setDefaultSectionSize(qMax(22, lineH + 8));
    m_price->setMinimumHeight(qMax(26, lineH + 10));
    const int sh = m_league->sizeHint().height();
    m_settings->setFixedSize(sh + 4, sh);
    setMinimumWidth(qBound(580, qRound(660.0 * scale / 100.0), 960));

    if (m_hasItem) {
        relayoutPropRows();
        fitRowsArea();
        setPriceText(m_priceText, m_priceColor);
        renderSettlementPrice();
        if (m_prices->rowCount() > 0)
            fitPriceColumns();
        if (isVisible())
            scheduleRefit();
    }
}

bool MainPopup::syncConfig(const Config& cfg, Lang server)
{
    bool changed = m_cfg.exchangeSearch != cfg.exchangeSearch || m_cfg.fallbackDirectTrade != cfg.fallbackDirectTrade;
    m_cfg = cfg;
    m_cfgRange = cfg.searchStatRange;
    applyAppearance(cfg);
    if (!m_hasItem)
        return false;
    if (m_serverLang != server) {
        m_serverLang = server;
        changed = true;
    }
    if (tradeStatus() != cfg.tradeStatus) {
        QSignalBlocker b(m_status);
        const int si = m_status->findData(cfg.tradeStatus);
        if (si >= 0) {
            m_status->setCurrentIndex(si);
            changed = true;
        }
        if (m_indexedAuto) {
            QSignalBlocker bi(m_indexed);
            const int ii = m_indexed->findData(QueryBuilder::indexedDefault(cfg.searchBeforeDay, cfg.tradeStatus));
            m_indexed->setCurrentIndex(ii < 0 ? 0 : ii);
        }
    }
    const QString cur = cfg.priceCurrencyFor(m_parsed.game);
    if (priceCurrency() != cur) {
        QSignalBlocker b(m_currency);
        int ci = m_currency->findData(cur);
        if (ci < 0) {
            m_currency->addItem(cur, cur);
            m_currency->setItemData(m_currency->count() - 1, cur, Qt::ToolTipRole);
            ci = m_currency->count() - 1;
        }
        m_currency->setCurrentIndex(ci);
        refreshCurrencyCombo();
        changed = true;
    }
    return changed;
}

void MainPopup::showItemImpl(const ParsedItem& parsed, const GameDb* gdb, Lang server)
{
    const Config& cfg = m_cfg;
    m_parsed = parsed;
    m_gdb = gdb;
    m_hasItem = true;
    m_cfgRange = cfg.searchStatRange;
    // 미감정 고유: 후보가 하나면 바로 그 이름으로, 여럿이면 고를 때까지 조회 안 함, 못 찾으면 베이스로
    m_uniqueCands = gdb ? unidentifiedUniqueCandidates(m_parsed, *gdb) : QVector<UniqueCandidate>{};
    if (m_uniqueCands.size() == 1)
        m_parsed.name = m_uniqueCands.first().name;
    m_uniquePending = m_uniqueCands.size() > 1;
    const ParsedItem& it = m_parsed;

    renderNameHeader();
    // 영향/엘드리치/분열/결합 배지 (게임 헤더 양쪽 아이콘 자리). 아이콘은 Application 이 받아서 붙임
    {
        const bool poe1 = it.game == Game::Poe1;
        m_badges.clear();
        if (poe1) {
            for (int i : it.influences) {
                if (i >= 0 && i < m_kw.influences().size()) {
                    const auto& inf = m_kw.influences()[i];
                    const InflIcon ic = inflIconFor(inf.flag);
                    const QString name = inf.name.first(Lang::Ko);
                    m_badges.push_back({QString::fromLatin1(ic.symbol), QString::fromLatin1(ic.id), name,
                                        QString::fromLatin1(ic.color), name + QStringLiteral(" 영향 아이템"),
                                        BadgeKind::Influence, i});
                }
            }
        }
        if (it.searing && poe1)
            m_badges.push_back({QStringLiteral("searing"), QStringLiteral("exceptional-eldritch-ember"), QStringLiteral("총주교"),
                                QStringLiteral("#ff8a3d"), QStringLiteral("작열의 총주교 아이템"), BadgeKind::Searing, -1});
        if (it.tangled && poe1)
            m_badges.push_back({QStringLiteral("tangled"), QStringLiteral("exceptional-eldritch-ichor"), QStringLiteral("포식자"),
                                QStringLiteral("#5fd0b8"), QStringLiteral("세계 포식자 아이템"), BadgeKind::Tangled, -1});
        if (it.fractured) // 분열된 아이템 (PoE1/PoE2 둘 다)
            m_badges.push_back({QStringLiteral("fractured"), QStringLiteral("fracturing-orb"), QStringLiteral("분열"),
                                QStringLiteral("#a29162"), QStringLiteral("분열된 아이템"), BadgeKind::Fractured, -1});
        if (it.synthesised && poe1)
            m_badges.push_back({QStringLiteral("synthesised"), QStringLiteral("synthesising-fragment"), QStringLiteral("결합"),
                                QStringLiteral("#5cc8ff"), QStringLiteral("결합된 아이템"), BadgeKind::Synthesised, -1});
        // 켜짐 여부는 renderMisc 가 검색 기본값(st)으로 정함. 그 전엔 꺼짐(모두)
        m_searingChecked = false;
        m_tangledChecked = false;
        m_fracturedChecked = false;
        m_synthesisedChecked = false;
        rebuildBadgeButtons();
    }
    m_icon->clear();
    m_icon->setVisible(false);

    {
        QSignalBlocker b(m_rarity);
        const int ri = m_rarity->findData(it.rarityFilter);
        m_rarity->setCurrentIndex(ri < 0 ? 0 : ri);
    }
    m_serverLang = server;
    {
        QSignalBlocker b1(m_preset), b2(m_range);
        m_preset->setCurrentIndex(0);
        m_range->clear();
        const bool hasMods = !it.mods.isEmpty();
        if (it.isWarrant) {
            // 소환장: 보조 기술 등급 조건
            m_range->addItem(QStringLiteral("등급 정확히"), static_cast<int>(WarrantTier::Exact));
            m_range->addItem(QStringLiteral("등급 이상"), static_cast<int>(WarrantTier::AtLeast));
            m_range->addItem(QStringLiteral("등급 이상 +"), static_cast<int>(WarrantTier::Broad));
            m_range->setCurrentIndex(1);
            m_range->setToolTip(QStringLiteral("체크한 보조 기술 조건: 정확히는 같은 등급만, 이상은 같거나 높은 등급, "
                                               "이상 + 는 그중 2개까지 없어도 찾습니다. 보조 기술은 기본으로 꺼져 있으니 "
                                               "값어치 있는 것만 체크해서 좁히세요"));
            m_preset->setVisible(false);
            m_range->setVisible(true);
            m_range->setEnabled(true);
        } else {
            const int base = m_cfgRange > 0 ? m_cfgRange : 10;
            m_range->addItem(QStringLiteral("일치"), 0);
            m_range->addItem(QStringLiteral("-%1%").arg(base), base);
            m_range->addItem(QStringLiteral("-%1%").arg(base * 2), base * 2);
            m_range->setCurrentIndex(m_cfgRange > 0 ? 1 : 0);
            m_range->setToolTip(kRangeTip);
            m_preset->setVisible(hasMods);
            m_range->setVisible(hasMods);
            m_range->setEnabled(!exactValuesOnly(it));
        }
        m_copyEnglish->setVisible(it.isWarrant);
    }

    if (it.hasDps)
        m_info->setText(QStringLiteral("DPS: P.%1 + E.%2 = T.%3")
                            .arg(num(it.pdps), num(it.edps), num(it.pdps + it.edps + it.cdps)));
    else
        m_info->setText(it.mods.isEmpty() ? QString() : QStringLiteral("옵션")); // 옵션 없으면 머리줄도 숨김

    // 젬/화폐/카드 설명 문단은 안 보여 줌 (게임에서 보면 됨)
    m_detail->clear();
    m_detail->setVisible(false);

    // 시세 영역
    m_prices->clear();
    m_prices->setRowCount(0);
    m_lastRowKey.clear();
    m_prices->setColumnCount(0);
    m_priceCount->clear();
    m_priceMoreAvailable = false; // 이전 아이템의 "더 불러오기" 상태를 물려받지 않음
    {
        QSignalBlocker b1(m_listCount), b2(m_status), b3(m_collapse), b4(m_currency), b5(m_indexed);
        m_indexedAuto = cfg.searchBeforeDay < 0;
        const int ii = m_indexed->findData(QueryBuilder::indexedDefault(cfg.searchBeforeDay, cfg.tradeStatus));
        m_indexed->setCurrentIndex(ii < 0 ? 0 : ii);
        const int lc = m_listCount->findData(cfg.searchListCount);
        m_listCount->setCurrentIndex(lc < 0 ? 1 : lc);
        const int si = m_status->findData(cfg.tradeStatus);
        m_status->setCurrentIndex(si < 0 ? 0 : si);
        m_collapse->setChecked(cfg.collapseListings);
        m_currency->clear();
        for (const TradeChoice& pc : priceCurrencies(it.game)) {
            m_currency->addItem(pc.text, pc.id);
            m_currency->setItemData(m_currency->count() - 1, pc.text, Qt::ToolTipRole); // 원래 이름 (아이콘으로 줄여도)
        }
        const QString cur = cfg.priceCurrencyFor(it.game);
        int ci = m_currency->findData(cur);
        if (ci < 0) { // 설정 파일에 목록 밖 값을 직접 넣은 경우
            m_currency->addItem(cur, cur);
            ci = m_currency->count() - 1;
        }
        m_currency->setCurrentIndex(ci);
        refreshCurrencyCombo();
    }
    m_priceMin->setText(cfg.searchPriceMinimum > 0 ? QString::number(cfg.searchPriceMinimum) : QString());
    setSearchBusy(false);
    priceIdle(m_idleText);
    setLeagueTitle(cfg.leagueFor(it.game));

    applyPresetAndRender();
    buildUniquePick();
    resetPriceSource();
    updateUniquePickView();
    adjustSize();
}

// 이름 (고유: 이름 체크 + 베이스 체크 / 희귀: 이름 표시 + 베이스 체크 / 그 외: 베이스 체크)
void MainPopup::renderNameHeader()
{
    const ParsedItem& it = m_parsed;
    const bool unique = it.rarityId == QStringLiteral("unique") && !it.name.isEmpty();
    const bool rareName = !unique && it.rarityId == QStringLiteral("rare") && !it.rawName.isEmpty() && it.rawName != it.rawType;
    QString base = it.transfigured || it.isWarrant ? it.rawType : it.type;
    if (base.isEmpty())
        base = it.rawType;
    m_useName->setText(it.name);
    m_useName->setVisible(unique);
    m_name->setText(it.rawName);
    m_name->setVisible(rareName);
    m_useType->setText(base);
    m_useType->setVisible(!base.isEmpty());
    applyRarityColor(it);
}

void MainPopup::buildUniquePick()
{
    ++m_pickGen; // 늦게 도착한 앞 아이템 그림은 버림
    while (QLayoutItem* item = m_pickLayout->takeAt(0)) {
        if (QWidget* w = item->widget())
            w->deleteLater();
        delete item;
    }
    for (int c = 0; c < m_pickLayout->columnCount(); ++c)
        m_pickLayout->setColumnStretch(c, 0);
    for (int r = 0; r < m_pickLayout->rowCount(); ++r)
        m_pickLayout->setRowStretch(r, 0);
    m_pickIcons.clear();
    m_pickIconPaths.clear();
    m_pickContentHeight = 0;
    if (m_uniqueCands.size() < 2)
        return;

    // 같은 베이스라 그림 크기가 다 같음: 칸 28px, 긴 무기·갑옷은 2칸 높이(56px)로 줄임
    constexpr int kCell = 28;
    constexpr int kIconMax = 56;
    const QPoint cells = m_uniqueCands.first().cells;
    const int cw = cells.x() > 0 ? cells.x() : 2;
    const int ch = cells.y() > 0 ? cells.y() : 1;
    QSize box(cw * kCell, ch * kCell);
    if (box.height() > kIconMax || box.width() > kIconMax)
        box = box.scaled(QSize(kIconMax, kIconMax), Qt::KeepAspectRatio);
    const int cols = cw == 1 ? 4 : 3; // 반지·주얼처럼 좁은 그림은 한 줄에 더
    const QColor nameColor = rarityColor(m_parsed);
    const int tileH = qMax(box.height(), 2 * fontMetrics().lineSpacing()) + 10;

    for (int i = 0; i < m_uniqueCands.size(); ++i) {
        const UniqueCandidate& c = m_uniqueCands[i];
        auto* tile = new QPushButton(m_pickGrid);
        tile->setObjectName(QStringLiteral("uniquePickTile"));
        tile->setCursor(Qt::PointingHandCursor);
        tile->setToolTip(c.name);
        tile->setMinimumHeight(tileH);
        tile->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto* tl = new QHBoxLayout(tile);
        tl->setContentsMargins(6, 4, 6, 4);
        tl->setSpacing(8);
        auto* icon = new QLabel(tile);
        icon->setFixedSize(box);
        icon->setAlignment(Qt::AlignCenter);
        icon->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto* name = new QLabel(c.name, tile);
        name->setWordWrap(true);
        name->setAttribute(Qt::WA_TransparentForMouseEvents);
        name->setStyleSheet(QStringLiteral("QLabel{color:%1; background:transparent;}").arg(nameColor.name()));
        tl->addWidget(icon);
        tl->addWidget(name, 1);
        connect(tile, &QPushButton::clicked, this, [this, i]() { pickUnique(i); });
        m_pickLayout->addWidget(tile, i / cols, i % cols);
        m_pickIcons.push_back(icon);
        m_pickIconPaths.push_back(QString());
    }
    for (int c = 0; c < cols; ++c)
        m_pickLayout->setColumnStretch(c, 1);
    const int rows = (static_cast<int>(m_uniqueCands.size()) + cols - 1) / cols;
    m_pickLayout->setRowStretch(rows, 1); // 남는 공간은 아래로
    const QMargins m = m_pickLayout->contentsMargins();
    m_pickContentHeight = rows * tileH + (rows - 1) * m_pickLayout->verticalSpacing() + m.top() + m.bottom();
}

void MainPopup::updateUniquePickView()
{
    const bool pending = m_uniquePending;
    if (pending) {
        // 후보가 많아도 팝업이 화면을 넘지 않게: 넘치는 만큼만 스크롤
        const int cap = m_availHeight > 0 ? qBound(160, m_availHeight / 3, 300) : 260;
        const int frame = 2 * m_pickScroll->frameWidth();
        m_pickScroll->setFixedHeight(qMin(m_pickContentHeight + frame, cap));
        priceIdle(QStringLiteral("고유를 고르면 시세를 조회합니다"));
    }
    m_pickBox->setVisible(pending);
    m_repick->setVisible(!pending && m_uniqueCands.size() > 1);
    updatePriceView();
}

void MainPopup::updatePriceView()
{
    const bool settlement = showingSettlement();
    const bool restoringFilters = !settlement && m_itemFilters->isHidden();
    m_priceTabs->setVisible(m_hasSettlement && !m_uniquePending);
    m_settlementPanel->setVisible(settlement);
    m_settlementNotice->setVisible(m_hasSettlement && !settlement && !m_settlementNotice->text().isEmpty());
    m_itemFilters->setVisible(!settlement);
    m_webPriceControls->setVisible(!settlement);
    if (m_fallbackNotice)
        m_fallbackNotice->setVisible(m_fallbackActive && !settlement && !m_uniquePending);
    m_prices->setVisible(!settlement && !m_uniquePending);
    m_webPriceFooter->setVisible(!settlement);
    if (restoringFilters && m_hasItem)
        fitRowsArea();
    if (isVisible())
        scheduleRefit();
}

QStringList MainPopup::uniquePickIconUrls() const
{
    QStringList out;
    if (m_uniqueCands.size() < 2)
        return out;
    for (const UniqueCandidate& c : m_uniqueCands)
        out << c.icon;
    return out;
}

void MainPopup::setUniquePickIcon(int generation, int index, const QString& path)
{
    if (generation != m_pickGen || index < 0 || index >= m_pickIcons.size() || path.isEmpty())
        return;
    QPixmap px(path);
    if (px.isNull())
        return;
    QLabel* icon = m_pickIcons[index];
    icon->setPixmap(px.scaled(icon->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    m_pickIconPaths[index] = path;
}

void MainPopup::pickUnique(int index)
{
    if (!m_hasItem || index < 0 || index >= m_uniqueCands.size())
        return;
    const QString name = m_uniqueCands[index].name;
    m_parsed.name = name;
    m_item.name = name;
    m_uniquePending = false;
    renderNameHeader();
    {
        QSignalBlocker b(m_useName);
        m_useName->setChecked(true);
    }
    const QString path = index < m_pickIconPaths.size() ? m_pickIconPaths[index] : QString();
    if (!path.isEmpty())
        setIcon(path);
    updateUniquePickView();
    priceIdle(m_idleText);
    emit priceCheckRequested();
}

void MainPopup::repickUnique()
{
    if (!m_hasItem || m_uniqueCands.size() < 2)
        return;
    m_parsed.name.clear();
    m_item.name.clear();
    m_uniquePending = true;
    renderNameHeader();
    m_icon->clear();
    m_icon->setVisible(false);
    m_priceMoreAvailable = false;
    emit priceFiltersChanged(); // 진행 중 조회 취소
    updateUniquePickView();
}

void MainPopup::fitToAvailableHeight(int height)
{
    m_availHeight = height;
    fitRowsArea(); // 옵션 영역 최대 높이도 새 화면 높이 기준으로
    refitHeight();
    // Windows 에선 새로 넣은 옵션 줄이 다음 이벤트 때 보이므로 그 뒤에 한 번 더 맞춤 (안 하면 옵션 영역이 눌림)
    scheduleRefit();
}

void MainPopup::scheduleRefit()
{
    if (m_refitPending || m_availHeight <= 0)
        return;
    m_refitPending = true;
    QTimer::singleShot(0, this, [this]() {
        m_refitPending = false;
        refitHeight();
    });
}

void MainPopup::refitHeight()
{
    const int height = m_availHeight;
    if (height <= 0)
        return;
    m_prices->setMinimumHeight(qBound(64, height / 5, 170));
    setMaximumHeight(height);
    // 옵션 영역(page1) 크기 변경이 아직 대기 중인 레이아웃 이벤트로 남아 있으면 이전 아이템(젬 등) 크기로 계산됨
    // -> 대기 중인 레이아웃 요청을 먼저 처리하고 다시 계산 (안 하면 지도 등 옵션 많은 템에서 옵션 영역이 2줄로 눌림)
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    if (QLayout* l = layout()) {
        l->invalidate();
        l->activate();
    }
    // adjustSize()는 최상위 창을 화면의 2/3로 줄여 옵션이 잘릴 수 있음
    resize(width(), qMin(height, sizeHint().height()));
    // 옵션 영역 높이는 fitRowsArea 의 추정값이라 Windows 글꼴·화면 배율에 따라 몇 px 모자랄 수 있음
    // -> 배치가 끝난 뒤 실제로 넘친 만큼, 화면에 남은 높이 안에서 더 줌 (남은 높이가 없으면 스크롤 유지)
    if (m_scroll->isVisible()) {
        const int overflow = m_scroll->verticalScrollBar()->maximum();
        const int add = qMin(overflow, height - this->height());
        if (overflow > 0 && add > 0) {
            m_scroll->setMaximumHeight(m_scroll->maximumHeight() + add);
            // 바뀐 최대 높이(= 권장 높이)를 감싼 레이아웃 캐시에 바로 반영해야 실제로 늘어남
            m_scroll->updateGeometry();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
            if (QLayout* l = layout()) {
                l->invalidate();
                l->activate();
            }
            resize(width(), qMin(height, sizeHint().height()));
        }
    }
    // 떠 있는 창이 커져서 화면 아래로 나가면 위로 올림
    if (isVisible()) {
        if (QScreen* scr = screen()) {
            const QRect a = scr->availableGeometry();
            const QRect g = frameGeometry();
            if (g.bottom() > a.bottom())
                move(x(), qMax(a.top(), y() - (g.bottom() - a.bottom())));
        }
    }
}

void MainPopup::applyPresetAndRender()
{
    if (!m_hasItem)
        return;
    const Preset p = static_cast<Preset>(m_preset->currentData().toInt());
    ItemFilterState st;
    m_item = applyPreset(m_parsed, p, m_parsed.isWarrant ? 0 : rangePct(), &st);
    if (m_item.isWarrant)
        applyWarrantTier(m_item, static_cast<WarrantTier>(m_range->currentData().toInt()));
    // 정확 프리셋은 범위를 정확값으로 보여줌
    if (p == Preset::Exact) {
        QSignalBlocker b(m_range);
        m_range->setCurrentIndex(0);
    }
    renderRows();
    renderMisc(st);
    fitRowsArea();
}

// 범위만 바꿈: 옵션 체크/종류/합산과 기타 줄은 사용자가 고친 그대로 두고, 범위로 정해지는 최소/최대만 다시 계산
void MainPopup::applyRangeAndRender()
{
    if (!m_hasItem)
        return;
    m_item = collectItem();
    if (m_item.isWarrant) {
        applyWarrantTier(m_item, static_cast<WarrantTier>(m_range->currentData().toInt()));
    } else {
        const bool exact = static_cast<Preset>(m_preset->currentData().toInt()) == Preset::Exact;
        if (exact) {
            QSignalBlocker b(m_range);
            m_range->setCurrentIndex(0);
        }
        applyRange(m_item, rangePct());
    }
    renderRows();
    fitRowsArea();
}

void MainPopup::relayoutPropRows()
{
    // 위젯은 지우지 않고 칸에서만 빼서, 보이는 줄만 2열로 다시 채움 (숨은 줄이 칸을 차지해 짝이 어긋나지 않게)
    while (QLayoutItem* item = m_propGrid->takeAt(0))
        delete item;
    auto shown = [](PropRow* r) { return r && !r->isHidden(); };
    int row = 0, col = 0;
    auto place = [&](PropRow* r) {
        if (!shown(r))
            return;
        m_propGrid->addWidget(r, row, col);
        if (++col == 2) {
            col = 0;
            ++row;
        }
    };
    // 상태 칸(켜고 끄는 줄 + 콤보 줄). 0번 줄 희귀도 옆 빈 자리를 먼저 채우고 나머지는 숫자 줄 뒤에.
    // 복제 → 분할 → 분열 없음 → 미확인 → 삿된 → 역병 → 타락 순
    // 타락은 맨 뒤라 숫자 줄 수가 홀수면 남는 칸에 들어감
    PropRow* const stateRows[] = {m_mirrorRow, m_splitRow, m_notFracRow, m_unidRow, m_mutatedRow, m_blightRow, m_corruptRow};
    PropRow* rowZeroRight = nullptr;
    if (shown(m_rarityRow)) {
        m_propGrid->addWidget(m_rarityRow, 0, 0);
        for (PropRow* r : stateRows) {
            if (shown(r)) {
                rowZeroRight = r;
                break;
            }
        }
        if (rowZeroRight)
            m_propGrid->addWidget(rowZeroRight, 0, 1);
        row = 1; // 숫자 줄 짝은 1번 줄부터 깔끔하게 시작
    }
    for (PropRow* r : {m_lvRow, m_qRow, m_sockRow, m_linkRow})
        place(r);
    for (const PropWidgets& pw : m_props)
        place(pw.row);
    place(m_emptyPrefixRow);
    place(m_emptySuffixRow);
    for (PropRow* r : stateRows) {
        if (r != rowZeroRight)
            place(r);
    }
    // 강탈 가치 / 결전 보상: 문구가 길어서 두 칸을 합친 한 줄
    if (shown(m_altRow)) {
        if (col != 0) {
            col = 0;
            ++row;
        }
        m_propGrid->addWidget(m_altRow, row, 0, 1, 2);
    }

    // 모든 보이는 줄의 이름 칸 폭을 같게 -> 양쪽 열 모두 값이 같은 X 에서 시작
    const QList<PropRow*> rows = m_propRows->findChildren<PropRow*>();
    int maxLabel = 0;
    for (PropRow* r : rows) {
        if (shown(r))
            maxLabel = qMax(maxLabel, r->naturalLabelWidth());
    }
    const int uniformW = qBound(48, maxLabel + 8, 120); // 가장 긴 이름("함양된 바알 고유")도 안 잘리게
    for (PropRow* r : rows) {
        if (shown(r))
            r->setLabelWidth(uniformW);
    }
}

void MainPopup::fitRowsArea()
{
    relayoutPropRows();
    const bool hasProperties = m_propGrid->count() > 0;
    const bool hasOptions = !m_rows.isEmpty();
    const bool hasHeader = hasOptions || !m_info->text().isEmpty();
    m_propRows->setVisible(hasProperties);
    m_propSep->setVisible(hasProperties && hasHeader);
    if (!hasOptions)
        m_all->setVisible(false);
    m_minHeader->setVisible(hasOptions);
    m_maxHeader->setVisible(hasOptions);
    m_filterHeaderWidget->setVisible(hasHeader);

    // 스크롤바가 없을 때의 폭에서 줄바꿈과 행 사이 간격을 포함한 내용 높이를 구함
    const QMargins margins = layout()->contentsMargins();
    const int widthWithoutScrollbar = qMax(1, width() - margins.left() - margins.right());
    m_rowsLayout->invalidate();
    const int fitted = m_rowsLayout->hasHeightForWidth() ? m_rowsLayout->heightForWidth(widthWithoutScrollbar)
                                                          : m_rowsLayout->sizeHint().height();
    // 스크롤 영역은 내용을 최소 높이 아래로 못 줄임. 최소 높이가 더 크면 그만큼 잡아야 스크롤바가 안 생김
    const int contentHeight = qMax(fitted, m_rowsBox->minimumSizeHint().height());
    m_scroll->setVisible(contentHeight > 0);
    const int wanted = qMin(filterViewportCap(), contentHeight);
    m_scroll->setMinimumHeight(qMin(34, wanted));
    m_scroll->setMaximumHeight(wanted);
    // 떠 있을 때 옵션 줄이 바뀌면(프리셋/범위/히스토리 등) 창 높이도 다시 맞춤
    if (isVisible())
        scheduleRefit();
}

int MainPopup::filterViewportCap() const
{
    if (m_availHeight <= 0)
        return kDefaultFilterViewportCap;
    // 옵션 영역 말고 나머지(위 줄, 이름 띠, 기타 필터, 시세 줄, 최소 매물 목록, 여백) 높이를 빼고 남는 만큼
    auto itemHeight = [](QLayoutItem* item) {
        if (QWidget* w = item->widget()) {
            if (w->isHidden() && w->testAttribute(Qt::WA_WState_ExplicitShowHide))
                return -1;
            return w->sizeHint().height();
        }
        return item->isEmpty() ? -1 : item->sizeHint().height();
    };
    // 레이아웃 높이 합: fixedHeight 가 0 이상이면 그 값, 아니면 보이는 항목의 sizeHint
    auto sumLayout = [&itemHeight](QLayout* l, auto fixedHeight) {
        const QMargins m = l->contentsMargins();
        int total = m.top() + m.bottom();
        int shown = 0;
        for (int i = 0; i < l->count(); ++i) {
            QLayoutItem* item = l->itemAt(i);
            int ih = fixedHeight(item->widget());
            if (ih < 0)
                ih = itemHeight(item);
            if (ih < 0)
                continue;
            total += ih;
            ++shown;
        }
        if (auto* box = qobject_cast<QBoxLayout*>(l))
            total += qMax(0, shown - 1) * box->spacing();
        return total;
    };
    QWidget* page = m_scroll->parentWidget();
    const int pageChrome = page && page->layout()
                               ? sumLayout(page->layout(), [this](QWidget* w) { return w == m_scroll ? 0 : -1; })
                               : 0;
    const int pricesMin = qBound(64, m_availHeight / 5, 170); // refitHeight 와 같은 매물 목록 최소 높이
    const int chrome = layout() ? sumLayout(layout(), [&](QWidget* w) {
        return w == m_prices ? pricesMin : w && w == page ? pageChrome : -1;
    }) : 0;
    constexpr int kSlack = 8; // 창 테두리/반올림 여유
    return qMax(120, m_availHeight - chrome - kSlack);
}

void MainPopup::renderRows()
{
    clearRows();
    const bool cluster = m_item.category == QStringLiteral("jewel.cluster");
    auto modGroup = [](const ParsedMod& m) -> int {
        if (m.modType == QStringLiteral("enchant"))
            return 0;
        if (m.modType == QStringLiteral("implicit") || m.modType == QStringLiteral("scourge"))
            return 1;
        return 2;
    };
    int prevGroup = -1;
    for (int i = 0; i < m_item.mods.size(); ++i) {
        const int grp = modGroup(m_item.mods[i]);
        if (prevGroup >= 0 && prevGroup != grp) {
            QFrame* sep = hline(m_rowsBox, QStringLiteral("#2c2c2c"));
            sep->setObjectName(QStringLiteral("modGroupSep"));
            m_rowsLayout->insertWidget(m_rowsLayout->count() - 2, sep);
            sep->show();
            m_rowSeps.push_back(sep);
        }
        prevGroup = grp;
        auto* r = new FilterRow(m_rowsBox);
        r->setMod(m_item.mods[i], cluster);
        installActivator(r->minEdit());
        installActivator(r->maxEdit());
        for (QComboBox* c : r->findChildren<QComboBox*>())
            installActivator(c);
        connect(r, &FilterRow::changed, this, [this]() {
            updateSelectAll();
            markStale();
        });
        connect(r, &FilterRow::rememberToggled, this, [this, i](bool on) {
            if (i >= 0 && i < m_item.mods.size())
                m_item.mods[i].autoChecked = on;
            if (i >= 0 && i < m_parsed.mods.size()) {
                m_parsed.mods[i].autoChecked = on;
                m_parsed.mods[i].checked = on;
            }
            const ParsedMod& m = m_item.mods[i];
            emit rememberToggled(m.statKey, m_item.top, on);
            markStale();
        });
        m_rowsLayout->insertWidget(m_rowsLayout->count() - 2, r);
        // 삽입 직후 높이를 재므로 레이아웃의 지연 표시를 기다리지 않음
        r->show();
        m_rows.push_back(r);
    }
    updateSelectAll();
}

void MainPopup::updateSelectAll()
{
    bool hasSelectableRows = false;
    bool allChecked = true;
    for (const FilterRow* row : m_rows) {
        if (row->canSelectAll()) {
            hasSelectableRows = true;
            allChecked &= row->isChecked();
        }
    }
    const QSignalBlocker block(m_all);
    m_all->setVisible(hasSelectableRows);
    m_all->setChecked(hasSelectableRows && allChecked);
}

void MainPopup::renderMisc(const ItemFilterState& st)
{
    const ParsedItem& it = m_item;
    const TradeDb* db = m_gdb ? &(*m_gdb)[it.lang] : nullptr;
    const bool poe1 = it.game == Game::Poe1;
    QSignalBlocker b6(m_corrupt), b6b(m_mutated), b6c(m_blight), b6d(m_split), b6e(m_mirror), b6f(m_fracture),
        b6g(m_identified), b9(m_alt),
        b10(m_useName), b10b(m_useType), b11(m_rarity);
    const QColor propGray(0xc8, 0xc8, 0xc8), warn(0xe0, 0x66, 0x66);

    // 레어도 줄: 켜면 콤보 값으로 검색, 끄면 레어도 조건 없음
    m_rarityRow->setLabel(QStringLiteral("아이템 희귀도"), it.rarityText);
    m_rarityRow->setVisible(!it.rarityText.isEmpty() && !it.isCurrency && !it.isCard && !it.isGem);
    m_rarityRow->setChecked(!st.rarity.isEmpty());
    // 복제된 아이템 줄
    // 상태 칸 이름은 거래소 사이트 필터 이름 그대로, 값은 콤보 하나 (모두 / 예 / 아니요)
    m_mirrorRow->setLabel(QStringLiteral("복제된"), QString());
    m_mirrorRow->setVisible(it.mirrored);
    m_mirrorBeforeLock = -1; // 새 아이템/프리셋: 잠금 전 선택 기억은 버림
    m_mirror->setCurrentIndex(qBound(0, st.mirrored, 2));
    // 분할됨 줄 (분할된 아이템만, 기본 예). 분할 안 된 아이템은 칸 없이 쿼리에서 분할 매물 제외
    m_splitRow->setLabel(QStringLiteral("분할됨"), QString());
    m_splitRow->setVisible(it.split && poe1); // PoE2 거래소엔 분할 필터가 없음
    m_split->setCurrentIndex(st.split >= 0 ? qBound(0, st.split, 2) : 1);
    // 분열 속성 없음 줄 (분열 안 된 고유 제외 장비만)
    // 분열된 아이템: 분열된 아이템은 이름띠 분열 문양으로 켜고 끔 (여기는 분열 안 된 장비만)
    m_notFracRow->setLabel(poe1 ? QStringLiteral("분열된 아이템") : QStringLiteral("분열된"), QString());
    m_notFracRow->setVisible((it.isGear || it.isJewel) && it.rarityId != QStringLiteral("unique") && !it.fractured);
    m_fracture->setCurrentIndex(st.notFractured ? 2 : st.fractured ? 1 : 0);
    // 미확인 줄 (미감정 아이템만). 고유는 기본 켬
    m_unidRow->setLabel(QStringLiteral("식별됨"), QString());
    m_unidRow->setVisible(it.unidentified);
    m_identified->setCurrentIndex(qBound(0, st.identified, 2));
    // 엘드리치 / 분열 / 결합은 헤더 배지로 켜고 끔
    m_searingChecked = st.searing;
    m_tangledChecked = st.tangled;
    m_fracturedChecked = st.fractured;
    m_synthesisedChecked = st.synthesised;
    auto renderEmptyAffix = [](PropRow* row, const QString& label, int count, const MinFilterState& filter) {
        row->setLabel(label, QString::number(count));
        row->setVisible(count > 0);
        row->setChecked(filter.use);
        row->setValues(filter.min, std::nullopt, count);
    };
    renderEmptyAffix(m_emptyPrefixRow, QStringLiteral("빈 접두어"), it.emptyPrefixes, st.emptyPrefixes);
    renderEmptyAffix(m_emptySuffixRow, QStringLiteral("빈 접미어"), it.emptySuffixes, st.emptySuffixes);
    // 레벨 줄: 아이템 레벨 / 젬 레벨 / 지도 등급
    {
        const auto kind = levelKindFor(it);
        const int v = kind == LevelKind::GemLevel  ? it.level
                      : kind == LevelKind::MapTier ? it.mapTier
                                                                   : it.itemLevel;
        const QString name = kind == LevelKind::GemLevel  ? QStringLiteral("젬 레벨")
                             : kind == LevelKind::MapTier ? QStringLiteral("지도 등급")
                                                                          : QStringLiteral("아이템 레벨");
        m_lvRow->setLabel(name, QString::number(v));
        m_lvRow->setVisible(v > 0);
        m_lvRow->setChecked(st.useLevel);
        m_lvRow->setValues(st.levelMin, st.levelMax, v);
        m_lvRow->setColor(it.highlightLevel ? warn : propGray);
    }
    // 퀄리티 / 홈 / 링크 줄
    m_qRow->setLabel(QStringLiteral("퀄리티"), QStringLiteral("+%1%").arg(it.quality));
    m_qRow->setVisible(it.quality > 0);
    m_qRow->setChecked(st.useQuality);
    m_qRow->setValues(st.qualityMin, st.qualityMax, it.quality);
    m_qRow->setColor(it.highlightQuality ? warn : propGray);
    m_sockRow->setLabel(poe1 ? QStringLiteral("홈") : it.isGem ? QStringLiteral("보조 홈") : QStringLiteral("룬 홈"),
                        QString::number(it.sockets));
    m_sockRow->setVisible(it.sockets > 0);
    m_sockRow->setChecked(st.useSockets);
    m_sockRow->setValues(st.socketsMin, st.socketsMax, it.sockets);
    m_linkRow->setLabel(QStringLiteral("링크"), QString::number(it.links));
    m_linkRow->setVisible(poe1 && it.links > 1);
    m_linkRow->setChecked(st.useSockets);
    m_linkRow->setValues(st.linksMin, st.linksMax, it.links);

    // 역병 / 역병 침식 (PoE1 지도만). 장비 결합은 헤더 결합 배지로만 켜고 끔
    const bool mapP1 = poe1 && it.isMap;
    m_blightRow->setLabel(QStringLiteral("역병"), QString());
    m_blightRow->setVisible(mapP1);
    m_blight->setCurrentIndex(st.blightRavaged ? 2 : st.blighted ? 1 : 0);

    // 타락: 제작 대상(장비/주얼/플라스크/지도)만 "수정 가능" 항목
    {
        const bool craftable = it.isGear || it.isJewel || it.isFlask || it.isMap;
        const int mi = m_corrupt->findData(kModifiableCorrupt);
        if (craftable && mi < 0) {
            m_corrupt->addItem(QStringLiteral("수정 가능"), kModifiableCorrupt);
            m_corrupt->setItemData(m_corrupt->count() - 1, QStringLiteral("타락·복제되지 않은 매물만 (제작 베이스 비교용)"),
                                   Qt::ToolTipRole);
        } else if (!craftable && mi >= 0) {
            m_corrupt->removeItem(mi);
        }
        const int twice = st.corrupted == 1 ? st.twiceCorrupted : 0;
        const int ci = m_corrupt->findData(st.modifiable && craftable ? kModifiableCorrupt : st.corrupted + twice * 10);
        m_corrupt->setCurrentIndex(ci < 0 ? 0 : ci);
    }
    m_corruptRow->setLabel(QStringLiteral("타락"), QString());
    m_corruptRow->setVisible(!it.isCurrency && !it.isCard);
    updateCorruptStatus();

    // 삿된(PoE1) / 함양된 바알 고유(PoE2): 같은 거래소 필터(mutated), 고유만
    m_mutatedRow->setLabel(poe1 ? QStringLiteral("삿된 아이템") : QStringLiteral("함양된 바알 고유"), QString());
    m_mutatedRow->setVisible(it.rarityId == QStringLiteral("unique"));
    m_mutated->setCurrentIndex(qBound(0, st.mutated, 2));
    setBold(m_mutated, it.foulborn, QStringLiteral("#e06666"));

    // 영향은 헤더 영향 배지로만 켜고 끔 (모두 끄면 영향 조건 없음 = 거래소 "모두")
    m_selectedInfluences.clear();
    if (poe1 && it.isGear) {
        for (int i : st.influences) {
            if (i >= 0 && i < m_kw.influences().size() && !m_selectedInfluences.contains(i))
                m_selectedInfluences << i;
        }
    }
    renderBadges();

    // 강탈 가치 / 결전 보상
    m_alt->clear();
    if (it.isHeist && db) {
        for (const auto& o : db->filterOptions(QStringLiteral("heist_objective_value")))
            m_alt->addItem(o.text, o.id);
        const int ai = m_alt->findData(st.heistObjective);
        m_alt->setCurrentIndex(ai < 0 ? 0 : ai);
    } else if (it.isUltimatum) {
        m_alt->addItem(QStringLiteral("모든 보상"), QString());
        for (const auto& u : m_kw.ultimatumRewards())
            m_alt->addItem(u.text.first(it.lang), u.id);
        const int ai = m_alt->findData(st.ultimatumReward);
        m_alt->setCurrentIndex(ai < 0 ? 0 : ai);
    }
    m_altRow->setLabel(it.isHeist ? QStringLiteral("강탈 가치") : QStringLiteral("결전 보상"), QString());
    m_altRow->setVisible(m_alt->count() > 0);

    // 방어도 / DPS / 지도 속성 줄 (값은 거래소 기준: 방어·물리 DPS 는 퀄리티 20%)
    {
        static const QSet<QString> q20 = {QStringLiteral("ar"), QStringLiteral("ev"), QStringLiteral("es"),
                                          QStringLiteral("ward"), QStringLiteral("dps"), QStringLiteral("pdps")};
        for (const PropWidgets& pw : m_props) {
            const PropFilterState* ps = nullptr;
            for (const auto& x : st.props) {
                if (x.key == pw.key)
                    ps = &x;
            }
            double v = 0;
            for (const ItemProp& ip : it.props) {
                if (ip.key == pw.key)
                    v = ip.value;
            }
            QString val;
            if (pw.key.startsWith(QStringLiteral("map_")))
                val = QStringLiteral("+%1%").arg(qRound(v));
            else if (pw.key == QStringLiteral("block"))
                val = QStringLiteral("%1%").arg(qRound(v));
            else if (pw.key.endsWith(QStringLiteral("dps")))
                val = QString::number(v, 'f', 1);
            else
                val = QString::number(qRound(v));
            const bool physKey = pw.key == QStringLiteral("dps") || pw.key == QStringLiteral("pdps");
            const bool atQ20 = q20.contains(pw.key) && (physKey ? it.q20Physical : it.q20Defences);
            pw.row->setLabel(pw.label, val + (atQ20 ? QStringLiteral(" (퀄 20)") : QString()));
            pw.row->setToolTip(q20.contains(pw.key) ? QStringLiteral("거래소는 퀄리티 20% 기준 값으로 검색합니다")
                                                    : QStringLiteral("누르면 검색에 넣거나 뺍니다"));
            pw.row->setVisible(ps != nullptr);
            pw.row->setChecked(ps && ps->use);
            pw.row->setValues(ps ? ps->min : OptDouble(), ps ? ps->max : OptDouble(), v);
        }
    }
    m_useName->setChecked(st.useName && !st.byCategory);
    m_useType->setChecked(st.useType && !st.byCategory);
    // 콤보는 꺼져 있어도 아이템 기본 레어도(고유 / 고유 제외)를 보여 줌
    const int ri = m_rarity->findData(st.rarity.isEmpty() ? it.rarityFilter : st.rarity);
    if (ri >= 0)
        m_rarity->setCurrentIndex(ri);
}

void MainPopup::updateCorruptStatus()
{
    // 이름(타락)이 곧 상태라 글자는 따로 안 씀. 타락된 아이템이면 콤보를 굵은 빨강 (이름띠 테두리도 빨강)
    const bool modifiable = m_corrupt->currentData().toInt() == kModifiableCorrupt;
    setBold(m_corrupt, m_item.corrupted, QStringLiteral("#e06666"));
    m_mirrorRow->setEnabled(!modifiable); // 수정 가능은 복제 아님까지 포함
    // 잠긴 동안은 실제 검색값(복제 아님 = 아니요)을 보여 주고, 풀면 이전 선택으로
    QSignalBlocker block(m_mirror);
    if (modifiable && m_mirrorBeforeLock < 0) {
        m_mirrorBeforeLock = m_mirror->currentIndex();
        m_mirror->setCurrentIndex(2);
    } else if (!modifiable && m_mirrorBeforeLock >= 0) {
        m_mirror->setCurrentIndex(m_mirrorBeforeLock);
        m_mirrorBeforeLock = -1;
    }
}

ParsedItem MainPopup::collectItem() const
{
    ParsedItem it = m_item;
    for (int i = 0; i < m_rows.size() && i < it.mods.size(); ++i)
        m_rows[i]->apply(it.mods[i]);
    return it;
}

ItemFilterState MainPopup::collectState() const
{
    ItemFilterState s = defaultFilterState(m_item);
    s.useLevel = !m_lvRow->isHidden() && m_lvRow->isChecked();
    s.levelMin = toOpt(m_lvMin);
    s.levelMax = toOpt(m_lvMax);
    s.useQuality = !m_qRow->isHidden() && m_qRow->isChecked();
    s.qualityMin = toOpt(m_qMin);
    s.qualityMax = toOpt(m_qMax);
    // 홈 / 링크는 줄마다 켜고 끔 (꺼진 쪽 값은 안 보냄)
    const bool sockOn = !m_sockRow->isHidden() && m_sockRow->isChecked();
    const bool linkOn = !m_linkRow->isHidden() && m_linkRow->isChecked() && m_item.game == Game::Poe1;
    s.useSockets = sockOn || linkOn;
    s.socketsMin = sockOn ? toOpt(m_sMin) : std::nullopt;
    s.socketsMax = sockOn ? toOpt(m_sMax) : std::nullopt;
    s.linksMin = linkOn ? toOpt(m_lMin) : std::nullopt;
    s.linksMax = linkOn ? toOpt(m_lMax) : std::nullopt;
    {
        const int v = m_corrupt->currentData().toInt();
        // 수정 가능 = 타락 아님 (+ 복제 아님은 쿼리에서)
        s.corrupted = v == kModifiableCorrupt ? 2 : v % 10;
        s.twiceCorrupted = v == kModifiableCorrupt ? 0 : v / 10;
    }
    s.mutated = m_mutatedRow->isHidden() ? 0 : m_mutated->currentIndex();
    s.rarity = !m_rarityRow->isHidden() && m_rarityRow->isChecked() ? m_rarity->currentData().toString() : QString();
    if (!m_mirrorRow->isHidden())
        s.mirrored = m_mirror->currentIndex(); // 0 모두 / 1 예 / 2 아니요
    const int frac = m_notFracRow->isHidden() ? 0 : m_fracture->currentIndex();
    s.notFractured = frac == 2;
    s.identified = m_unidRow->isHidden() ? 0 : m_identified->currentIndex();
    s.split = m_splitRow->isHidden() ? -1 : m_split->currentIndex(); // 0 모두 / 1 예 / 2 아니요
    s.searing = m_item.game == Game::Poe1 && m_item.searing && m_searingChecked;
    s.tangled = m_item.game == Game::Poe1 && m_item.tangled && m_tangledChecked;
    s.fractured = (m_item.fractured && m_fracturedChecked) || frac == 1; // 분열 문양 또는 분열된 아이템: 예
    s.emptyPrefixes = {!m_emptyPrefixRow->isHidden() && m_emptyPrefixRow->isChecked(), m_emptyPrefixRow->minValue()};
    s.emptySuffixes = {!m_emptySuffixRow->isHidden() && m_emptySuffixRow->isChecked(), m_emptySuffixRow->minValue()};
    s.modifiable = m_corrupt->currentData().toInt() == kModifiableCorrupt;
    s.byCategory = false;
    s.exact = static_cast<Preset>(m_preset->currentData().toInt()) == Preset::Exact;
    for (PropFilterState& p : s.props) {
        for (const PropWidgets& pw : m_props) {
            if (pw.key == p.key && !pw.row->isHidden()) {
                p.use = pw.row->isChecked();
                p.min = pw.row->minValue();
                p.max = pw.row->maxValue();
            }
        }
    }
    s.useName = m_useName->isHidden() || m_useName->isChecked();
    s.useType = m_useType->isHidden() || m_useType->isChecked();
    s.influences = m_selectedInfluences;
    const bool mapP1 = m_item.game == Game::Poe1 && m_item.isMap;
    s.synthesised = m_item.game == Game::Poe1 && m_item.synthesised && m_synthesisedChecked; // 헤더 결합 배지
    s.blighted = mapP1 && m_blight->currentIndex() == 1;
    s.blightRavaged = mapP1 && m_blight->currentIndex() == 2;
    if (m_item.isHeist)
        s.heistObjective = m_alt->currentData().toString();
    if (m_item.isUltimatum) {
        s.ultimatumReward = m_alt->currentData().toString();
        s.ultimatumOutput = s.ultimatumReward == QStringLiteral("ExchangeUnique") ? m_item.ultimatumOutput : QString();
    }
    return s;
}

Lang MainPopup::server() const
{
    return m_serverLang;
}

SearchSnapshot MainPopup::searchSnapshot() const
{
    return {collectItem(), collectState(), server(), tradeStatus(), m_indexed->currentData().toString(),
            priceCurrency(), toOpt(m_priceMin), m_collapse->isChecked(), m_listCount->currentData().toInt(),
            m_indexedAuto};
}

QString MainPopup::tradeStatus() const
{
    return m_status->currentData().toString();
}

QString MainPopup::priceCurrency() const
{
    return m_currency->currentData().toString();
}

void MainPopup::setIcon(const QString& imagePath)
{
    QPixmap px(imagePath);
    if (px.isNull())
        return;
    m_icon->setPixmap(px.scaled(m_icon->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    m_icon->setVisible(true);
    if (isVisible())
        scheduleRefit();
}

void MainPopup::resetPriceSource()
{
    const QSignalBlocker block(m_priceTabs);
    m_hasSettlement = m_cfg.exchangeSearch && CurrencyExchange::supports(m_parsed.game, m_parsed.exchangeId);
    m_defaultSettlement = m_hasSettlement;
    m_settlementPending = false;
    m_priceTabs->setCurrentIndex(m_hasSettlement ? 0 : 1);
    m_settlementText = QStringLiteral("최근 체결 집계를 확인하려면 새로고침을 누르세요");
    renderSettlementPrice();
    m_settlementDetails->hide();
    m_settlementNotice->clear();
    updatePriceView();
}

bool MainPopup::showingSettlement() const
{
    return m_hasSettlement && !m_uniquePending && m_priceTabs->currentIndex() == 0;
}

void MainPopup::settlementLoading()
{
    m_settlementPending = true;
    m_settlementText = QStringLiteral("화폐거래소 체결 집계를 확인하고 있습니다");
    renderSettlementPrice();
    m_settlementDetails->hide();
}

void MainPopup::settlementDone(const std::optional<CurrencyExchange::Quote>& quote, bool unavailable)
{
    m_settlementPending = false;
    if (!quote) {
        m_settlementText = unavailable ? QStringLiteral("체결 집계를 불러오지 못했습니다")
                                       : QStringLiteral("최근 체결 기준가가 없습니다");
        renderSettlementPrice();
        m_settlementDetails->hide();
        m_settlementNotice->setText(m_settlementText);
        if (m_defaultSettlement && showingSettlement() && isVisible())
            m_priceTabs->setCurrentIndex(1);
        else
            updatePriceView();
        return;
    }

    const QString unit = shortCurrencyName(QStringLiteral("chaos"));
    m_settlementText = quote->chaos < 0.001
                           ? QStringLiteral("개당 0.001 %1 미만").arg(unit)
                           : QStringLiteral("개당 약 %1 %2").arg(PriceSummary::formatAmount(quote->chaos), unit);
    renderSettlementPrice();
    const QDateTime start = quote->hour.toLocalTime();
    const QDateTime end = quote->hour.addSecs(3600).toLocalTime();
    const QString range = start.date() == end.date() ? end.toString(QStringLiteral("HH:mm"))
                                                    : end.toString(QStringLiteral("M/d HH:mm"));
    m_settlementDetails->setText(QStringLiteral("%1~%2 체결 집계 · 거래량 %3개")
                                     .arg(start.toString(QStringLiteral("M/d HH:mm")), range,
                                          QLocale().toString(quote->volume)) +
                                 (quote->converted ? QStringLiteral(" · 카오스 환산") : QString()));
    m_settlementDetails->show();
    m_settlementNotice->clear();
    if (isVisible())
        scheduleRefit();
}

void MainPopup::renderSettlementPrice()
{
    const QString html = withUnitIcons(m_settlementText);
    m_settlementPrice->setTextFormat(html.isEmpty() ? Qt::PlainText : Qt::RichText);
    m_settlementPrice->setText(html.isEmpty() ? m_settlementText : html);
    m_settlementPrice->setAccessibleName(m_settlementText);
    m_settlementPrice->setToolTip(html.isEmpty() ? QString() : m_settlementText);
}

void MainPopup::clearPrices()
{
    priceBusy(m_idleText);
    m_webLookupStarted = false;
    resetPriceSource();
}

void MainPopup::priceBusy(const QString& msg)
{
    setDirectTradeSearch({});
    m_webLookupStarted = true;
    m_priceMoreAvailable = false;
    m_priceStale = false;
    m_estimateAmount = 0;
    m_estimateCurrency.clear();
    setFallbackNotice(false);
    m_prices->setRowCount(0);
    m_lastRowKey.clear();
    m_priceCount->clear();
    m_priceCount->setToolTip({});
    m_price->setToolTip(QStringLiteral("누르면 시세를 다시 조회합니다"));
    priceStatus(msg);
}

void MainPopup::priceStatus(const QString& msg)
{
    setPriceText(msg);
}

void MainPopup::priceColumns(const PriceColumns& cols)
{
    const QStringList headers = PriceColumns::headers();
    const QVector<int> hidden = cols.hidden();
    m_prices->setRowCount(0);
    m_lastRowKey.clear();
    m_prices->setColumnCount(headers.size());
    m_prices->setHorizontalHeaderLabels(headers);
    int lastVisible = -1;
    for (int c = 0; c < headers.size(); ++c) {
        m_prices->setColumnHidden(c, hidden.contains(c));
        m_prices->horizontalHeader()->setSectionResizeMode(c, QHeaderView::Interactive);
        if (!hidden.contains(c))
            lastVisible = c;
    }
    // 숨긴 열이 끝에 있어도 보이는 마지막 열(판매자)이 남는 폭을 채우게
    m_lastPriceCol = lastVisible;
    if (lastVisible >= 0)
        m_prices->horizontalHeader()->setSectionResizeMode(lastVisible, QHeaderView::Stretch);
}

QString MainPopup::priceGroupKey(const PriceRow& row)
{
    return QStringList{row.isExchange ? QStringLiteral("x") : QStringLiteral("n"), row.kindText, row.priceText,
                       row.conversionText, row.ilvlText, row.qualityText, row.dpsText, row.account,
                       QString::number(row.amount, 'g', 12), row.currency}
        .join(QLatin1Char('\x1f'));
}

void MainPopup::priceAddRow(const PriceRow& row)
{
    const QStringList cells = row.cells();
    const bool dim = row.dim;
    const int online = row.online;
    const QString& tooltip = row.tooltip;
    const double priceAmount = row.amount;
    const QString& priceCurrency = row.currency;
    // 같은 판매자가 같은 가격으로 연달아 올린 건 한 줄로 묶고 "×N"
    const QString key = priceGroupKey(row);
    if (!row.account.isEmpty() && key == m_lastRowKey && m_prices->rowCount() > 0) {
        ++m_lastRowCount;
        if (QTableWidgetItem* s = m_prices->item(m_prices->rowCount() - 1, m_prices->columnCount() - 1)) {
            QString t = s->text();
            const int x = t.lastIndexOf(QStringLiteral("  ×"));
            if (x >= 0)
                t = t.left(x);
            s->setText(t + QStringLiteral("  ×%1").arg(m_lastRowCount));
            const QString grpNote = QStringLiteral("같은 판매자가 같은 가격으로 %1개 올림").arg(m_lastRowCount);
            s->setToolTip(appendTooltipLine(s->data(kBaseTooltipRole).toString(), grpNote, QStringLiteral("#b8b8b8")));
        }
        return;
    }
    m_lastRowKey = key;
    m_lastRowCount = 1;
    const int r = m_prices->rowCount();
    m_prices->insertRow(r);
    const QColor dimC = dimColor(palette());
    const QString note = PriceSummary::priceNote(priceAmount, priceCurrency);
    for (int c = 0; c < cells.size() && c < m_prices->columnCount(); ++c) {
        auto* item = new QTableWidgetItem(cells[c]);
        if (c == 0 && !note.isEmpty()) {
            item->setData(kPriceAmountRole, priceAmount);
            item->setData(kPriceCurrencyRole, priceCurrency);
        }
        if (c < 2)
            applyUnitIcon(item); // "1 카오스" -> "1" + 카오스 아이콘
        if (c < 3)
            item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        if (dim)
            item->setForeground(dimC);
        if (c == 0 && !note.isEmpty()) {
            item->setToolTip(appendTooltipLine(tooltip, QStringLiteral("클릭하면 가격 노트를 복사합니다: %1").arg(note),
                                               QStringLiteral("#9ad0a4")));
        } else if (!tooltip.isEmpty()) {
            item->setToolTip(tooltip);
        }
        m_prices->setItem(r, c, item);
    }
    // 마지막 칸(판매자) 앞에 접속 상태 점
    const int last = m_prices->columnCount() - 1;
    if (QTableWidgetItem* s = m_prices->item(r, last)) {
        if (online >= 0) {
            s->setText(QStringLiteral("● ") + s->text());
            const QString onlineColor = online == 1 ? QStringLiteral("#2e9e5b")
                                                    : (online == 2 ? QStringLiteral("#d2891e") : dimC.name());
            s->setForeground(online == 1 ? QColor(QStringLiteral("#2e9e5b"))
                                         : (online == 2 ? QColor(QStringLiteral("#d2891e")) : dimC));
            const QString onlineText = online == 1 ? QStringLiteral("접속 중")
                                                   : (online == 2 ? QStringLiteral("자리 비움")
                                                                  : QStringLiteral("오프라인 (즉시 구입은 가능할 수 있습니다)"));
            const QString sellerTip = appendTooltipLine(tooltip, onlineText, onlineColor);
            s->setData(kBaseTooltipRole, sellerTip);
            s->setToolTip(sellerTip);
        } else {
            s->setData(kBaseTooltipRole, tooltip);
        }
    }
    if (r == 0)
        fitPriceColumns();
}

void MainPopup::fitPriceColumns()
{
    // 마지막 열(판매자)은 늘려서 남는 폭을 채우고, 나머지만 내용에 맞춤
    for (int c = 0; c < m_prices->columnCount(); ++c) {
        if (c != m_lastPriceCol && !m_prices->isColumnHidden(c))
            m_prices->resizeColumnToContents(c);
    }
}

QString MainPopup::withUnitIcons(const QString& plain) const
{
    // "≈ 29 디바인" 의 화폐 이름 -> 아이콘. 맨 앞 금액 부분은 굵게
    QString html = plain.toHtmlEscaped();
    bool replaced = false;
    // 긴 이름부터 ("카오스" 가 먼저 걸리면 "카오스 오브" 의 "오브" 가 남음)
    QStringList names = m_unitIcons.keys();
    std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) { return a.size() > b.size(); });
    for (const QString& name : names) {
        const QRegularExpression re(QStringLiteral("(\\d) %1(?=\\s|$|\\))").arg(QRegularExpression::escape(name.toHtmlEscaped())));
        if (!re.match(html).hasMatch())
            continue;
        const int iconPx = qRound(20.0 * m_fontScale / 100.0);
        const QString img = QStringLiteral("\\1 <img src=\"%1\" width=\"%2\" height=\"%2\" align=\"middle\">")
                                .arg(QUrl::fromLocalFile(m_unitIcons.value(name)).toString())
                                .arg(iconPx);
        html.replace(re, img);
        replaced = true;
    }
    if (!replaced)
        return {};
    // "≈ 29 [아이콘]  (..." 앞부분 굵게
    const int cut = html.indexOf(QStringLiteral("  ("));
    if (html.startsWith(QStringLiteral("≈")) && cut > 0)
        html = QStringLiteral("<b>") + html.left(cut) + QStringLiteral("</b>") + html.mid(cut);
    return html;
}

void MainPopup::setPriceText(const QString& plain, const QString& color)
{
    m_copyFeedbackTimer.stop();
    // 매물이 없거나 조건이 바뀌어 다시 찾아야 할 때 다시 검색 버튼을 눈에 띄게
    const bool attention = plain.contains(QStringLiteral("없습니다")) || plain.contains(QStringLiteral("못했습니다")) ||
                           plain.contains(QStringLiteral("실패")) || !color.isEmpty();
    if (m_refresh)
        m_refresh->setStyleSheet(attention ? QStringLiteral("QPushButton{border:1px solid #d2a03c; color:#f0c060; padding:2px 8px;}")
                                           : QString());
    m_priceText = plain;
    m_priceColor = color;
    setPriceLabelColor(m_price, QColor(color));
    const QString html = withUnitIcons(plain);
    m_price->setTextFormat(html.isEmpty() ? Qt::PlainText : Qt::RichText);
    m_price->setText(html.isEmpty() ? plain : html);
}

void MainPopup::applyUnitIcon(QTableWidgetItem* item) const
{
    const QString t = item->text();
    const int sp = t.indexOf(QLatin1Char(' '));
    if (sp <= 0)
        return;
    const QString path = m_unitIcons.value(t.mid(sp + 1));
    if (path.isEmpty())
        return;
    item->setText(t.left(sp));
    item->setIcon(QIcon(path));
    if (item->toolTip().isEmpty())
        item->setToolTip(t);
}

void MainPopup::refreshCurrencyCombo()
{
    // 화폐 이름 대신 아이콘으로 폭 줄이기: 등가물 = [기준][≈], 묶음(exalted_chaos_divine) = [엑잘][카오스][신성], 단일 = [A]
    // 아이콘을 아직 못 받았으면 원래 이름 그대로
    const QString base = m_parsed.game == Game::Poe2 ? QStringLiteral("exalted") : QStringLiteral("chaos");
    const QSize one(18, 18);
    int cells = 2; // 아이콘 칸 수: 가장 긴 묶음에 맞춤 (PoE1 2칸, PoE2 3칸)
    for (int i = 0; i < m_currency->count(); ++i)
        cells = std::max(cells, static_cast<int>(m_currency->itemData(i).toString().count(QLatin1Char('_'))) + 1);
    const QSize strip(one.width() * cells + 2 * (cells - 1), one.height());
    for (int i = 0; i < m_currency->count(); ++i) {
        const QString id = m_currency->itemData(i).toString();
        const QString full = m_currency->itemData(i, Qt::ToolTipRole).toString();
        QStringList ids;
        QString shortText;
        const bool equiv = id.isEmpty(); // 등가물: [기준 화폐][≈] 를 그림 (글자 없이 폭 줄이기)
        if (equiv)
            ids << base;
        else
            ids = id.split(QLatin1Char('_'));
        QStringList paths;
        for (const QString& c : ids) {
            const QString p = m_unitIcons.value(shortCurrencyName(c));
            if (!p.isEmpty())
                paths << p;
        }
        if (paths.size() != ids.size()) {
            m_currency->setItemIcon(i, QIcon());
            m_currency->setItemText(i, full.isEmpty() ? m_currency->itemText(i) : full);
            continue;
        }
        QPixmap pm(strip);
        pm.fill(Qt::transparent);
        {
            QPainter p(&pm);
            for (int k = 0; k < paths.size(); ++k)
                p.drawPixmap(k * (one.width() + 2), 0, QPixmap(paths[k]).scaled(one, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            if (equiv) {
                QFont f = p.font();
                f.setBold(true);
                f.setPixelSize(one.height());
                p.setFont(f);
                p.setPen(QColor(0xe0, 0xe0, 0xe0));
                p.drawText(QRect(one.width() + 2, 0, one.width(), one.height()), Qt::AlignCenter, QStringLiteral("≈"));
            }
        }
        m_currency->setItemIcon(i, QIcon(pm));
        m_currency->setItemText(i, shortText);
    }
    m_currency->setIconSize(strip);
    m_currency->setToolTip(QStringLiteral("가격 화폐: %1\n(등가물 = 모든 화폐. 색채의 오브 같은 화폐로 올린 매물을 제외하려면 기준 화폐 또는 신성한 오브를 고르세요)")
                               .arg(m_currency->currentData(Qt::ToolTipRole).toString()));
}

QVector<QPair<QString, QString>> MainPopup::badgeIconSources() const
{
    QVector<QPair<QString, QString>> out;
    for (const Badge& b : m_badges) {
        const QPair<QString, QString> src{b.symbol, b.iconId};
        if (!out.contains(src))
            out.push_back(src);
    }
    return out;
}

void MainPopup::setBadgeSymbol(const QString& symbol, const QString& path)
{
    if (!symbol.isEmpty())
        setBadgeIcon(QStringLiteral("symbol:") + symbol, path);
}

void MainPopup::setBadgeIcon(const QString& staticId, const QString& path)
{
    if (staticId.isEmpty() || path.isEmpty() || m_badgeIcons.value(staticId) == path)
        return;
    m_badgeIcons.insert(staticId, path);
    renderBadges();
}

void MainPopup::rebuildBadgeButtons()
{
    qDeleteAll(m_badgeBtns); // 바로 지움 (deleteLater 면 이전 버튼이 잠깐 남음)
    m_badgeBtns.clear();
    // 게임 이름판처럼 대칭: 분열/결합은 양쪽 바깥, 영향/엘드리치는 하나면 양쪽, 둘 이상이면 첫째 왼쪽 / 나머지 오른쪽
    QVector<int> frame, infl;
    for (int k = 0; k < m_badges.size(); ++k) {
        const BadgeKind kind = m_badges[k].kind;
        (kind == BadgeKind::Fractured || kind == BadgeKind::Synthesised ? frame : infl).push_back(k);
    }
    QVector<int> left = frame, right;
    if (infl.size() == 1) {
        left << infl;
        right << infl;
    } else if (!infl.isEmpty()) {
        left << infl.first();
        right << infl.mid(1);
    }
    for (auto f = frame.crbegin(); f != frame.crend(); ++f)
        right << *f;
    auto add = [this](QWidget* box, int k, const char* side) {
        const Badge& b = m_badges[k];
        auto* btn = new QToolButton(box);
        btn->setObjectName(b.kind == BadgeKind::Influence ? QStringLiteral("badgeBtn_infl_%1").arg(b.inflIndex)
                                                          : QStringLiteral("badgeBtn_") + b.symbol);
        btn->setProperty("badgeSide", QString::fromLatin1(side));
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setAutoRaise(true);
        btn->setIconSize(QSize(27, 27));
        connect(btn, &QToolButton::clicked, this, [this, k]() { toggleBadge(k); });
        box->layout()->addWidget(btn);
        m_badgeBtns.push_back(btn);
    };
    for (int k : left)
        add(m_badgeBoxL, k, "left");
    for (int k : right)
        add(m_badgeBoxR, k, "right");
    // 버튼 -> 배지 번호 (왼쪽 먼저)
    m_badgeOrder = left + right;
    renderBadges();
}

bool MainPopup::badgeOn(const Badge& b) const
{
    switch (b.kind) {
    case BadgeKind::Influence:
        return m_selectedInfluences.contains(b.inflIndex);
    case BadgeKind::Searing:
        return m_searingChecked;
    case BadgeKind::Tangled:
        return m_tangledChecked;
    case BadgeKind::Fractured:
        return m_fracturedChecked;
    case BadgeKind::Synthesised:
        return m_synthesisedChecked;
    }
    return false;
}

void MainPopup::toggleBadge(int index)
{
    if (index < 0 || index >= m_badges.size())
        return;
    const Badge& b = m_badges[index];
    const bool on = !badgeOn(b);
    switch (b.kind) {
    case BadgeKind::Influence: {
        // 다시 켜도 아이템 배지 순서 유지 (검색 조건 순서가 클릭 순서에 안 흔들리게)
        m_selectedInfluences.removeAll(b.inflIndex);
        if (on) {
            QVector<int> ordered;
            for (const Badge& x : m_badges) {
                if (x.kind == BadgeKind::Influence && (x.inflIndex == b.inflIndex || m_selectedInfluences.contains(x.inflIndex)) &&
                    !ordered.contains(x.inflIndex))
                    ordered << x.inflIndex;
            }
            for (int i : m_selectedInfluences) { // 배지에 없는 영향(히스토리 등)은 뒤에 남김
                if (!ordered.contains(i))
                    ordered << i;
            }
            m_selectedInfluences = ordered;
        }
        break;
    }
    case BadgeKind::Searing:
        m_searingChecked = on;
        break;
    case BadgeKind::Tangled:
        m_tangledChecked = on;
        break;
    case BadgeKind::Fractured:
        m_fracturedChecked = on;
        break;
    case BadgeKind::Synthesised:
        m_synthesisedChecked = on;
        break;
    }
    renderBadges();
    markStale();
}

void MainPopup::renderBadges()
{
    // 문양(게임 이름판) > 오브 아이콘(거래소 정적 데이터) > 글자 배지 순. 아이콘은 모두 있을 때만 (섞이면 지저분)
    constexpr int kIcon = 27; // 문양 원본 27x27
    auto pixmapFor = [this](const Badge& b) {
        QPixmap pm(m_badgeIcons.value(QStringLiteral("symbol:") + b.symbol));
        if (pm.isNull())
            pm = QPixmap(m_badgeIcons.value(b.iconId));
        return pm;
    };
    QVector<QPixmap> pms;
    bool iconMode = !m_badges.isEmpty();
    for (const Badge& b : m_badges) {
        pms.push_back(pixmapFor(b));
        iconMode = iconMode && !pms.back().isNull();
    }
    const int dpr = qMax(1, qRound(devicePixelRatioF()));
    auto draw = [&](const QPixmap& src, bool on) {
        QPixmap out(QSize(kIcon, kIcon) * dpr);
        out.setDevicePixelRatio(dpr);
        out.fill(Qt::transparent);
        QPainter p(&out);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setOpacity(on ? 1.0 : 0.32); // 꺼짐: 흐리게 (안 사라지게)
        p.drawPixmap(QRect(0, 0, kIcon, kIcon), src);
        return out;
    };
    for (int n = 0; n < m_badgeBtns.size() && n < m_badgeOrder.size(); ++n) {
        QToolButton* btn = m_badgeBtns[n];
        const int k = m_badgeOrder[n];
        const Badge& b = m_badges[k];
        const bool on = badgeOn(b);
        const QColor c(b.color);
        const QString tint = QStringLiteral("rgba(%1,%2,%3,0.14)").arg(c.red()).arg(c.green()).arg(c.blue());
        btn->setChecked(on);
        btn->setToolTip(on ? b.title + QStringLiteral(" — 검색에 포함 (클릭해 끄기)")
                           : b.title + QStringLiteral(" — 클릭해 검색 조건에 포함"));
        // 켜짐/꺼짐 모두 1px 테두리 + 2px 여백 (크기 안 변함). 켜짐은 색 테두리 + 옅은 배경
        const QString onCss = QStringLiteral("QToolButton{color:%1; background:%2; border:1px solid %1; border-radius:4px; "
                                             "padding:2px; font-weight:bold;}")
                                  .arg(b.color, tint);
        const QString offCss = QStringLiteral("QToolButton{color:#777; background:transparent; border:1px solid %1; "
                                              "border-radius:4px; padding:2px; font-weight:bold;}"
                                              "QToolButton:hover{border:1px solid #555;}")
                                   .arg(iconMode ? QStringLiteral("transparent") : QStringLiteral("#3a3a3a"));
        btn->setStyleSheet(on ? onCss : offCss);
        if (iconMode) {
            btn->setToolButtonStyle(Qt::ToolButtonIconOnly);
            btn->setText(QString());
            btn->setIcon(QIcon(draw(pms[k], on)));
            btn->setFixedSize(kIcon + 6, kIcon + 6);
        } else {
            btn->setToolButtonStyle(Qt::ToolButtonTextOnly);
            btn->setIcon(QIcon());
            btn->setText(b.name);
            btn->setMinimumSize(0, 0);
            btn->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        }
    }
    // 이름이 가운데 오게 양쪽 폭을 같게
    auto need = [](QWidget* box) {
        int w = 0, n = 0;
        for (QToolButton* btn : box->findChildren<QToolButton*>(QString(), Qt::FindDirectChildrenOnly)) {
            w += btn->sizeHint().width();
            ++n;
        }
        return w + qMax(0, n - 1) * 2;
    };
    const int w = qMax(need(m_badgeBoxL), need(m_badgeBoxR));
    m_badgeBoxL->setFixedWidth(w);
    m_badgeBoxR->setFixedWidth(w);
    m_badgeBoxL->setVisible(!m_badges.isEmpty());
    m_badgeBoxR->setVisible(!m_badges.isEmpty());
}

void MainPopup::setUnitIcon(const QString& unitName, const QString& path)
{
    if (unitName.isEmpty() || path.isEmpty() || m_unitIcons.value(unitName) == path)
        return;
    m_unitIcons.insert(unitName, path);
    refreshCurrencyCombo();
    // 이미 그린 줄 / 추정가에도 반영
    for (int r = 0; r < m_prices->rowCount(); ++r) {
        for (int c = 0; c < 2 && c < m_prices->columnCount(); ++c) {
            if (QTableWidgetItem* it = m_prices->item(r, c))
                applyUnitIcon(it);
        }
    }
    setPriceText(m_priceText, m_priceColor);
    renderSettlementPrice();
    if (m_prices->rowCount() > 0)
        fitPriceColumns();
}

void MainPopup::setFallbackNotice(bool active, bool empty)
{
    const bool wasVisible = m_fallbackNotice && m_fallbackNotice->isVisible();
    m_fallbackActive = active;
    if (!m_fallbackNotice)
        return;
    if (active) {
        m_fallbackNotice->setText(
            empty ? QStringLiteral("즉시 구입 매물이 없어 직접 거래(귓속말)까지 확인했으나 매물이 없습니다.")
                  : QStringLiteral("즉시 구입 매물이 없어 직접 거래(귓속말) 매물까지 포함해 표시 중입니다."));
    } else {
        m_fallbackNotice->clear();
    }
    const bool show = active && !showingSettlement() && !m_uniquePending;
    m_fallbackNotice->setVisible(show);
    if (show != wasVisible && isVisible())
        scheduleRefit();
}

void MainPopup::priceDone(const QString& summary, const QString& count, const QString& tooltip,
                          double noteAmount, const QString& noteCurrency, bool fellBack, int total)
{
    m_priceStale = false;
    m_estimateAmount = noteAmount;
    m_estimateCurrency = noteCurrency;
    setFallbackNotice(fellBack, total == 0);
    setPriceText(summary);
    const QString note = PriceSummary::priceNote(m_estimateAmount, m_estimateCurrency);
    if (!note.isEmpty()) {
        const QString copyHint = QStringLiteral("클릭하면 가격 노트를 복사합니다: %1").arg(note);
        m_price->setToolTip(tooltip.isEmpty() ? copyHint : tooltip + QStringLiteral("\n\n") + copyHint);
    } else if (!tooltip.isEmpty()) {
        m_price->setToolTip(tooltip + QStringLiteral("\n\n누르면 다시 조회합니다"));
    } else {
        m_price->setToolTip(QStringLiteral("누르면 시세를 다시 조회합니다"));
    }
    m_priceCount->setText(count);
    fitPriceColumns();
    m_prices->scrollToTop();
}

void MainPopup::pricePageStatus(bool hasMore, int loaded, int total, const QString& status, int exchangeCount,
                                bool fellBack)
{
    m_priceMoreAvailable = hasMore;
    QString count = QStringLiteral("%1/%2 검색").arg(loaded).arg(total);
    if (exchangeCount >= 0)
        count += QStringLiteral(" · 교환 %1건").arg(exchangeCount);
    if (fellBack)
        count += QStringLiteral(" · 직접 거래 포함");
    m_priceCount->setText(status.isEmpty() ? count : count + QStringLiteral(" · ") + status);
    m_priceCount->setToolTip(hasMore ? QStringLiteral("목록 맨 아래에서 더 불러오기") : QString());
    if (m_prices->rowCount() > 0)
        fitPriceColumns();
}

void MainPopup::priceIdle(const QString& msg, const QString& detail)
{
    setDirectTradeSearch({});
    m_webLookupStarted = false;
    m_priceStale = false;
    m_estimateAmount = 0;
    m_estimateCurrency.clear();
    setFallbackNotice(false);
    // 오류 원문(URL 이 든 긴 문구)은 줄에 넣으면 팝업이 넓어지므로 툴팁으로
    m_price->setToolTip(detail.isEmpty() ? QStringLiteral("누르면 시세를 다시 조회합니다")
                                         : detail + QStringLiteral("\n\n누르면 시세를 다시 조회합니다"));
    setPriceText(msg);
}

void MainPopup::copyWarrantEnglish()
{
    if (!m_hasItem || !m_item.isWarrant || !m_gdb)
        return;
    const QString text = warrantEnglishText(collectItem(), (*m_gdb)[Lang::En]);
    if (text.isEmpty()) {
        showCopyFeedback(QStringLiteral("영문 문구를 만들지 못했습니다. 영문 거래소 데이터를 확인하세요."), false);
        return;
    }
    emit copyTextRequested(text, QStringLiteral("영문 소환장 문구를 복사했습니다"));
}

void MainPopup::showCopyFeedback(const QString& msg, bool ok)
{
    setPriceLabelColor(m_price, ok ? QColor(0x6f, 0xd0, 0x8c) : QColor(0xe0, 0x7a, 0x6f));
    m_price->setTextFormat(Qt::PlainText);
    m_price->setText(msg);
    m_copyFeedbackTimer.start(2500);
    QToolTip::showText(QCursor::pos(), msg, this, QRect(), 2000);
}

void MainPopup::setRateLimitStatus(const RateLimiter::Status& status)
{
    if (!m_rateLimit)
        return;
    if (status.buckets.isEmpty()) {
        m_rateLimit->setVisible(false);
        return;
    }
    auto fmtPeriod = [](int sec) {
        if (sec >= 60 && sec % 60 == 0)
            return QStringLiteral("%1분").arg(sec / 60);
        if (sec > 60)
            return QStringLiteral("%1분 %2초").arg(sec / 60).arg(sec % 60);
        return QStringLiteral("%1초").arg(sec);
    };
    QString text;
    QString color;
    if (status.waitMs > 0) {
        const int sec = static_cast<int>((status.waitMs + 999) / 1000);
        text = QStringLiteral("요청 대기 %1초").arg(sec);
        color = QStringLiteral("#e07a6f");
    } else {
        text = QStringLiteral("요청 가능 %1/%2").arg(status.remaining).arg(status.limit);
        color = status.remaining <= 1 ? QStringLiteral("#d8a050") : QStringLiteral("#8e8e8e");
    }
    m_rateLimit->setText(text);
    m_rateLimit->setStyleSheet(QStringLiteral("QLabel{color:%1; padding:0 4px;}").arg(color));

    QStringList lines;
    lines << QStringLiteral("거래소 검색 한도 (IP 기준)");
    for (const RateLimiter::BucketStatus& b : status.buckets) {
        QString line = QStringLiteral("• %1: %2/%3 사용 (%4회 남음)")
                           .arg(fmtPeriod(b.period))
                           .arg(b.used)
                           .arg(b.max)
                           .arg(b.remaining());
        if (b.resetMs > 0) {
            const int sec = static_cast<int>((b.resetMs + 999) / 1000);
            line += QStringLiteral(" · %1 후 회복").arg(fmtPeriod(sec));
        }
        lines << line;
    }
    if (status.waitMs > 0) {
        const int sec = static_cast<int>((status.waitMs + 999) / 1000);
        lines << QStringLiteral("현재 요청 제한 대기: %1").arg(fmtPeriod(sec));
    }
    lines << QStringLiteral("※ 같은 IP의 브라우저 검색과 한도를 공유합니다");
    m_rateLimit->setToolTip(lines.join(QLatin1Char('\n')));
    m_rateLimit->setVisible(true);
}

void MainPopup::copyRowPriceNote(int row)
{
    QTableWidgetItem* it = m_prices->item(row, 0);
    if (!it)
        return;
    const QString note = PriceSummary::priceNote(it->data(kPriceAmountRole).toDouble(),
                                                 it->data(kPriceCurrencyRole).toString());
    if (!note.isEmpty())
        emit copyPriceNoteRequested(note);
}

void MainPopup::showPriceContextMenu(const QPoint& pos)
{
    const QModelIndex idx = m_prices->indexAt(pos);
    if (!idx.isValid())
        return;
    QTableWidgetItem* it = m_prices->item(idx.row(), 0);
    if (!it)
        return;
    const QString note = PriceSummary::priceNote(it->data(kPriceAmountRole).toDouble(),
                                                 it->data(kPriceCurrencyRole).toString());
    if (note.isEmpty())
        return;
    QMenu menu(this);
    QAction* copyAct = menu.addAction(QStringLiteral("가격 노트 복사 (%1)").arg(note));
    if (menu.exec(m_prices->viewport()->mapToGlobal(pos)) == copyAct)
        emit copyPriceNoteRequested(note);
}

void MainPopup::setSearchBusy(bool busy)
{
    m_searchBusy = busy;
    updateTradeButton();
}

void MainPopup::setTradeRateLimited(bool limited)
{
    if (m_tradeRateLimited == limited)
        return;
    m_tradeRateLimited = limited;
    updateTradeButton();
}

void MainPopup::setDirectTradeSearch(const QUrl& url)
{
    m_directTradeSearch = url;
    if (!url.isEmpty() && !m_webLookupStarted)
        setPriceText(m_priceText, QStringLiteral("#ff7676"));
    updateTradeButton();
}

void MainPopup::updateTradeButton()
{
    const bool browser = m_tradeRateLimited || !m_directTradeSearch.isEmpty();
    const bool busy = m_searchBusy && !browser;
    m_search->setEnabled(!busy);
    if (browser)
        m_search->setText(QStringLiteral("거래소에서 직접 검색"));
    else if (busy)
        m_search->setText(QStringLiteral("거래소 여는 중..."));
    else
        m_search->setText(QStringLiteral("거래소에서 찾기"));
    if (m_tradeRateLimited)
        m_search->setToolTip(QStringLiteral("브라우저에서 같은 조건을 엽니다. 거래소 요청 제한은 브라우저에도 적용될 수 있습니다."));
    else if (browser)
        m_search->setToolTip(QStringLiteral("브라우저에서 같은 조건으로 검색합니다. 거래소 로그인이 필요할 수 있습니다."));
    else
        m_search->setToolTip(QStringLiteral("지금 조건으로 거래소 웹 페이지를 엽니다. 팝업은 Esc 로 닫습니다"));
}

void MainPopup::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape) {
        hide();
        return;
    }
    if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && !qobject_cast<QLineEdit*>(focusWidget())) {
        hide();
        return;
    }
    QWidget::keyPressEvent(e);
}

void MainPopup::mousePressEvent(QMouseEvent* e)
{
    // 게임이 이미 포그라운드가 아닌 상태에서 팝업을 눌렀으면 활성화해 ESC 닫기가 동작하게 함
    if (!isActiveWindow() && !platform::foregroundGame().foreground)
        platform::activateWindow(this);
    if (e->button() == Qt::LeftButton) {
        const QPoint pos = e->position().toPoint();
        const bool inScroll = m_scroll->isVisible() && QRect(m_scroll->mapTo(this, QPoint(0, 0)), m_scroll->size()).contains(pos);
        const bool inPrices = m_prices->isVisible() && QRect(m_prices->mapTo(this, QPoint(0, 0)), m_prices->size()).contains(pos);
        if (!inScroll && !inPrices) {
            m_dragging = true;
            m_dragMoved = false;
            m_dragStartPos = this->pos();
            m_dragTargetPos = m_dragStartPos;
            const QPoint global = e->globalPosition().toPoint();
            m_dragOffset = global - frameGeometry().topLeft();
            e->accept();
            return;
        }
    }
    QWidget::mousePressEvent(e);
}

void MainPopup::mouseMoveEvent(QMouseEvent* e)
{
    if (m_dragging && (e->buttons() & Qt::LeftButton)) {
        const QPoint global = e->globalPosition().toPoint();
        const QPoint next = global - m_dragOffset;
        if (next != m_dragStartPos)
            m_dragMoved = true;
        m_dragTargetPos = next;
        move(next);
        e->accept();
        return;
    }
    QWidget::mouseMoveEvent(e);
}

void MainPopup::mouseReleaseEvent(QMouseEvent* e)
{
    if (m_dragging && e->button() == Qt::LeftButton) {
        m_dragging = false;
        if (m_dragMoved) {
            m_dragMoved = false;
            emit popupMoved(m_dragTargetPos);
        }
        e->accept();
        return;
    }
    QWidget::mouseReleaseEvent(e);
}

void MainPopup::paintEvent(QPaintEvent* e)
{
    QWidget::paintEvent(e);
    QPainter p(this);
    p.setPen(QColor(0x4a, 0x4a, 0x4a));
    p.drawRect(rect().adjusted(0, 0, -1, -1));
}

void MainPopup::closeEvent(QCloseEvent* e)
{
    e->ignore();
    hide();
}

void MainPopup::hideEvent(QHideEvent* e)
{
    m_dragging = false;
    m_dragMoved = false;
    if (m_copyFeedbackTimer.isActive())
        setPriceText(m_priceText, m_priceColor);
    QWidget::hideEvent(e);
    setSearchBusy(false);
    platform::setNoActivate(this, true);
    emit popupHidden();
}

} // namespace pts
