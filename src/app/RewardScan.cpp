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
#include <QDateTime>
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
void startWorker(QObject* context, QSet<QThread*>* workers, Work work, Done done)
{
    auto result = std::make_shared<Result>();
    QThread* thread = QThread::create([result, work]() { *result = work(); });
    workers->insert(thread);
    QObject::connect(thread, &QThread::finished, context, [workers, thread, result, done]() {
        workers->remove(thread);
        done(*result);
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

bool hasLowConfidenceHit(const QVector<RewardHit>& hits)
{
    return std::any_of(hits.begin(), hits.end(), [](const RewardHit& h) { return reward::isLowConfidence(h); });
}

const QString kAuto = QStringLiteral("auto");

QString installHelp()
{
    return QStringLiteral("Windows 설정 > 시간 및 언어 > 언어 및 지역 > 한국어 > 언어 옵션에서 \"광학 문자 인식\"을 설치하거나 "
                          "설정에서 글자 인식 엔진을 자동/PaddleOCR 로 바꾸세요.");
}

// 룬 조합 창 제목: 영역에 같이 잡혀도 못 맞춘 줄로 치지 않음
bool isPanelTitle(const QString& line)
{
    const QString key = reward::nameKey(line);
    return key == QStringLiteral("룬형태조합") || key == QStringLiteral("runeshapecombinations");
}

QString engineLabel(const OcrTrial& t)
{
    return t.engine == kPaddle ? QStringLiteral("PaddleOCR") : QStringLiteral("Windows OCR");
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
        if (!m_d.search)
            return;
        if (hit.gem != RewardGem::None) {
            m_d.search(reward::gemItemText(hit));
            return;
        }
        if (!hit.unique) {
            m_d.search(reward::stackableItemText(hit.name, hit.lang));
            return;
        }
        // 고유 종류 줄: 표시한 최고 시세 고유로 검색
        if (const auto best = bestUnique(hit))
            m_d.search(reward::uniqueItemText(best->name, best->baseType, best->category));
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
        if (mb == m_shownProgressMb)
            return;
        m_shownProgressMb = mb;
        m_progress = QStringLiteral("PaddleOCR 모델을 처음 한 번 받는 중입니다… %1 / %2MB (끝나면 다시 읽습니다)")
                         .arg(QString::number(got / 1e6, 'f', 1))
                         .arg(qRound(total / 1e6));
        if (m_popup->isVisible())
            showResult();
    });
    connect(m_paddleModels, &PaddleModels::finished, this, [this](bool ok, const QString& error) {
        m_busy = false;
        m_progress.clear();
        const bool dismissed = m_popupShown && !m_popup->isVisible();
        if (!ok) {
            qWarning().noquote() << "paddle models:" << error;
            addNotice(error);
        }
        if (dismissed) {
            m_fallback = false;
            return;
        }
        if (ok && runPaddle(m_fallback))
            return;
        if (m_fallback) {
            m_fallback = false;
            finishResult(m_trial, m_hits, m_unmatched);
        } else {
            showResult();
        }
    });
}

std::optional<NinjaPrices::UniqueLine> RewardScan::bestUnique(const RewardHit& hit) const
{
    if (!m_d.ninja || !hit.unique)
        return std::nullopt;
    const reward::UniqueCategory* cat = reward::uniqueCategory(hit.id);
    return m_d.ninja->bestUnique(league(), hit.group, cat ? cat->ninjaCategories : QStringList{});
}

QString RewardScan::uniqueDisplayName(const NinjaPrices::UniqueLine& u, Lang lang) const
{
    // 한국어 화면이면 고유 이름을 한국어로 (못 바꾸면 영문 그대로)
    const GameDb* db = m_d.db ? m_d.db() : nullptr;
    QString koType, koName;
    if (lang == Lang::Ko && db && db->translateItem(Lang::En, Lang::Ko, u.baseType, u.name, &koType, &koName)
        && !koName.isEmpty())
        return koName;
    return u.name;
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

void RewardScan::resetScan()
{
    m_notice.clear();
    m_progress.clear();
    m_offerPaddle = false;
    m_koMissing = false;
    m_winRetry = false;
    m_fallback = false;
    m_popupShown = false;
    m_trial = OcrTrial{};
    m_hits.clear();
    m_unmatched.clear();
}

void RewardScan::usePaddle()
{
    if (m_busy || m_crop.isNull())
        return;
    m_d.cfg->ocrEngine = kAuto; // Windows 먼저, 못 맞추면 Paddle
    if (m_d.saveConfig)
        m_d.saveConfig();
    const bool wasVisible = m_popup->isVisible();
    resetScan();
    m_popupShown = wasVisible;
    recognize();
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

RewardScan::~RewardScan()
{
    if (m_cancelCompare)
        m_cancelCompare->store(true, std::memory_order_relaxed);
    const QList<QThread*> workers = m_workers.values();
    m_workers.clear();
    for (QThread* thread : workers) {
        thread->disconnect(this);
        thread->wait();
        delete thread;
    }
    delete m_popup;
    delete m_highlight;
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
    const platform::GameCaptureArea area = platform::gameCaptureArea();
    if (!area.available) {
        m_d.notify(QStringLiteral("PoE2 게임 창이 보이지 않아 화면을 캡처하지 않았습니다."));
        return false;
    }
    QScreen* screen = platform::gameScreen(area);
    if (!screen) {
        QStringList names;
        for (QScreen* s : QGuiApplication::screens())
            names << QStringLiteral("%1 (%2,%3)").arg(s->name()).arg(s->geometry().x()).arg(s->geometry().y());
        qWarning().noquote() << "game monitor not found:" << area.monitorName << area.monitorTopLeft << "screens:"
                             << names.join(QStringLiteral(", "));
        m_d.notify(QStringLiteral("게임 창이 있는 모니터를 찾지 못했습니다."));
        return false;
    }
    const QPixmap pm = screen->grabWindow(0);
    if (pm.isNull() || screen->geometry().width() <= 0) {
        m_d.notify(QStringLiteral("화면을 캡처하지 못했습니다."));
        return false;
    }
    shot->image = pm.toImage();
    shot->origin = screen->geometry().topLeft();
    shot->ratio = static_cast<double>(shot->image.width()) / screen->geometry().width();
    shot->client = area.clientOnMonitor.isEmpty() ? shot->image.rect() : area.clientOnMonitor;
    if (shot->client.intersected(shot->image.rect()).isEmpty()) {
        m_d.notify(QStringLiteral("게임 창 영역을 찾지 못했습니다."));
        return false;
    }
    return true;
}

void RewardScan::trigger()
{
    if (m_busy || m_selector)
        return;
    auto start = [this] {
        if (m_busy || m_selector)
            return;
        Shot shot;
        if (!grab(&shot))
            return;
        if (const auto& region = m_d.cfg->ocrRegion) {
            const QRect bounds = shot.client.intersected(shot.image.rect());
            const QRect r = reward::fromClientUnits(*region, shot.client).intersected(bounds);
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
    m_popup->hide();
    QTimer::singleShot(150, this, [this] {
        if (m_busy || m_selector)
            return;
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
    connect(sel, &RegionSelector::selected, this, [this, shot](const QRect& rawRect) {
        const QRect bounds = shot.client.intersected(shot.image.rect());
        const QRect r = rawRect.intersected(bounds);
        if (r.width() < 12 || r.height() < 12) {
            m_d.notify(QStringLiteral("게임 창 안쪽 영역을 선택해 주세요."));
            platform::focusGame();
            return;
        }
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
    ++m_cropId;
    const double k = shot.ratio > 0 ? shot.ratio : 1.0;
    m_anchor = QRect(shot.origin + QPoint(qRound(r.x() / k), qRound(r.y() / k)),
                     QSize(qRound(r.width() / k), qRound(r.height() / k)));
    if (!m_highlight)
        m_highlight = new RegionHighlight;
    m_highlight->flash(m_anchor, 1200);
    if (m_d.cfg->ocrDebugSave) {
        const QString dir = m_d.dataDir + QStringLiteral("/ocr");
        if (QDir().mkpath(dir))
            m_crop.save(dir + QStringLiteral("/last.png"));
    }
    resetScan();
    recognize();
}

bool RewardScan::paddleModelsReady() const
{
#ifdef PTS_PADDLE
    if (m_paddle && m_paddle->isLoaded())
        return true;
#endif
    return m_paddleModels->ready();
}

void RewardScan::recognize()
{
    m_engine = m_d.cfg->ocrEngine;
    if (m_engine == kPaddle) {
        if (!runPaddle(false))
            showResult();
        return;
    }
    runWindows(0);
}

bool RewardScan::runPaddle(bool fallback)
{
    QString why;
    if (!paddleAvailable(&why)) {
        addNotice(why);
        return false;
    }
    m_fallback = fallback;
    m_busy = true;
    if (!paddleModelsReady()) {
        m_shownProgressMb = -1;
        m_progress = QStringLiteral("PaddleOCR 모델을 처음 한 번 받는 중입니다 (약 %1MB, 끝나면 다시 읽습니다).")
                         .arg(qRound(PaddleModels::totalBytes() / 1e6));
        if (fallback && m_trial.ok)
            present(m_trial, m_hits, m_unmatched); // 받는 동안 Windows 결과라도 보여 줌
        else
            showResult();
        m_paddleModels->download();
        return true;
    }
    // 자동에서 Paddle 은 배율/전처리 설정(Windows 용) 대신 Paddle 기본값(1배 원본)
    const TrialSpec spec{kPaddle, {}, {}, fallback ? 1 : std::min(m_d.cfg->ocrScale, 2), fallback ? 0 : m_d.cfg->ocrPreprocess};
    const QImage crop = m_crop;
    const PaddleCtx paddle{m_paddle, paddleRuntimePath(), m_paddleModels->dir()};
    startWorker<OcrTrial>(
        this, &m_workers, [crop, spec, paddle] { return runTrial(crop, spec, 0, paddle); },
        [this](const OcrTrial& t) { onRecognized(t, 0); });
    return true;
}

void RewardScan::runWindows(int attempt)
{
    const QString mode = m_d.cfg->ocrLang;
    QString want = mode == QStringLiteral("auto") ? (attempt == 0 ? QStringLiteral("ko") : QStringLiteral("en")) : mode;
    QString tag = resolveLang(want);
    if (tag.isEmpty() && mode == QStringLiteral("auto") && attempt == 0) {
        // 한국어 OCR 이 없으면 영어로라도 읽음 (영어 클라이언트면 됨). 한국어 클라이언트면 하나도 못 맞춤 -> onRecognized
        m_koMissing = true;
        attempt = 1;
        want = QStringLiteral("en");
        tag = resolveLang(want);
    }
    if (tag.isEmpty()) {
        const QStringList installed = platform::ocrLanguages();
        const QString notice = installed.isEmpty()
                                   ? QStringLiteral("Windows 에 설치된 OCR 언어가 없습니다. ") + installHelp()
                                   : QStringLiteral("Windows %1 OCR 이 없습니다 (설치됨: %2). ")
                                             .arg(want == QStringLiteral("ko") ? QStringLiteral("한국어") : QStringLiteral("영어"),
                                                  installed.join(QStringLiteral(", ")))
                                         + installHelp();
        if (m_engine == kAuto) {
            m_trial.error = notice;
            if (runPaddle(true))
                return;
        }
        m_offerPaddle = paddleAvailable();
        showNotice(notice);
        return;
    }
    m_busy = true;
    const TrialSpec spec{kWindows, want, tag, m_d.cfg->ocrScale, m_d.cfg->ocrPreprocess};
    const QImage crop = m_crop;
    const int maxDim = platform::ocrMaxImageDimension();
    const PaddleCtx paddle{m_paddle, paddleRuntimePath(), m_paddleModels->dir()};
    startWorker<OcrTrial>(
        this, &m_workers, [crop, spec, maxDim, paddle] { return runTrial(crop, spec, maxDim, paddle); },
        [this, attempt](const OcrTrial& t) { onRecognized(t, attempt); });
}

void RewardScan::onRecognized(const OcrTrial& t, int attempt)
{
    m_busy = false;
    const GameDb* db = m_d.db ? m_d.db() : nullptr;
    QStringList unmatched;
    QVector<RewardHit> hits;
    if (t.ok && db)
        hits = reward::match(t.lines, *db, &unmatched);
    unmatched.erase(std::remove_if(unmatched.begin(), unmatched.end(), isPanelTitle), unmatched.end());
    if (t.ok) {
        if (m_d.cfg->ocrDebugSave)
            qInfo().noquote() << "reward ocr" << t.engine << t.usedLang << QStringLiteral("x%1").arg(t.scale)
                              << reward::preprocessName(t.preprocess) << qRound(t.ms) << "ms, hits" << hits.size()
                              << "lines:" << lineTexts(t.lines).join(QStringLiteral(" | "));
        else
            qInfo().noquote() << "reward ocr" << t.engine << t.usedLang << QStringLiteral("x%1").arg(t.scale)
                              << reward::preprocessName(t.preprocess) << qRound(t.ms) << "ms, hits" << hits.size()
                              << "lines" << t.lines.size();
    } else {
        qWarning().noquote() << "reward ocr failed:" << t.engine << t.error;
    }

    OcrTrial bestT = t;
    QVector<RewardHit> bestHits = hits;
    QStringList bestUnmatched = unmatched;

    if (t.engine == kWindows) {
        if (m_winRetry) {
            m_winRetry = false;
            if (m_trial.ok && !reward::isBetterOcrResult(t.ok, hits, unmatched, m_trial.ok, m_hits, m_unmatched)) {
                bestT = m_trial;
                bestHits = m_hits;
                bestUnmatched = m_unmatched;
            }
        } else if (t.ok && m_d.cfg->ocrLang == QStringLiteral("auto") && attempt == 0
                   && !t.usedLang.toLower().startsWith(QStringLiteral("en")) && !resolveLang(QStringLiteral("en")).isEmpty()
                   && reward::shouldRetryEnglishOcr(t.lines, hits, unmatched)) {
            // 언어 자동: 하나도 못 맞췄거나, 영문 화면에서 일부만 대충 맞고 미매칭/저신뢰 줄이 남았으면 영어 OCR 로 재시도해 더 나은 쪽 사용
            m_trial = t;
            m_hits = hits;
            m_unmatched = unmatched;
            m_winRetry = true;
            runWindows(1);
            return;
        }
        // 엔진 자동: 실패했거나, 못 맞춘 줄이 있거나, 낮은 신뢰도/부분 매칭이 있으면 Paddle 로 재검증
        if (m_engine == kAuto
            && (!bestT.ok || bestHits.isEmpty() || !bestUnmatched.isEmpty() || hasLowConfidenceHit(bestHits))) {
            m_trial = bestT;
            m_hits = bestHits;
            m_unmatched = bestUnmatched;
            if (runPaddle(true))
                return;
        }
    } else if (m_fallback) {
        m_fallback = false;
        const bool paddleBetter = reward::isBetterOcrResult(t.ok, hits, unmatched, m_trial.ok, m_hits, m_unmatched);
        if (m_trial.ok && !paddleBetter) {
            if (!t.ok)
                addNotice(QStringLiteral("PaddleOCR 인식 실패: %1").arg(t.error));
            finishResult(m_trial, m_hits, m_unmatched);
            return;
        }
        if (!m_trial.ok && !t.ok)
            addNotice(m_trial.error);
    }
    finishResult(bestT, bestHits, bestUnmatched);
}

void RewardScan::finishResult(const OcrTrial& trial, const QVector<RewardHit>& hits, const QStringList& unmatched)
{
    if (!trial.ok) {
        showNotice(QStringLiteral("글자 인식 실패 (%1): %2").arg(engineLabel(trial), trial.error));
        return;
    }
    // 한국어 OCR 이 없어 영어로 읽었는데 하나도 못 맞춤 -> 한국어 클라이언트일 것 (알림은 게임 중에 안 보일 수 있어 창에)
    if (trial.engine == kWindows && m_koMissing && hits.isEmpty()) {
        addNotice(QStringLiteral("Windows 한국어 OCR 이 없어 영어로 읽었습니다. 한국어 클라이언트라면 ") + installHelp());
        m_offerPaddle = paddleAvailable();
    }
    present(trial, hits, unmatched);
}

void RewardScan::present(const OcrTrial& trial, const QVector<RewardHit>& hits, const QStringList& unmatched)
{
    m_trial = trial;
    m_hits = hits;
    m_unmatched = unmatched;
    if (m_d.ninja) {
        QStringList types;
        for (const RewardHit& h : hits) {
            if (!h.group.isEmpty() && !types.contains(h.group))
                types << h.group;
        }
        m_d.ninja->fetch(league(), types);
    }
    showResult();
}

void RewardScan::showResult()
{
    if (m_popupShown && !m_popup->isVisible())
        return;
    RewardPopup::View view;
    const QString lg = league();
    QStringList types;
    for (const RewardHit& h : m_hits) {
        RewardPopup::Row row{h, std::nullopt, {}};
        if (h.unique) {
            if (const auto best = bestUnique(h)) {
                row.unitDivine = best->divine;
                row.bestName = uniqueDisplayName(*best, h.lang);
            }
        } else if (m_d.ninja && !h.group.isEmpty()) {
            row.unitDivine = m_d.ninja->divine(lg, h.group, h.id);
        }
        view.rows.push_back(row);
        if (!h.group.isEmpty() && !types.contains(h.group))
            types << h.group;
    }
    view.unmatched = m_unmatched;
    const bool loading = m_d.ninja && m_d.ninja->isLoading(lg, types);
    const auto fetchedAt = (m_d.ninja && !types.isEmpty()) ? m_d.ninja->fetchedAt(lg, types) : std::nullopt;
    const bool hasError = m_d.ninja && !types.isEmpty() && m_d.ninja->hasError(lg, types);
    view.loading = loading;
    view.priceFailed = !loading && !fetchedAt.has_value() && hasError;
    view.busy = m_busy;
    view.exaltedPerDivine = m_d.ninja ? m_d.ninja->exaltedPerDivine(lg) : 0;
    view.title = QStringLiteral("보상 시세 · poe.ninja");
    QStringList status{lg};
    if (!types.isEmpty() && m_d.ninja) {
        if (loading) {
            status << QStringLiteral("시세 갱신 중");
        } else if (fetchedAt) {
            const qint64 mins = std::max<qint64>(0, fetchedAt->secsTo(QDateTime::currentDateTimeUtc()) / 60);
            status << (mins == 0 ? QStringLiteral("시세 방금") : QStringLiteral("시세 %1분 전").arg(mins));
            if (hasError)
                status << QStringLiteral("일부 조회 실패");
        } else if (hasError) {
            status << QStringLiteral("시세 조회 실패");
        }
    }
    if (m_trial.ok)
        status << QStringLiteral("%1 %2 %3ms").arg(engineLabel(m_trial), m_trial.usedLang).arg(qRound(m_trial.ms));
    view.status = status.join(QStringLiteral(" · "));
    view.notice = m_notice;
    if (!m_progress.isEmpty())
        view.notice += (view.notice.isEmpty() ? QString() : QStringLiteral("\n")) + m_progress;
    view.offerPaddle = m_offerPaddle && m_d.cfg->ocrEngine == kWindows;
    if (m_popup->isVisible()) {
        m_popup->updateView(view);
        m_popupShown = true;
    } else {
        m_popup->showView(view, m_anchor);
        m_popupShown = true;
    }
}

void RewardScan::compare()
{
    if (m_busy)
        return;
    if (m_crop.isNull()) {
        m_d.notify(QStringLiteral("먼저 {OCR} 단축키로 한 번 스캔해 주세요."));
        return;
    }
    m_popup->hide();
    if (m_compare && m_compareCropId == m_cropId) {
        m_compare->raise();
        platform::activateWindow(m_compare);
        return;
    }
    OcrCompareDialog* dlg = m_compare;
    if (!dlg) {
        dlg = new OcrCompareDialog;
        m_compare = dlg;
        connect(dlg, &QObject::destroyed, this, [this] {
            if (m_cancelCompare)
                m_cancelCompare->store(true, std::memory_order_relaxed);
        });
        connect(dlg, &OcrCompareDialog::applyRequested, this,
                [this](const QString& engine, const QString& lang, int scale, int prep) {
                    // 자동(Windows 먼저)일 때 Windows 줄을 고르면 자동은 그대로 두고 Windows 설정만 바꿈
                    const bool keepAuto = engine == kWindows && m_d.cfg->ocrEngine == kAuto;
                    if (!keepAuto)
                        m_d.cfg->ocrEngine = engine;
                    if (engine == kWindows)
                        m_d.cfg->ocrLang = lang;
                    m_d.cfg->ocrScale = scale;
                    m_d.cfg->ocrPreprocess = prep;
                    if (m_d.saveConfig)
                        m_d.saveConfig();
                    const QString name = engine == kPaddle             ? QStringLiteral("PaddleOCR만")
                                         : lang == QStringLiteral("ko") ? QStringLiteral("Windows 한국어")
                                                                        : QStringLiteral("Windows 영어");
                    m_d.notify(QStringLiteral("OCR 설정을 저장했습니다: %1%2 / %3배 / %4")
                                   .arg(keepAuto ? QStringLiteral("자동, ") : QString(), name)
                                   .arg(scale)
                                   .arg(reward::preprocessName(prep)));
                });
        dlg->show();
    } else {
        dlg->raise();
    }
    platform::activateWindow(dlg);
    m_compareCropId = m_cropId;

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
    if (paddleAvailable() && paddleModelsReady()) {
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
    const quint64 cropId = m_cropId;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_cancelCompare = cancel;
    const QImage crop = m_crop;
    const int maxDim = platform::ocrMaxImageDimension();
    const PaddleCtx paddle{m_paddle, paddleRuntimePath(), m_paddleModels->dir()};
    startWorker<QVector<OcrTrial>>(
        this, &m_workers,
        [crop, specs, maxDim, paddle, cancel] {
            QVector<OcrTrial> out;
            for (const TrialSpec& s : specs) {
                if (cancel->load(std::memory_order_relaxed))
                    break;
                out.push_back(runTrial(crop, s, maxDim, paddle));
            }
            return out;
        },
        [this, cropId, cancel](const QVector<OcrTrial>& trials) {
            m_busy = false;
            if (m_cancelCompare == cancel)
                m_cancelCompare.reset();
            if (!m_compare || cropId != m_compareCropId || cancel->load(std::memory_order_relaxed))
                return;
            const GameDb* db = m_d.db ? m_d.db() : nullptr;
            QVector<OcrCompareDialog::Entry> entries;
            for (const OcrTrial& t : trials) {
                OcrCompareDialog::Entry e;
                e.trial = t;
                if (db && t.ok) {
                    e.hits = reward::match(t.lines, *db, &e.unmatched);
                    e.unmatched.erase(std::remove_if(e.unmatched.begin(), e.unmatched.end(), isPanelTitle), e.unmatched.end());
                }
                qInfo().noquote() << "ocr compare" << t.engine << t.lang << QStringLiteral("x%1").arg(t.scale)
                                  << reward::preprocessName(t.preprocess) << qRound(t.ms) << "ms hits" << e.hits.size();
                entries.push_back(e);
            }
            m_compare->setEntries(entries);
        });
}

} // namespace pts
