// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/RewardScan.h"

#include "core/Config.h"
#include "core/TradeDb.h"
#include "net/NinjaPrices.h"
#include "ocr/OcrPrep.h"
#include "platform/Platform.h"
#include "ui/RegionSelector.h"
#include "ui/RewardPopup.h"

#include <QCursor>
#include <QDebug>
#include <QDir>
#include <QGuiApplication>
#include <QPixmap>
#include <QScreen>
#include <QSet>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <array>
#include <memory>

namespace pts {
namespace {

// 작업 스레드에서 실행 (Windows OCR 은 블로킹으로 기다림)
OcrTrial runTrial(const QImage& crop, const QString& lang, const QString& tag, int scale, int preprocess, int maxDim)
{
    OcrTrial t;
    t.lang = lang;
    t.preprocess = preprocess;
    int s = std::max(1, scale);
    while (s > 1 && maxDim > 0 && (crop.width() * s > maxDim || crop.height() * s > maxDim))
        --s;
    t.scale = s;
    const platform::OcrOutput out = platform::recognizeText(ocr::prepare(crop, s, preprocess), tag);
    t.ok = out.ok;
    t.error = out.error;
    t.usedLang = out.lang;
    t.ms = out.ms;
    for (OcrLine l : out.lines) {
        l.box = QRectF(l.box.x() / s, l.box.y() / s, l.box.width() / s, l.box.height() / s);
        t.lines.push_back(l);
    }
    return t;
}

template <class Result, class Work, class Done>
void runInThread(QObject* context, Work work, Done done)
{
    auto result = std::make_shared<Result>();
    QThread* thread = QThread::create([result, work]() { *result = work(); });
    QObject::connect(thread, &QThread::finished, context, [result, done]() { done(*result); });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

QStringList lineTexts(const QVector<OcrLine>& lines)
{
    QStringList out;
    for (const OcrLine& l : lines)
        out << l.text;
    return out;
}

} // namespace

RewardScan::RewardScan(Deps deps, QObject* parent) : QObject(parent), m_d(std::move(deps)), m_popup(new RewardPopup)
{
    connect(m_popup, &RewardPopup::searchRequested, this, [this](const RewardHit& hit) {
        if (m_d.search)
            m_d.search(hit);
    });
    connect(m_popup, &RewardPopup::reselectRequested, this, &RewardScan::reselect);
    connect(m_popup, &RewardPopup::compareRequested, this, &RewardScan::compare);
    if (m_d.ninja)
        connect(m_d.ninja, &NinjaPrices::updated, this, [this] {
            if (m_popup->isVisible())
                showResult();
        });
}

RewardScan::~RewardScan()
{
    delete m_popup;
    if (m_selector)
        m_selector->deleteLater();
    if (m_compare)
        m_compare->deleteLater();
}

QString RewardScan::league() const
{
    return m_d.cfg->leagueFor(Game::Poe2);
}

QString RewardScan::resolveLang(const QString& want) const
{
    for (const QString& tag : platform::ocrLanguages()) {
        const QString t = tag.toLower();
        if (t == want || t.startsWith(want + QLatin1Char('-')))
            return tag;
    }
    return {};
}

bool RewardScan::grab(Shot* shot)
{
    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (!screen)
        return false;
    const QPixmap pm = screen->grabWindow(0);
    if (pm.isNull() || screen->geometry().width() <= 0) {
        m_d.notify(QStringLiteral("화면을 캡처하지 못했습니다."));
        return false;
    }
    shot->image = pm.toImage();
    shot->origin = screen->geometry().topLeft();
    shot->ratio = static_cast<double>(shot->image.width()) / screen->geometry().width();
    const QRect client = platform::gameClientOnCursorMonitor();
    shot->client = client.isEmpty() ? shot->image.rect() : client;
    return true;
}

void RewardScan::trigger()
{
    if (m_busy || m_selector)
        return;
    auto start = [this] {
        Shot shot;
        if (!grab(&shot))
            return;
        if (const auto& region = m_d.cfg->ocrRegion) {
            const QRect r = reward::fromClientUnits(*region, shot.client).intersected(shot.image.rect());
            if (r.width() >= 12 && r.height() >= 12) {
                scan(shot, r);
                return;
            }
        }
        select(shot);
    };
    if (m_popup->isVisible()) {
        m_popup->hide(); // 결과 창이 캡처에 찍히지 않게 사라진 뒤 캡처
        QTimer::singleShot(150, this, start);
    } else {
        start();
    }
}

void RewardScan::reselect()
{
    if (m_busy || m_selector)
        return;
    QTimer::singleShot(150, this, [this] {
        Shot shot;
        if (grab(&shot))
            select(shot);
    });
}

void RewardScan::select(const Shot& shot)
{
    QScreen* screen = QGuiApplication::screenAt(shot.origin + QPoint(1, 1));
    auto* sel = new RegionSelector(screen, shot.image,
                                   QStringLiteral("보상 이름이 보이는 영역을 드래그하세요 (게임 창 기준으로 저장, 다음부터 바로 스캔) · "
                                                  "Esc / 오른쪽 클릭 = 취소"));
    m_selector = sel;
    connect(sel, &RegionSelector::selected, this, [this, shot](const QRect& r) {
        m_d.cfg->ocrRegion = reward::toClientUnits(r, shot.client);
        if (m_d.saveConfig)
            m_d.saveConfig();
        platform::focusGame();
        scan(shot, r);
    });
    connect(sel, &RegionSelector::canceled, this, [] { platform::focusGame(); });
    sel->show();
    platform::activateWindow(sel);
}

void RewardScan::scan(const Shot& shot, const QRect& r)
{
    m_crop = shot.image.copy(r);
    const double k = shot.ratio > 0 ? shot.ratio : 1.0;
    m_anchor = QRect(shot.origin + QPoint(qRound(r.x() / k), qRound(r.y() / k)),
                     QSize(qRound(r.width() / k), qRound(r.height() / k)));
    // 인식이 이상할 때 확인/공유용 (덮어씀)
    const QString dir = m_d.dataDir + QStringLiteral("/ocr");
    if (QDir().mkpath(dir))
        m_crop.save(dir + QStringLiteral("/last.png"));
    recognize(0);
}

void RewardScan::recognize(int attempt)
{
    const QString mode = m_d.cfg->ocrLang;
    QString want = mode == QStringLiteral("auto") ? (attempt == 0 ? QStringLiteral("ko") : QStringLiteral("en")) : mode;
    QString tag = resolveLang(want);
    if (tag.isEmpty() && mode == QStringLiteral("auto") && attempt == 0) {
        static bool warned = false;
        if (!warned && !resolveLang(QStringLiteral("en")).isEmpty()) {
            warned = true;
            m_d.notify(QStringLiteral("한국어 OCR 이 설치돼 있지 않아 영어로 인식합니다. Windows 설정 > 시간 및 언어 > 언어 및 지역 > "
                                      "한국어 > 언어 옵션에서 \"광학 문자 인식\"을 설치하면 한국어 클라이언트도 읽습니다."));
        }
        attempt = 1;
        want = QStringLiteral("en");
        tag = resolveLang(want);
    }
    if (tag.isEmpty()) {
        const QStringList installed = platform::ocrLanguages();
        m_d.notify(installed.isEmpty()
                       ? QStringLiteral("설치된 OCR 언어가 없습니다. Windows 설정 > 시간 및 언어 > 언어 및 지역에서 "
                                        "한국어/영어 언어 옵션의 \"광학 문자 인식\"을 설치해 주세요.")
                       : QStringLiteral("%1 OCR 언어가 없습니다 (설치됨: %2).")
                             .arg(want, installed.join(QStringLiteral(", "))));
        return;
    }
    m_busy = true;
    const QImage crop = m_crop;
    const int scale = m_d.cfg->ocrScale;
    const int prep = m_d.cfg->ocrPreprocess;
    const int maxDim = platform::ocrMaxImageDimension();
    runInThread<OcrTrial>(
        this, [crop, want, tag, scale, prep, maxDim] { return runTrial(crop, want, tag, scale, prep, maxDim); },
        [this, attempt](const OcrTrial& t) { onRecognized(t, attempt); });
}

void RewardScan::onRecognized(const OcrTrial& t, int attempt)
{
    m_busy = false;
    if (!t.ok) {
        qWarning().noquote() << "reward ocr failed:" << t.error;
        m_d.notify(QStringLiteral("글자 인식 실패: %1").arg(t.error));
        return;
    }
    const GameDb* db = m_d.db ? m_d.db() : nullptr;
    QStringList unmatched;
    const QVector<RewardHit> hits = db ? reward::match(t.lines, *db, &unmatched) : QVector<RewardHit>{};
    qInfo().noquote() << "reward ocr" << t.usedLang << QStringLiteral("x%1").arg(t.scale) << reward::preprocessName(t.preprocess)
                      << qRound(t.ms) << "ms, hits" << hits.size() << "lines:" << lineTexts(t.lines).join(QStringLiteral(" | "));
    // 자동: 한국어로 하나도 못 맞추면 영어 클라이언트일 수 있으니 영어로 한 번 더
    if (hits.isEmpty() && m_d.cfg->ocrLang == QStringLiteral("auto") && attempt == 0
        && !t.usedLang.toLower().startsWith(QStringLiteral("en")) && !resolveLang(QStringLiteral("en")).isEmpty()) {
        recognize(1);
        return;
    }
    m_trial = t;
    m_hits = hits;
    m_unmatched = unmatched;
    if (m_d.ninja) {
        QStringList types;
        for (const RewardHit& h : hits) {
            if (!types.contains(h.group))
                types << h.group;
        }
        m_d.ninja->fetch(league(), types);
    }
    showResult();
}

void RewardScan::showResult()
{
    RewardPopup::View view;
    const QString lg = league();
    QStringList types;
    for (const RewardHit& h : m_hits) {
        RewardPopup::Row row{h, m_d.ninja ? m_d.ninja->divine(lg, h.group, h.id) : std::nullopt};
        view.rows.push_back(row);
        if (!types.contains(h.group))
            types << h.group;
    }
    view.unmatched = m_unmatched;
    view.loading = m_d.ninja && m_d.ninja->isLoading(lg, types);
    view.exaltedPerDivine = m_d.ninja ? m_d.ninja->exaltedPerDivine(lg) : 0;
    view.title = QStringLiteral("보상 시세 · poe.ninja");
    view.status = QStringLiteral("%1 · OCR %2 %3ms").arg(lg, m_trial.usedLang).arg(qRound(m_trial.ms));
    if (m_popup->isVisible())
        m_popup->updateView(view);
    else
        m_popup->showView(view, m_anchor);
}

void RewardScan::compare()
{
    if (m_busy)
        return;
    if (m_crop.isNull()) {
        m_d.notify(QStringLiteral("먼저 {OCR} 단축키로 한 번 스캔해 주세요."));
        return;
    }
    if (m_compare) {
        m_compare->raise();
        return;
    }
    auto* dlg = new OcrCompareDialog;
    m_compare = dlg;
    connect(dlg, &OcrCompareDialog::applyRequested, this, [this](const QString& lang, int scale, int prep) {
        m_d.cfg->ocrLang = lang;
        m_d.cfg->ocrScale = scale;
        m_d.cfg->ocrPreprocess = prep;
        if (m_d.saveConfig)
            m_d.saveConfig();
        m_d.notify(QStringLiteral("OCR 설정을 저장했습니다: %1 / %2배 / %3")
                       .arg(lang == QStringLiteral("ko") ? QStringLiteral("한국어") : QStringLiteral("영어"))
                       .arg(scale)
                       .arg(reward::preprocessName(prep)));
    });
    dlg->show();
    platform::activateWindow(dlg);

    struct Spec {
        QString lang, tag;
        int scale, prep;
    };
    QVector<Spec> specs;
    for (const QString& want : {QStringLiteral("ko"), QStringLiteral("en")}) {
        const QString tag = resolveLang(want);
        if (tag.isEmpty())
            continue;
        for (int scale = 1; scale <= 3; ++scale) {
            for (int prep = 0; prep <= 2; ++prep)
                specs.push_back({want, tag, scale, prep});
        }
    }
    if (specs.isEmpty()) {
        dlg->setRunning(QStringLiteral("설치된 한국어/영어 OCR 언어가 없습니다. Windows 설정 > 언어에서 \"광학 문자 인식\"을 설치해 주세요."));
        return;
    }
    dlg->setRunning(QStringLiteral("%1가지 조합으로 인식하는 중…").arg(specs.size()));
    m_busy = true;
    const QImage crop = m_crop;
    const int maxDim = platform::ocrMaxImageDimension();
    runInThread<QVector<OcrTrial>>(
        this,
        [crop, specs, maxDim] {
            QVector<OcrTrial> out;
            for (const Spec& s : specs)
                out.push_back(runTrial(crop, s.lang, s.tag, s.scale, s.prep, maxDim));
            return out;
        },
        [this](const QVector<OcrTrial>& trials) {
            m_busy = false;
            if (!m_compare)
                return;
            const GameDb* db = m_d.db ? m_d.db() : nullptr;
            QVector<OcrCompareDialog::Entry> entries;
            for (const OcrTrial& t : trials) {
                OcrCompareDialog::Entry e;
                e.trial = t;
                if (db && t.ok)
                    e.hits = reward::match(t.lines, *db, &e.unmatched);
                qInfo().noquote() << "ocr compare" << t.lang << QStringLiteral("x%1").arg(t.scale)
                                  << reward::preprocessName(t.preprocess) << qRound(t.ms) << "ms hits" << e.hits.size();
                entries.push_back(e);
            }
            m_compare->setEntries(entries);
        });
}

} // namespace pts
