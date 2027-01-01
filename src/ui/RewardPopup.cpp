// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/RewardPopup.h"

#include "platform/Platform.h"

#include <QCursor>
#include <QDialogButtonBox>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QStyle>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace pts {
namespace {

const QString kGold = QStringLiteral("#e0b050");
const QString kGoldSoft = QStringLiteral("#c89e48");
const QString kText = QStringLiteral("#e4e0d8");
const QString kSubText = QStringLiteral("#9a9186");
const QString kMuted = QStringLiteral("#7e776e");
const QString kWarn = QStringLiteral("#e09050");
const QString kErr = QStringLiteral("#e08060");
const QString kDivider = QStringLiteral("#2c2620");

constexpr int kPopupMinWidth = 300;
constexpr int kMaxNameHintWidth = 216;
constexpr int kMaxStatusHintWidth = 340;
constexpr int kWrapContentWidth = 344;

QFont sizedFont(const QFont& base, qreal deltaPt, bool bold = false, bool tabular = false)
{
    QFont f = base;
    const qreal pt = f.pointSizeF();
    if (pt > 0 && deltaPt != 0)
        f.setPointSizeF(std::max<qreal>(7.5, pt + deltaPt));
    if (bold)
        f.setBold(true);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    if (tabular)
        f.setFeature(QFont::Tag("tnum"), 1);
#else
    Q_UNUSED(tabular);
#endif
    return f;
}

QLabel* label(const QString& text, QWidget* parent, const QString& css = {})
{
    auto* l = new QLabel(text, parent);
    l->setAttribute(Qt::WA_TransparentForMouseEvents);
    if (!css.isEmpty())
        l->setStyleSheet(css);
    return l;
}

class ElidedLabel : public QLabel {
public:
    explicit ElidedLabel(const QString& text, int maxHintWidth, QWidget* parent = nullptr)
        : QLabel(text, parent), m_maxHintWidth(maxHintWidth)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setWordWrap(false);
    }

    QSize sizeHint() const override
    {
        QSize s = QLabel::sizeHint();
        if (m_maxHintWidth > 0 && s.width() > m_maxHintWidth)
            s.setWidth(m_maxHintWidth);
        return s;
    }

    QSize minimumSizeHint() const override
    {
        QSize s = QLabel::minimumSizeHint();
        s.setWidth(std::min(s.width(), 48));
        return s;
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const QRect cr = contentsRect();
        const QString elided = fontMetrics().elidedText(text(), Qt::ElideRight, cr.width());
        style()->drawItemText(&p, cr, alignment(), palette(), isEnabled(), elided, foregroundRole());
    }

private:
    int m_maxHintWidth = 0;
};

QFrame* divider(QWidget* parent)
{
    auto* line = new QFrame(parent);
    line->setFixedHeight(1);
    line->setStyleSheet(QStringLiteral("background:%1; border:none;").arg(kDivider));
    return line;
}

// adjustSize() 는 wordWrap QLabel 높이를 놓칠 수 있어, 줄바꿈이 필요할 때만 폭과 높이를 미리 잡음
void configureWrappedWidth(QLabel* lbl, int maxWidth)
{
    lbl->setWordWrap(true);
    lbl->ensurePolished();
    const int natural = lbl->fontMetrics().horizontalAdvance(lbl->text()) + 4;
    if (lbl->text().contains(QLatin1Char('\n')) || natural > maxWidth) {
        lbl->setFixedWidth(maxWidth);
        lbl->setMinimumHeight(lbl->heightForWidth(maxWidth));
    }
}

QString engineName(const OcrTrial& t)
{
    if (t.engine == QStringLiteral("paddle"))
        return QStringLiteral("PaddleOCR");
    if (t.lang == QStringLiteral("ko"))
        return QStringLiteral("Windows 한국어");
    if (t.lang == QStringLiteral("en"))
        return QStringLiteral("Windows 영어");
    return QStringLiteral("Windows");
}

} // namespace

RewardPopup::RewardPopup(QWidget* parent)
    : QFrame(parent, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool)
{
    setObjectName(QStringLiteral("rewardPopup"));
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_AlwaysShowToolTips);
    setMinimumWidth(kPopupMinWidth);
    setStyleSheet(QStringLiteral(
        "QFrame#rewardPopup{background:#181614; border:1px solid #5a4a30; border-radius:6px;}"
        "QLabel{color:#e4e0d8; background:transparent;}"
        "QFrame#rewardNotice{background:rgba(224,128,96,0.10); border:1px solid rgba(224,128,96,0.34); border-radius:4px;}"
        "QFrame#rewardNotice[noticeInfo=\"true\"]{background:rgba(224,176,80,0.09); border:1px solid rgba(224,176,80,0.34);}"
        "QFrame[rewardRow=\"true\"]{background:transparent; border:1px solid transparent; border-radius:4px;}"
        "QFrame[rewardRow=\"true\"]:hover{background:#29241e; border-color:#3d352a;}"
        "QFrame[rewardRow=\"true\"][rewardBest=\"true\"]{background:rgba(224,176,80,0.08); border-color:rgba(224,176,80,0.22);}"
        "QFrame[rewardRow=\"true\"][rewardBest=\"true\"]:hover{background:rgba(224,176,80,0.15); border-color:rgba(224,176,80,0.42);}"
        "QFrame#rewardDupBox{background:#201d19; border:1px solid #2d2720; border-radius:4px;}"
        "QToolButton{color:#cbc4b8; background:#25211d; border:1px solid #3d362d; border-radius:4px; padding:3px 9px;}"
        "QToolButton:hover{color:#f5f0e6; background:#2f2a24; border-color:#7a6440;}"
        "QToolButton:disabled{color:#5e5850; background:#1e1b18; border-color:#2b2722;}"
        "QToolButton#rewardCloseBtn{color:#8a8278; background:transparent; border:none; border-radius:4px; padding:0px;}"
        "QToolButton#rewardCloseBtn:hover{color:#f5f0e6; background:#2c2721;}"
        "QToolButton#rewardPaddleBtn{color:#f0c870; background:#2c2419; border:1px solid #8a6c3a; padding:3px 10px;}"
        "QToolButton#rewardPaddleBtn:hover{color:#fff0c8; background:#382e20; border-color:#b8904e;}"));
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(12, 10, 12, 10);
    outer->setSpacing(0);
    m_body = outer;
    m_clickTimer.setInterval(40);
    connect(&m_clickTimer, &QTimer::timeout, this, &RewardPopup::checkOutsideClick);
}

void RewardPopup::showView(const View& view, const QRect& anchor)
{
    m_anchor = anchor;
    rebuild(view);
    adjustSize();
    place(anchor);
    platform::setNoActivate(this, true);
    show();
    raise();
    m_mouseWasDown = platform::mouseButtonDown();
    m_clickTimer.start();
}

void RewardPopup::updateView(const View& view)
{
    if (!isVisible())
        return;
    rebuild(view);
    adjustSize();
    place(m_anchor);
}

void RewardPopup::rebuild(const View& view)
{
    if (m_content) {
        m_body->removeWidget(m_content);
        m_content->hide(); // 지워질 때까지 새 내용 밑에 겹쳐 보이지 않게
        m_content->deleteLater();
    }
    m_content = new QWidget(this);
    auto* v = new QVBoxLayout(m_content);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    m_hits.clear();

    const QFont baseFont = font();
    const QFont titleFont = sizedFont(baseFont, 0.5, true);
    const QFont metaFont = sizedFont(baseFont, -1.0);
    const QFont rowFont = sizedFont(baseFont, 0.0, false);
    const QFont rowBoldFont = sizedFont(baseFont, 0.0, true);
    const QFont numFont = sizedFont(baseFont, 0.0, false, true);
    const QFont numBoldFont = sizedFont(baseFont, 0.0, true, true);
    const QFont unitFont = sizedFont(baseFont, -0.5, false, true);
    const QFont badgeFont = sizedFont(baseFont, -1.5, true);

    // ---- 헤더: 제목 + 상태 요약 + 닫기
    auto* head = new QHBoxLayout;
    head->setContentsMargins(0, 0, 0, 0);
    head->setSpacing(8);
    auto* titleCol = new QVBoxLayout;
    titleCol->setContentsMargins(0, 0, 0, 0);
    titleCol->setSpacing(2);
    auto* titleLabel = label(view.title, m_content, QStringLiteral("color:%1;").arg(kGold));
    titleLabel->setFont(titleFont);
    titleCol->addWidget(titleLabel);
    if (!view.status.isEmpty()) {
        auto* statusLabel = new ElidedLabel(view.status, kMaxStatusHintWidth, m_content);
        statusLabel->setFont(metaFont);
        statusLabel->setStyleSheet(QStringLiteral("color:%1;").arg(kMuted));
        statusLabel->setAttribute(Qt::WA_TransparentForMouseEvents, false);
        statusLabel->setToolTip(view.status);
        titleCol->addWidget(statusLabel);
    }
    head->addLayout(titleCol, 1);

    auto* close = new QToolButton(m_content);
    close->setObjectName(QStringLiteral("rewardCloseBtn"));
    close->setText(QStringLiteral("✕"));
    close->setFixedSize(22, 22);
    close->setCursor(Qt::PointingHandCursor);
    close->setToolTip(QStringLiteral("닫기"));
    connect(close, &QToolButton::clicked, this, &QWidget::hide);
    head->addWidget(close, 0, Qt::AlignTop | Qt::AlignRight);
    v->addLayout(head);
    v->addSpacing(8);
    v->addWidget(divider(m_content));
    v->addSpacing(8);

    // 합계가 가장 큰 줄 강조 (고유 종류 줄은 최고가라 기대값이 아니므로 뺌)
    int best = -1;
    double bestTotal = 0;
    for (int i = 0; i < view.rows.size(); ++i) {
        const auto& r = view.rows[i];
        if (r.hit.unique)
            continue;
        const double total = r.unitDivine ? *r.unitDivine * r.hit.qty : 0;
        if (total > bestTotal) {
            bestTotal = total;
            best = i;
        }
    }

    // ---- 안내 / 경고 블록
    if (!view.notice.isEmpty()) {
        auto* noticeBox = new QFrame(m_content);
        noticeBox->setObjectName(QStringLiteral("rewardNotice"));
        if (view.busy)
            noticeBox->setProperty("noticeInfo", true);
        auto* nv = new QVBoxLayout(noticeBox);
        nv->setContentsMargins(10, 8, 10, 8);
        nv->setSpacing(7);
        const QString noticeColor = view.busy ? QStringLiteral("#e8c478") : QStringLiteral("#eba082");
        auto* notice = label(view.notice, noticeBox, QStringLiteral("color:%1;").arg(noticeColor));
        notice->setFont(rowFont);
        configureWrappedWidth(notice, kWrapContentWidth - 20);
        nv->addWidget(notice);
        if (view.offerPaddle) {
            auto* row = new QHBoxLayout;
            row->setContentsMargins(0, 0, 0, 0);
            auto* paddle = new QToolButton(noticeBox);
            paddle->setObjectName(QStringLiteral("rewardPaddleBtn"));
            paddle->setText(QStringLiteral("PaddleOCR 같이 쓰기"));
            paddle->setCursor(Qt::PointingHandCursor);
            paddle->setToolTip(QStringLiteral("글자 인식 엔진을 자동으로 바꿉니다: Windows로 못 맞추면 PaddleOCR로 한 번 더 읽습니다.\n"
                                              "PaddleOCR은 Windows 언어 설치 없이 프로그램 안에서 읽고, 처음 한 번 모델(약 18MB)을 받습니다.\n"
                                              "설정 > 글자 인식 엔진에서 다시 바꿀 수 있습니다."));
            connect(paddle, &QToolButton::clicked, this, &RewardPopup::usePaddleRequested);
            row->addWidget(paddle);
            row->addStretch();
            nv->addLayout(row);
        }
        v->addWidget(noticeBox);
        if (!view.rows.isEmpty() || !view.unmatched.isEmpty())
            v->addSpacing(7);
    } else if (view.rows.isEmpty()) {
        auto* empty = label(QStringLiteral("목록에서 아는 아이템 이름을 못 찾았습니다."), m_content,
                            QStringLiteral("color:%1; padding:4px 2px;").arg(kErr));
        empty->setFont(rowFont);
        v->addWidget(empty);
        if (!view.unmatched.isEmpty())
            v->addSpacing(6);
    }

    // ---- 매칭된 보상 행: 열 폭(수량 | 이름 | 단가 | 합계)을 행 간 정렬
    struct RowDisplay {
        QString qtyText;
        QString unitText;
        QString totalText;
        bool hasPrice = false;
        bool lowConf = false;
        bool isBest = false;
    };
    QVector<RowDisplay> displays;
    displays.reserve(view.rows.size());
    bool hasUnitCol = false;
    int qtyColWidth = QFontMetrics(numFont).horizontalAdvance(QStringLiteral("9×")) + 2;
    int unitColWidth = 0;
    int totalColWidth = 0;

    for (int i = 0; i < view.rows.size(); ++i) {
        const Row& r = view.rows[i];
        RowDisplay d;
        d.isBest = (i == best);
        d.lowConf = reward::isLowConfidence(r.hit);
        d.hasPrice = r.unitDivine.has_value();
        d.qtyText = QStringLiteral("%1×").arg(r.hit.qty);
        if (r.unitDivine) {
            d.totalText = reward::formatPrice(*r.unitDivine * r.hit.qty, view.exaltedPerDivine);
            if (r.hit.unique)
                d.totalText = QStringLiteral("최대 ") + d.totalText;
            if (r.hit.qty > 1) {
                d.unitText = QStringLiteral("%1/개").arg(reward::formatPrice(*r.unitDivine, view.exaltedPerDivine));
                hasUnitCol = true;
            }
        } else if (r.hit.gem != RewardGem::None) {
            d.totalText = QStringLiteral("클릭 조회");
        } else {
            d.totalText = view.loading ? QStringLiteral("…")
                                       : (view.priceFailed ? QStringLiteral("조회 실패") : QStringLiteral("시세 없음"));
        }
        const QFont& priceFont = d.isBest ? numBoldFont : numFont;
        qtyColWidth = std::max(qtyColWidth, QFontMetrics(numFont).horizontalAdvance(d.qtyText) + 2);
        if (!d.unitText.isEmpty())
            unitColWidth = std::max(unitColWidth, QFontMetrics(unitFont).horizontalAdvance(d.unitText) + 2);
        totalColWidth = std::max(totalColWidth, QFontMetrics(priceFont).horizontalAdvance(d.totalText) + 2);
        displays.push_back(d);
    }

    struct DupGroup {
        QString id;
        QString name;
        int count = 0;
        int qty = 0;
        bool anyPartial = false;
        std::optional<double> unitDivine;
    };
    QVector<DupGroup> dups;

    if (!view.rows.isEmpty()) {
        auto* rowsLayout = new QVBoxLayout;
        rowsLayout->setContentsMargins(0, 0, 0, 0);
        rowsLayout->setSpacing(2);

        for (int i = 0; i < view.rows.size(); ++i) {
            const Row& r = view.rows[i];
            const RowDisplay& d = displays[i];
            QString confNote;
            if (r.hit.partial) {
                confNote = QStringLiteral("\n(이름 일부만 맞음: %1 시세로 표시 · 오인식 확인)").arg(r.hit.name);
            } else if (r.hit.score < 1.0) {
                confNote = QStringLiteral("\n(유사도 %1%%2)")
                               .arg(qRound(r.hit.score * 100))
                               .arg(d.lowConf ? QStringLiteral(" · 오인식 가능") : QString());
            }

            auto* row = new QFrame(m_content);
            row->setProperty("rewardRow", true);
            if (d.isBest)
                row->setProperty("rewardBest", true);
            row->setProperty("rewardIndex", i);
            row->setCursor(Qt::PointingHandCursor);
            const QString searchTip = r.hit.unique && !r.bestName.isEmpty()
                                          ? QStringLiteral("클릭: 거래소 검색 (%1)\n드롭 제한·모루 강화본·매물 5개 미만 제외 최고가")
                                                .arg(r.bestName)
                                          : QStringLiteral("클릭: 거래소 검색");
            row->setToolTip(QStringLiteral("%1\nOCR: %2%3").arg(searchTip, r.hit.raw, confNote));
            row->installEventFilter(this);

            auto* h = new QHBoxLayout(row);
            h->setContentsMargins(6, 5, 6, 5);
            h->setSpacing(0);

            // 수량 열
            const QString qtyColor = d.isBest ? kGoldSoft : (r.hit.qty > 1 ? QStringLiteral("#bdb4a6") : kMuted);
            auto* qtyLabel = label(d.qtyText, row, QStringLiteral("color:%1;").arg(qtyColor));
            qtyLabel->setFont(numFont);
            qtyLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            qtyLabel->setFixedWidth(qtyColWidth);
            h->addWidget(qtyLabel);
            h->addSpacing(8);

            // 이름 열 (+ 낮은 신뢰도 표시)
            auto* nameWrap = new QHBoxLayout;
            nameWrap->setContentsMargins(0, 0, 0, 0);
            nameWrap->setSpacing(5);

            const QString rowColor = d.isBest ? kGold : kText;
            const QString nameColor = d.lowConf ? kWarn : rowColor;
            const QFont& nameFont = d.isBest ? rowBoldFont : rowFont;
            const QString name = r.hit.gemLevel > 0
                                     ? QStringLiteral("%1 (%2레벨)").arg(r.hit.name).arg(r.hit.gemLevel)
                                     : r.hit.name;
            auto* nameLabel = new ElidedLabel(name, kMaxNameHintWidth, row);
            nameLabel->setObjectName(QStringLiteral("rewardRowName"));
            nameLabel->setFont(nameFont);
            nameLabel->setStyleSheet(QStringLiteral("color:%1;").arg(nameColor));
            const int naturalNameW = QFontMetrics(nameFont).horizontalAdvance(name) + 4;
            nameLabel->setMaximumWidth(naturalNameW);
            nameLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
            nameWrap->addWidget(nameLabel, 100);

            if (!r.bestName.isEmpty()) {
                const QString bestText = QStringLiteral("최고 %1").arg(r.bestName);
                auto* bestLabel = new ElidedLabel(bestText, kMaxNameHintWidth, row);
                bestLabel->setObjectName(QStringLiteral("rewardRowBest"));
                bestLabel->setFont(unitFont);
                bestLabel->setStyleSheet(QStringLiteral("color:%1;").arg(kSubText));
                bestLabel->setMaximumWidth(QFontMetrics(unitFont).horizontalAdvance(bestText) + 4);
                bestLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
                nameWrap->addWidget(bestLabel, 60, Qt::AlignVCenter);
            }

            if (d.lowConf) {
                auto* badge = label(r.hit.partial ? QStringLiteral("≈") : QStringLiteral("?"), row,
                                    QStringLiteral("color:%1; background:rgba(224,144,80,0.12); "
                                                   "border:1px solid rgba(224,144,80,0.30); border-radius:3px; padding:0px 3px;")
                                        .arg(kWarn));
                badge->setFont(badgeFont);
                badge->setAlignment(Qt::AlignCenter);
                badge->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
                nameWrap->addWidget(badge, 0, Qt::AlignVCenter);
            }
            nameWrap->addStretch(1);
            h->addLayout(nameWrap, 1);
            h->addSpacing(12);

            // 단가 열 (수량 2개 이상인 시세 행이 있을 때만)
            if (hasUnitCol) {
                const QString unitColor = d.isBest ? kGoldSoft : kSubText;
                auto* unitLabel = label(d.unitText, row, QStringLiteral("color:%1;").arg(unitColor));
                unitLabel->setFont(unitFont);
                unitLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
                unitLabel->setFixedWidth(unitColWidth);
                h->addWidget(unitLabel);
                h->addSpacing(10);
            }

            // 합계(대표 가격) 열
            const QString totalColor = d.hasPrice ? rowColor : (view.priceFailed && !view.loading ? kErr : kMuted);
            auto* totalLabel = label(d.totalText, row, QStringLiteral("color:%1;").arg(totalColor));
            totalLabel->setFont(d.isBest ? numBoldFont : numFont);
            totalLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            totalLabel->setFixedWidth(totalColWidth);
            h->addWidget(totalLabel);

            rowsLayout->addWidget(row);
            m_hits.push_back(r.hit);

            if (!r.hit.id.isEmpty() && !r.hit.unique) { // 고유 종류 줄은 최고가라 합산 안 함
                auto it = std::find_if(dups.begin(), dups.end(), [&](const DupGroup& g) { return g.id == r.hit.id; });
                if (it == dups.end()) {
                    dups.push_back({r.hit.id, r.hit.name, 1, r.hit.qty, r.hit.partial, r.unitDivine});
                } else {
                    ++it->count;
                    it->qty += r.hit.qty;
                    it->anyPartial = it->anyPartial || r.hit.partial;
                    if (!it->unitDivine && r.unitDivine)
                        it->unitDivine = r.unitDivine;
                }
            }
        }
        v->addLayout(rowsLayout);
    }

    // ---- 중복 합산
    QStringList dupTexts;
    for (const DupGroup& d : dups) {
        if (d.count < 2)
            continue;
        QString item = QStringLiteral("%1%2 ×%3").arg(d.anyPartial ? QStringLiteral("≈ ") : QString(), d.name).arg(d.qty);
        if (d.unitDivine)
            item += QStringLiteral(" = %1").arg(reward::formatPrice(*d.unitDivine * d.qty, view.exaltedPerDivine));
        dupTexts << item;
    }
    if (!dupTexts.isEmpty()) {
        v->addSpacing(6);
        auto* dupBox = new QFrame(m_content);
        dupBox->setObjectName(QStringLiteral("rewardDupBox"));
        auto* dl = new QHBoxLayout(dupBox);
        dl->setContentsMargins(8, 5, 8, 5);
        auto* dupLabel = label(QStringLiteral("중복 합산: %1").arg(dupTexts.join(QStringLiteral(" · "))), dupBox,
                               QStringLiteral("color:#bfb5a4;"));
        dupLabel->setObjectName(QStringLiteral("rewardDupSummary"));
        dupLabel->setFont(metaFont);
        configureWrappedWidth(dupLabel, kWrapContentWidth - 16);
        dl->addWidget(dupLabel);
        v->addWidget(dupBox);
    }

    // ---- 못 맞춘 줄 (보조 정보로 톤 다운)
    if (!view.unmatched.isEmpty()) {
        v->addSpacing(7);
        const QStringList shown = view.unmatched.mid(0, 3);
        auto* miss = label(QStringLiteral("못 맞춘 줄 · %1%2")
                               .arg(shown.join(QStringLiteral(" / ")),
                                    view.unmatched.size() > 3 ? QStringLiteral(" …") : QString()),
                           m_content, QStringLiteral("color:%1;").arg(kMuted));
        miss->setFont(metaFont);
        miss->setAttribute(Qt::WA_TransparentForMouseEvents, false);
        miss->setToolTip(view.unmatched.join(QLatin1Char('\n')));
        configureWrappedWidth(miss, kWrapContentWidth);
        v->addWidget(miss);
    }

    // ---- 하단 액션 바
    v->addSpacing(8);
    v->addWidget(divider(m_content));
    v->addSpacing(7);

    auto* foot = new QHBoxLayout;
    foot->setContentsMargins(0, 0, 0, 0);
    foot->setSpacing(6);
    if (!view.rows.isEmpty()) {
        auto* hint = label(QStringLiteral("항목 클릭: 거래소 검색"), m_content, QStringLiteral("color:#6b645c;"));
        hint->setFont(metaFont);
        foot->addWidget(hint);
    }
    foot->addStretch();
    auto* reselect = new QToolButton(m_content);
    reselect->setText(QStringLiteral("영역 재지정"));
    reselect->setFont(metaFont);
    reselect->setCursor(Qt::PointingHandCursor);
    reselect->setEnabled(!view.busy);
    reselect->setToolTip(view.busy ? QStringLiteral("인식 또는 모델 다운로드가 끝난 뒤 사용할 수 있습니다.")
                                   : QStringLiteral("스캔할 영역을 다시 드래그합니다 (게임 창 기준으로 저장)."));
    connect(reselect, &QToolButton::clicked, this, &RewardPopup::reselectRequested);
    foot->addWidget(reselect);
    auto* compare = new QToolButton(m_content);
    compare->setText(QStringLiteral("OCR 비교"));
    compare->setFont(metaFont);
    compare->setCursor(Qt::PointingHandCursor);
    compare->setEnabled(!view.busy);
    compare->setToolTip(view.busy ? QStringLiteral("인식 또는 모델 다운로드가 끝난 뒤 사용할 수 있습니다.")
                                  : QStringLiteral("같은 캡처를 엔진·언어·배율·전처리 조합마다 인식해서 속도와 결과를 비교합니다."));
    connect(compare, &QToolButton::clicked, this, &RewardPopup::compareRequested);
    foot->addWidget(compare);
    v->addLayout(foot);

    m_body->addWidget(m_content);
}

void RewardPopup::place(const QRect& anchor)
{
    QScreen* screen = QGuiApplication::screenAt(anchor.center());
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    const QRect avail = screen ? screen->availableGeometry() : QRect(0, 0, 1920, 1080);
    const QSize s = sizeHint().expandedTo(minimumSizeHint());
    int x = anchor.right() + 10;
    if (x + s.width() > avail.right())
        x = anchor.left() - 10 - s.width();
    x = std::clamp(x, avail.left(), std::max(avail.left(), avail.right() - s.width()));
    const int y = std::clamp(anchor.top(), avail.top(), std::max(avail.top(), avail.bottom() - s.height()));
    move(x, y);
}

bool RewardPopup::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::MouseButtonPress && watched->property("rewardIndex").isValid())
        return true; // 눌림을 줄이 받아야 뗌도 줄로 옴
    if (event->type() == QEvent::MouseButtonRelease) {
        auto* me = static_cast<QMouseEvent*>(event);
        const QVariant idx = watched->property("rewardIndex");
        if (me->button() == Qt::LeftButton && idx.isValid()) {
            const int i = idx.toInt();
            if (i >= 0 && i < m_hits.size()) {
                const RewardHit hit = m_hits[i];
                hide();
                emit searchRequested(hit);
                return true;
            }
        }
    }
    return QFrame::eventFilter(watched, event);
}

void RewardPopup::checkOutsideClick()
{
    if (!isVisible()) {
        m_clickTimer.stop();
        return;
    }
    const bool down = platform::mouseButtonDown();
    if (down && !m_mouseWasDown && !frameGeometry().contains(QCursor::pos()))
        hide();
    m_mouseWasDown = down;
}

// ---------------------------------------------------------------------------

OcrCompareDialog::OcrCompareDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(QStringLiteral("OCR 비교"));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(900, 520);
    auto* v = new QVBoxLayout(this);
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    v->addWidget(m_status);
    m_table = new QTableWidget(0, 6, this);
    m_table->setHorizontalHeaderLabels({QStringLiteral("엔진"), QStringLiteral("배율"), QStringLiteral("전처리"),
                                        QStringLiteral("ms"), QStringLiteral("맞춤"), QStringLiteral("결과 (못 맞춘 줄은 [ ])")});
    m_table->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Stretch);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->setVisible(false);
    m_table->setWordWrap(true);
    v->addWidget(m_table, 1);
    auto* buttons = new QDialogButtonBox(this);
    auto* apply = buttons->addButton(QStringLiteral("이 설정 사용"), QDialogButtonBox::AcceptRole);
    buttons->addButton(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(apply, &QPushButton::clicked, this, [this] {
        const int row = m_table->currentRow();
        if (row < 0 || row >= m_entries.size())
            return;
        const OcrTrial& t = m_entries[row].trial;
        emit applyRequested(t.engine, t.lang, t.scale, t.preprocess);
        accept();
    });
    connect(m_table, &QTableWidget::cellDoubleClicked, apply, &QPushButton::click);
    v->addWidget(buttons);
}

void OcrCompareDialog::setRunning(const QString& message)
{
    m_entries.clear();
    m_table->setRowCount(0);
    m_status->setText(message);
}

void OcrCompareDialog::setEntries(const QVector<Entry>& entries)
{
    m_entries = entries;
    m_table->setRowCount(entries.size());
    int bestRow = -1;
    for (int i = 0; i < entries.size(); ++i) {
        const Entry& e = entries[i];
        const OcrTrial& t = e.trial;
        QStringList parts;
        for (const RewardHit& h : e.hits)
            parts << (h.qty > 1 ? QStringLiteral("%1 ×%2").arg(h.name).arg(h.qty) : h.name);
        for (const QString& u : e.unmatched)
            parts << QStringLiteral("[%1]").arg(u);
        const QString result = t.ok ? parts.join(QStringLiteral(", ")) : QStringLiteral("실패: %1").arg(t.error);
        const QStringList cells{engineName(t) + (t.usedLang.isEmpty() || t.engine == QStringLiteral("paddle")
                                                     ? QString()
                                                     : QStringLiteral(" (%1)").arg(t.usedLang)),
                                QStringLiteral("%1x").arg(t.scale), reward::preprocessName(t.preprocess),
                                t.ok ? QString::number(qRound(t.ms)) : QStringLiteral("-"),
                                QString::number(e.hits.size()), result};
        for (int c = 0; c < cells.size(); ++c) {
            auto* item = new QTableWidgetItem(cells[c]);
            if (c == 5) {
                QStringList raw;
                for (const OcrLine& l : t.lines)
                    raw << l.text;
                item->setToolTip(raw.join(QLatin1Char('\n')));
            }
            m_table->setItem(i, c, item);
        }
        // 많이 맞추고(확실한 매칭 우선), 못 맞춘 줄이 적고, 같으면 빠른 것
        auto confidentCount = [](const QVector<RewardHit>& hs) {
            int n = 0;
            for (const RewardHit& h : hs)
                n += reward::isLowConfidence(h) ? 0 : 1;
            return n;
        };
        auto better = [&](int a, int b) {
            if (entries[a].hits.size() != entries[b].hits.size())
                return entries[a].hits.size() > entries[b].hits.size();
            const int ca = confidentCount(entries[a].hits), cb = confidentCount(entries[b].hits);
            if (ca != cb)
                return ca > cb;
            if (entries[a].unmatched.size() != entries[b].unmatched.size())
                return entries[a].unmatched.size() < entries[b].unmatched.size();
            return entries[a].trial.ms < entries[b].trial.ms;
        };
        if (t.ok && (bestRow < 0 || better(i, bestRow)))
            bestRow = i;
    }
    m_table->resizeColumnsToContents();
    m_table->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Stretch);
    m_table->resizeRowsToContents();
    if (bestRow >= 0) {
        m_table->selectRow(bestRow);
        for (int c = 0; c < m_table->columnCount(); ++c)
            m_table->item(bestRow, c)->setForeground(QColor(0xe0, 0xb0, 0x50));
    }
    m_status->setText(QStringLiteral("%1가지 조합. 금색 = 가장 많이 맞추고 빠른 조합. 결과 칸에 마우스를 올리면 OCR 원문이 보입니다. "
                                     "줄을 고르고 \"이 설정 사용\"을 누르면 저장합니다.")
                          .arg(entries.size()));
}

} // namespace pts
