// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/RewardPopup.h"

#include "platform/Platform.h"

#include <QCursor>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QScreen>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace pts {
namespace {

const QString kGold = QStringLiteral("#e0b050");
const QString kWarn = QStringLiteral("#e09050");

QLabel* label(const QString& text, QWidget* parent, const QString& css = {})
{
    auto* l = new QLabel(text, parent);
    l->setAttribute(Qt::WA_TransparentForMouseEvents);
    if (!css.isEmpty())
        l->setStyleSheet(css);
    return l;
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
    setStyleSheet(QStringLiteral(
        "QFrame#rewardPopup{background:#1a1816; border:1px solid #5a4a30; border-radius:4px;}"
        "QLabel{color:#ddd; background:transparent;}"
        "QFrame[rewardRow=\"true\"]{background:transparent; border-radius:3px;}"
        "QFrame[rewardRow=\"true\"]:hover{background:#2c2722;}"
        "QToolButton{color:#bbb; background:#26221e; border:1px solid #3a342c; border-radius:3px; padding:2px 6px;}"
        "QToolButton:hover{color:#fff; border-color:#7a6440;}"
        "QToolButton:disabled{color:#666; border-color:#2a2620;}"));
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(8, 6, 8, 6);
    outer->setSpacing(4);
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
    v->setSpacing(3);
    m_hits.clear();

    auto* head = new QHBoxLayout;
    head->addWidget(label(view.title, m_content, QStringLiteral("color:%1; font-weight:bold;").arg(kGold)));
    head->addStretch();
    auto* close = new QToolButton(m_content);
    close->setText(QStringLiteral("✕"));
    close->setToolTip(QStringLiteral("닫기"));
    connect(close, &QToolButton::clicked, this, &QWidget::hide);
    head->addWidget(close);
    v->addLayout(head);

    // 합계가 가장 큰 줄 강조
    int best = -1;
    double bestTotal = 0;
    for (int i = 0; i < view.rows.size(); ++i) {
        const auto& r = view.rows[i];
        const double total = r.unitDivine ? *r.unitDivine * r.hit.qty : 0;
        if (total > bestTotal) {
            bestTotal = total;
            best = i;
        }
    }

    if (!view.notice.isEmpty()) {
        auto* notice = label(view.notice, m_content, QStringLiteral("color:#e08060;"));
        notice->setWordWrap(true);
        // 창 크기(adjustSize)는 줄바꿈 높이를 못 따라가서 너비를 고정하고 높이를 미리 잡음
        notice->ensurePolished();
        notice->setFixedWidth(340);
        notice->setMinimumHeight(notice->heightForWidth(340));
        v->addWidget(notice);
        if (view.offerPaddle) {
            auto* row = new QHBoxLayout;
            auto* paddle = new QToolButton(m_content);
            paddle->setText(QStringLiteral("PaddleOCR 같이 쓰기"));
            paddle->setToolTip(QStringLiteral("글자 인식 엔진을 자동으로 바꿉니다: Windows로 못 맞추면 PaddleOCR로 한 번 더 읽습니다.\n"
                                              "PaddleOCR은 Windows 언어 설치 없이 프로그램 안에서 읽고, 처음 한 번 모델(약 18MB)을 받습니다.\n"
                                              "설정 > 글자 인식 엔진에서 다시 바꿀 수 있습니다."));
            connect(paddle, &QToolButton::clicked, this, &RewardPopup::usePaddleRequested);
            row->addWidget(paddle);
            row->addStretch();
            v->addLayout(row);
        }
    } else if (view.rows.isEmpty()) {
        v->addWidget(label(QStringLiteral("목록에서 아는 아이템 이름을 못 찾았습니다."), m_content,
                           QStringLiteral("color:#e08060;")));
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

    for (int i = 0; i < view.rows.size(); ++i) {
        const Row& r = view.rows[i];
        const bool lowConf = reward::isLowConfidence(r.hit);
        QString confNote;
        if (r.hit.partial) {
            confNote = QStringLiteral("\n(이름 일부만 맞음: %1 시세로 표시 · 오인식 확인)").arg(r.hit.name);
        } else if (r.hit.score < 1.0) {
            confNote = QStringLiteral("\n(유사도 %1%%2)")
                           .arg(qRound(r.hit.score * 100))
                           .arg(lowConf ? QStringLiteral(" · 오인식 가능") : QString());
        }
        auto* row = new QFrame(m_content);
        row->setProperty("rewardRow", true);
        row->setProperty("rewardIndex", i);
        row->setCursor(Qt::PointingHandCursor);
        row->setToolTip(QStringLiteral("클릭: 거래소 검색\nOCR: %1%2").arg(r.hit.raw, confNote));
        row->installEventFilter(this);
        auto* g = new QGridLayout(row);
        g->setContentsMargins(4, 2, 4, 2);
        g->setHorizontalSpacing(12);
        const QString color = i == best ? kGold : QStringLiteral("#ddd");
        const QString nameColor = lowConf ? kWarn : color;
        const QString weight = i == best ? QStringLiteral("font-weight:bold;") : QString();
        QString name = r.hit.partial ? QStringLiteral("≈ %1").arg(r.hit.name) : r.hit.name; // 이름 일부만 맞음: 대략값
        if (r.hit.qty > 1)
            name += QStringLiteral(" ×%1").arg(r.hit.qty);
        auto* nameLabel = label(name, row, QStringLiteral("color:%1;%2").arg(nameColor, weight));
        nameLabel->setObjectName(QStringLiteral("rewardRowName"));
        g->addWidget(nameLabel, 0, 0);
        QString unit, total;
        if (r.unitDivine) {
            unit = reward::formatPrice(*r.unitDivine, view.exaltedPerDivine);
            total = r.hit.qty > 1 ? reward::formatPrice(*r.unitDivine * r.hit.qty, view.exaltedPerDivine) : QString();
        } else {
            unit = view.loading ? QStringLiteral("…") : (view.priceFailed ? QStringLiteral("조회 실패") : QStringLiteral("시세 없음"));
        }
        const QString unitColor = r.unitDivine ? color : (view.priceFailed && !view.loading ? QStringLiteral("#e08060")
                                                                                            : QStringLiteral("#888"));
        auto* unitLabel = label(unit, row, QStringLiteral("color:%1;%2").arg(unitColor, weight));
        unitLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        g->addWidget(unitLabel, 0, 1);
        if (!total.isEmpty()) {
            auto* totalLabel = label(QStringLiteral("= %1").arg(total), row, QStringLiteral("color:%1;%2").arg(color, weight));
            totalLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            g->addWidget(totalLabel, 0, 2);
        }
        g->setColumnStretch(0, 1);
        v->addWidget(row);
        m_hits.push_back(r.hit);

        if (!r.hit.id.isEmpty()) {
            auto it = std::find_if(dups.begin(), dups.end(), [&](const DupGroup& d) { return d.id == r.hit.id; });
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
        auto* dupLabel = label(QStringLiteral("중복 합산: %1").arg(dupTexts.join(QStringLiteral(" · "))), m_content,
                               QStringLiteral("color:#b8b0a0;"));
        dupLabel->setObjectName(QStringLiteral("rewardDupSummary"));
        dupLabel->setWordWrap(true);
        dupLabel->setMaximumWidth(360);
        v->addWidget(dupLabel);
    }

    if (!view.unmatched.isEmpty()) {
        const QStringList shown = view.unmatched.mid(0, 3);
        auto* miss = label(QStringLiteral("못 맞춘 줄: %1%2")
                               .arg(shown.join(QStringLiteral(" / ")),
                                    view.unmatched.size() > 3 ? QStringLiteral(" …") : QString()),
                           m_content, QStringLiteral("color:#888;"));
        miss->setAttribute(Qt::WA_TransparentForMouseEvents, false);
        miss->setToolTip(view.unmatched.join(QLatin1Char('\n')));
        miss->setWordWrap(true);
        miss->setMaximumWidth(360);
        v->addWidget(miss);
    }

    auto* foot = new QHBoxLayout;
    foot->addWidget(label(view.status, m_content, QStringLiteral("color:#888;")));
    foot->addStretch();
    auto* reselect = new QToolButton(m_content);
    reselect->setText(QStringLiteral("영역 다시"));
    reselect->setEnabled(!view.busy);
    reselect->setToolTip(view.busy ? QStringLiteral("인식 또는 모델 다운로드가 끝난 뒤 사용할 수 있습니다.")
                                   : QStringLiteral("스캔할 영역을 다시 드래그합니다 (게임 창 기준으로 저장)."));
    connect(reselect, &QToolButton::clicked, this, &RewardPopup::reselectRequested);
    foot->addWidget(reselect);
    auto* compare = new QToolButton(m_content);
    compare->setText(QStringLiteral("OCR 비교"));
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
