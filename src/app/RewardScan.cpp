// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/RewardScan.h"

#include "core/Config.h"
#include "core/TradeDb.h"
#include "net/NinjaPrices.h"
#include "ocr/OcrPrep.h"
#include "ocr/PaddleModels.h"
#ifdef PTS_PADDLE
#include "ocr/PaddleOcr.h"
#endif
#include "platform/Platform.h"
#include "ui/RegionSelector.h"
#include "ui/RewardPopup.h"

#include <QCoreApplication>
#include <QCursor>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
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

const QString kWindows = QStringLiteral("windows");
const QString kPaddle = QStringLiteral("paddle");

QString paddleRuntimePath()
{
#ifdef Q_OS_WIN
    return QCoreApplication::applicationDirPath() + QStringLiteral("/onnxruntime.dll");
#else
    return QCoreApplication::applicationDirPath() + QStringLiteral("/libonnxruntime.so");
#endif
}

struct TrialSpec {
    QString engine; // windows / paddle
    QString lang;   // windows: ko / en
    QString tag;    // windows: 설치된 언어 태그
    int scale = 1;
    int prep = 0;
};

struct PaddleCtx {
    std::shared_ptr<PaddleOcr> ocr;
    QString runtime;
    QString modelDir;
};

// 작업 스레드에서 실행 (둘 다 블로킹으로 기다림)
OcrTrial runTrial(const QImage& crop, const TrialSpec& spec, int maxDim, const PaddleCtx& paddle)
{
    OcrTrial t;
    t.engine = spec.engine;
    t.lang = spec.lang;
    t.preprocess = spec.prep;
    const bool isPaddle = spec.engine == kPaddle;
    int s = std::max(1, spec.scale);
    while (!isPaddle && s > 1 && maxDim > 0 && (crop.width() * s > maxDim || crop.height() * s > maxDim))
        --s;
    t.scale = s;
    const QImage image = ocr::prepare(crop, s, spec.prep);
    platform::OcrOutput out;
    if (isPaddle) {
#ifdef PTS_PADDLE
        QString err;
        if (paddle.ocr && paddle.ocr->load(paddle.runtime, paddle.modelDir, &err))
            out = paddle.ocr->recognize(image);
        else
            out.error = err;
#else
        Q_UNUSED(paddle);
        out.error = QStringLiteral("이 빌드에는 PaddleOCR 이 없습니다.");
#endif
    } else {
        out = platform::recognizeText(image, spec.tag);
    }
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

QString installHelp()
{
    return QStringLiteral("Windows 설정 > 시간 및 언어 > 언어 및 지역 > 한국어 > 언어 옵션에서 \"광학 문자 인식\"을 설치하거나 "
                          "PaddleOCR 로 바꾸세요.");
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
    connect(m_popup, &RewardPopup::usePaddleRequested, this, &RewardScan::usePaddle);
    if (m_d.ninja)
        connect(m_d.ninja, &NinjaPrices::updated, this, [this] {
            if (m_popup->isVisible())
                showResult();
        });
#ifdef PTS_PADDLE
    m_paddle = std::make_shared<PaddleOcr>();
#endif
    m_paddleModels = new PaddleModels(m_d.dataDir + QStringLiteral("/ocr/paddle"), this);
    connect(m_paddleModels, &PaddleModels::progress, this, [this](qint64 got, qint64 total) {
        const qint64 mb = got / 1000000;
        if (mb == m_shownProgressMb || !m_popup->isVisible())
            return;
        m_shownProgressMb = mb;
        m_popup->updateView([&] {
            RewardPopup::View view;
            view.title = QStringLiteral("보상 시세 · poe.ninja");
            view.notice = QStringLiteral("PaddleOCR 모델을 처음 한 번 받는 중입니다… %1 / %2MB\n끝나면 바로 인식합니다.")
                              .arg(QString::number(got / 1e6, 'f', 1))
                              .arg(qRound(total / 1e6));
            view.status = league();
            return view;
        }());
    });
    connect(m_paddleModels, &PaddleModels::finished, this, [this](bool ok, const QString& error) {
        m_notice.clear();
        m_offerPaddle = false;
        m_koMissing = false;
        if (!ok) {
            qWarning().noquote() << "paddle models:" << error;
            m_paddleFailedOnce = true;
            addNotice(error + QStringLiteral(" 이번에는 Windows OCR 로 읽었습니다 (다음 스캔 때 다시 받습니다)."));
        }
        if (!m_crop.isNull() && !m_busy)
            recognize(0);
    });
}

void RewardScan::addNotice(const QString& notice)
{
    if (!m_notice.contains(notice))
        m_notice += (m_notice.isEmpty() ? QString() : QStringLiteral("\n")) + notice;
}

void RewardScan::showNotice(const QString& notice)
{
    addNotice(notice);
    m_trial = OcrTrial{};
    m_hits.clear();
    m_unmatched.clear();
    showResult();
}

void RewardScan::usePaddle()
{
    m_d.cfg->ocrEngine = kPaddle;
    m_d.cfg->ocrScale = 1; // Paddle 기본 (비교 창에서 다시 고를 수 있음)
    m_d.cfg->ocrPreprocess = 0;
    if (m_d.saveConfig)
        m_d.saveConfig();
    m_notice.clear();
    m_offerPaddle = false;
    m_koMissing = false;
    if (!m_crop.isNull() && !m_busy)
        recognize(0);
}

bool RewardScan::paddleAvailable(QString* why)
{
#ifdef PTS_PADDLE
    if (QFileInfo::exists(paddleRuntimePath()))
        return true;
    if (why)
        *why = QStringLiteral("PaddleOCR 런타임(%1)이 프로그램 폴더에 없습니다.").arg(QFileInfo(paddleRuntimePath()).fileName());
    return false;
#else
    if (why)
        *why = QStringLiteral("이 빌드에는 PaddleOCR 이 없습니다.");
    return false;
#endif
}

RewardScan::PaddleState RewardScan::paddleState()
{
    if (m_d.cfg->ocrEngine != kPaddle)
        return PaddleState::Off;
    QString why;
    if (!paddleAvailable(&why)) {
        addNotice(why + QStringLiteral(" Windows OCR 로 읽었습니다."));
        return PaddleState::Off;
    }
    if (m_paddleModels->ready())
        return PaddleState::Ready;
    if (m_paddleFailedOnce) {
        m_paddleFailedOnce = false; // 다음 스캔 때 다시 받아봄
        return PaddleState::Off;
    }
    if (!m_paddleModels->isDownloading()) {
        m_shownProgressMb = -1;
        m_paddleModels->download();
    }
    showNotice(QStringLiteral("PaddleOCR 모델을 처음 한 번 받는 중입니다 (약 %1MB).\n끝나면 바로 인식합니다.")
                   .arg(qRound(PaddleModels::totalBytes() / 1e6)));
    m_notice.clear(); // 받는 중 안내는 이번 화면에만
    return PaddleState::Downloading;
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
    m_notice.clear();
    m_offerPaddle = false;
    m_koMissing = false;
    recognize(0);
}

void RewardScan::recognize(int attempt)
{
    const int scale = m_d.cfg->ocrScale;
    const int prep = m_d.cfg->ocrPreprocess;
    const int maxDim = platform::ocrMaxImageDimension();
    const QImage crop = m_crop;
    const PaddleCtx paddle{m_paddle, paddleRuntimePath(), m_paddleModels->dir()};
    switch (paddleState()) {
    case PaddleState::Downloading:
        return;
    case PaddleState::Ready: {
        m_busy = true;
        const TrialSpec spec{kPaddle, {}, {}, std::min(scale, 2), prep};
        runInThread<OcrTrial>(
            this, [crop, spec, paddle] { return runTrial(crop, spec, 0, paddle); },
            [this, attempt](const OcrTrial& t) { onRecognized(t, attempt); });
        return;
    }
    case PaddleState::Off:
        break;
    }
    const QString mode = m_d.cfg->ocrLang;
    QString want = mode == QStringLiteral("auto") ? (attempt == 0 ? QStringLiteral("ko") : QStringLiteral("en")) : mode;
    QString tag = resolveLang(want);
    if (tag.isEmpty() && mode == QStringLiteral("auto") && attempt == 0) {
        // 한국어 OCR 이 없으면 영어로라도 읽음. 하나도 못 맞추면 결과 창에 이유를 같이 보여 줌 (onRecognized)
        m_koMissing = true;
        attempt = 1;
        want = QStringLiteral("en");
        tag = resolveLang(want);
    }
    if (tag.isEmpty()) {
        const QStringList installed = platform::ocrLanguages();
        m_offerPaddle = paddleAvailable();
        showNotice(installed.isEmpty() ? QStringLiteral("Windows 에 설치된 OCR 언어가 없습니다. ") + installHelp()
                                       : QStringLiteral("Windows %1 OCR 이 없습니다 (설치됨: %2). ")
                                                 .arg(want == QStringLiteral("ko") ? QStringLiteral("한국어") : QStringLiteral("영어"),
                                                      installed.join(QStringLiteral(", ")))
                                             + installHelp());
        return;
    }
    m_busy = true;
    const TrialSpec spec{kWindows, want, tag, scale, prep};
    runInThread<OcrTrial>(
        this, [crop, spec, maxDim, paddle] { return runTrial(crop, spec, maxDim, paddle); },
        [this, attempt](const OcrTrial& t) { onRecognized(t, attempt); });
}

void RewardScan::onRecognized(const OcrTrial& t, int attempt)
{
    m_busy = false;
    if (!t.ok) {
        qWarning().noquote() << "reward ocr failed:" << t.engine << t.error;
        showNotice(QStringLiteral("글자 인식 실패 (%1): %2")
                       .arg(t.engine == kPaddle ? QStringLiteral("PaddleOCR") : QStringLiteral("Windows OCR"), t.error));
        return;
    }
    const GameDb* db = m_d.db ? m_d.db() : nullptr;
    QStringList unmatched;
    const QVector<RewardHit> hits = db ? reward::match(t.lines, *db, &unmatched) : QVector<RewardHit>{};
    qInfo().noquote() << "reward ocr" << t.engine << t.usedLang << QStringLiteral("x%1").arg(t.scale) << reward::preprocessName(t.preprocess)
                      << qRound(t.ms) << "ms, hits" << hits.size() << "lines:" << lineTexts(t.lines).join(QStringLiteral(" | "));
    // 자동: 한국어로 하나도 못 맞추면 영어 클라이언트일 수 있으니 영어로 한 번 더
    if (hits.isEmpty() && t.engine == kWindows && m_d.cfg->ocrLang == QStringLiteral("auto") && attempt == 0
        && !t.usedLang.toLower().startsWith(QStringLiteral("en")) && !resolveLang(QStringLiteral("en")).isEmpty()) {
        recognize(1);
        return;
    }
    // 한국어 OCR 이 없어 영어로 읽었는데 하나도 못 맞춤 -> 한국어 클라이언트일 것 (알림은 게임 중에 안 보일 수 있어 창에)
    if (m_koMissing && hits.isEmpty()) {
        addNotice(QStringLiteral("Windows 한국어 OCR 이 없어 영어로 읽었습니다. 한국어 클라이언트라면 ") + installHelp());
        m_offerPaddle = paddleAvailable();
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
    view.status = m_trial.usedLang.isEmpty() ? lg : QStringLiteral("%1 · OCR %2 %3ms").arg(lg, m_trial.usedLang).arg(qRound(m_trial.ms));
    view.notice = m_notice;
    view.offerPaddle = m_offerPaddle && m_d.cfg->ocrEngine != kPaddle;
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
    connect(dlg, &OcrCompareDialog::applyRequested, this,
            [this](const QString& engine, const QString& lang, int scale, int prep) {
                m_d.cfg->ocrEngine = engine;
                if (engine == kWindows)
                    m_d.cfg->ocrLang = lang;
                m_d.cfg->ocrScale = scale;
                m_d.cfg->ocrPreprocess = prep;
                if (m_d.saveConfig)
                    m_d.saveConfig();
                const QString name = engine == kPaddle             ? QStringLiteral("PaddleOCR")
                                     : lang == QStringLiteral("ko") ? QStringLiteral("Windows 한국어")
                                                                    : QStringLiteral("Windows 영어");
                m_d.notify(QStringLiteral("OCR 설정을 저장했습니다: %1 / %2배 / %3")
                               .arg(name)
                               .arg(scale)
                               .arg(reward::preprocessName(prep)));
            });
    dlg->show();
    platform::activateWindow(dlg);

    QVector<TrialSpec> specs;
    for (const QString& want : {QStringLiteral("ko"), QStringLiteral("en")}) {
        const QString tag = resolveLang(want);
        if (tag.isEmpty())
            continue;
        for (int scale = 1; scale <= 3; ++scale) {
            for (int prep = 0; prep <= 2; ++prep)
                specs.push_back({kWindows, want, tag, scale, prep});
        }
    }
    // PaddleOCR 은 모델을 받아둔 경우만 (3배는 느리고 오히려 덜 맞아서 뺌)
    if (paddleAvailable() && m_paddleModels->ready()) {
        for (int scale = 1; scale <= 2; ++scale) {
            for (int prep = 0; prep <= 2; ++prep)
                specs.push_back({kPaddle, {}, {}, scale, prep});
        }
    }
    if (specs.isEmpty()) {
        dlg->setRunning(QStringLiteral("설치된 한국어/영어 OCR 언어가 없습니다. Windows 설정 > 언어에서 \"광학 문자 인식\"을 설치하거나 "
                                       "설정에서 OCR 엔진을 PaddleOCR 로 바꿔 주세요."));
        return;
    }
    dlg->setRunning(QStringLiteral("%1가지 조합으로 인식하는 중…").arg(specs.size()));
    m_busy = true;
    const QImage crop = m_crop;
    const int maxDim = platform::ocrMaxImageDimension();
    const PaddleCtx paddle{m_paddle, paddleRuntimePath(), m_paddleModels->dir()};
    runInThread<QVector<OcrTrial>>(
        this,
        [crop, specs, maxDim, paddle] {
            QVector<OcrTrial> out;
            for (const TrialSpec& s : specs)
                out.push_back(runTrial(crop, s, maxDim, paddle));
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
                qInfo().noquote() << "ocr compare" << t.engine << t.lang << QStringLiteral("x%1").arg(t.scale)
                                  << reward::preprocessName(t.preprocess) << qRound(t.ms) << "ms hits" << e.hits.size();
                entries.push_back(e);
            }
            m_compare->setEntries(entries);
        });
}

} // namespace pts
