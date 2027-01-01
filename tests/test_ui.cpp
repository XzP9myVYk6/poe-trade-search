// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/CheckedStore.h"
#include "core/Config.h"
#include "core/JsonUtil.h"
#include "core/Keywords.h"
#include "core/TradeDb.h"
#include "net/DataManager.h"
#include "net/RateLimiter.h"
#include "ocr/PaddleModels.h"
#include "platform/Platform.h"
#include "ui/FilterRow.h"
#include "ui/MainPopup.h"
#include "ui/RewardPopup.h"
#include "ui/SettingsDialog.h"
#include "ui/ToggleLabel.h"
#include "ui/UiChoices.h"

#include <QCheckBox>
#include <array>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QGridLayout>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLayout>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSignalSpy>
#include <QSpinBox>
#include <QToolButton>
#include <QTemporaryDir>
#include <QLineEdit>
#include <QTableWidget>
#include <QTabBar>
#include <QWheelEvent>
#include <QtTest>
#if __has_include(<QtTest/qtestwheel.h>)
#include <QtTest/qtestwheel.h>
#endif

using namespace pts;

class TestAppFixes : public QObject {
    Q_OBJECT

private:
    Keywords m_kw;

    static PropRow* propRowNamed(const QWidget& popup, const QString& name)
    {
        for (PropRow* r : popup.findChildren<PropRow*>()) {
            QLabel* label = r->findChild<QLabel*>(QString(), Qt::FindDirectChildrenOnly);
            if (label && label->text() == name && !r->isHidden())
                return r;
        }
        return nullptr;
    }
    static QString propRowStatus(PropRow* r)
    {
        for (QLabel* l : r->findChildren<QLabel*>(QString(), Qt::FindDirectChildrenOnly)) {
            if (l->inherits("pts::ToggleLabel"))
                return l->text();
        }
        return {};
    }

private slots:
    void initTestCase()
    {
        Q_INIT_RESOURCE(resources);
        QString err;
        QVERIFY2(m_kw.load(QStringLiteral(":/data/parser.json"), &err), qPrintable(err));
    }

    void priceCurrencyComboIcons()
    {
        // 묶음 화폐는 화폐마다 아이콘 하나씩: 엑잘티드+카오스+신성이 엑잘티드+신성과 똑같이 보이면 안 됨
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QVector<QPair<QString, QColor>> icons = {{QStringLiteral("엑잘"), QColor(Qt::yellow)},
                                                       {QStringLiteral("카오스"), QColor(Qt::red)},
                                                       {QStringLiteral("디바인"), QColor(Qt::blue)}};
        MainPopup popup(m_kw);
        GameDb db;
        const Config cfg = Config::defaults();
        ParsedItem item;
        item.game = Game::Poe2;
        item.rarityId = QStringLiteral("rare");
        item.type = QStringLiteral("태양의 목걸이");
        popup.showItem(item, &db, cfg, Lang::Ko);
        popup.show();
        QCoreApplication::processEvents();
        QComboBox* combo = nullptr;
        for (QComboBox* c : popup.findChildren<QComboBox*>()) {
            if (c->findData(QStringLiteral("exalted_chaos_divine")) >= 0)
                combo = c;
        }
        QVERIFY(combo);
        QCOMPARE(popup.searchSnapshot().priceCurrency, QStringLiteral("exalted_chaos_divine"));

        for (const auto& [name, color] : icons) {
            QPixmap pm(18, 18);
            pm.fill(color);
            const QString path = tmp.filePath(QString::number(color.rgb(), 16) + QStringLiteral(".png"));
            QVERIFY(pm.save(path));
            popup.setUnitIcon(name, path);
        }
        auto colorsOf = [&](const QString& id) {
            QVector<QColor> out;
            const int i = combo->findData(id);
            const QImage img = combo->itemIcon(i).pixmap(combo->iconSize(), 1.0).toImage();
            for (int x = 9; x < img.width(); x += 20) {
                const QColor c = img.pixelColor(x, 9);
                if (c.alpha() > 0)
                    out << QColor(c.rgb());
            }
            return out;
        };
        const QColor ex(Qt::yellow), chaos(Qt::red), div(Qt::blue);
        QCOMPARE(combo->iconSize(), QSize(58, 18));
        QCOMPARE(colorsOf(QStringLiteral("exalted_chaos_divine")), (QVector<QColor>{ex, chaos, div}));
        QCOMPARE(colorsOf(QStringLiteral("exalted_divine")), (QVector<QColor>{ex, div}));
        QCOMPARE(colorsOf(QStringLiteral("chaos")), QVector<QColor>{chaos});
        QVERIFY(combo->currentText().isEmpty()); // 아이콘만

        item.game = Game::Poe1;
        popup.showItem(item, &db, cfg, Lang::Ko);
        QCOMPARE(popup.searchSnapshot().priceCurrency, QStringLiteral("chaos_divine"));
        QCOMPARE(combo->iconSize(), QSize(38, 18));
        QCOMPARE(colorsOf(QStringLiteral("chaos_divine")), (QVector<QColor>{chaos, div}));
    }

    void currencyExchangeTabSwitchAndFallback()
    {
        Config cfg = Config::defaults();
        GameDb db;
        MainPopup popup(m_kw);
        ParsedItem item;
        item.game = Game::Poe1;
        item.rarityId = QStringLiteral("currency");
        item.type = QStringLiteral("군단 실낱");
        item.exchangeId = QStringLiteral("legion-thread");
        popup.showItem(item, &db, cfg, Lang::Ko);
        popup.show();

        auto* tabs = popup.findChild<QTabBar*>(QStringLiteral("priceSources"));
        auto* price = popup.findChild<QLabel*>(QStringLiteral("settlementPrice"));
        auto* details = popup.findChild<QLabel*>(QStringLiteral("settlementDetails"));
        auto* notice = popup.findChild<QLabel*>(QStringLiteral("settlementNotice"));
        auto* filters = popup.findChild<QWidget*>(QStringLiteral("itemFilters"));
        auto* web = popup.findChild<QTableWidget*>();
        QVERIFY(tabs && price && details && notice && filters && web);
        QVERIFY(tabs->isVisible());
        QVERIFY(popup.showingSettlement());
        QVERIFY(!web->isVisible());
        QVERIFY(!filters->isVisible());
        popup.settlementLoading();
        QVERIFY(popup.settlementPending());
        popup.settlementDone(CurrencyExchange::Quote{2.4, 1280, QDateTime::currentDateTimeUtc(), false});
        QVERIFY(!popup.settlementPending());
        QCOMPARE(price->text(), QStringLiteral("개당 약 2.4 카오스"));
        QVERIFY(details->isVisible());

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString icon = dir.filePath(QStringLiteral("chaos.png"));
        QVERIFY(QFile::copy(QStringLiteral(":/icons/app.png"), icon));
        popup.setUnitIcon(QStringLiteral("카오스"), icon);
        QVERIFY(price->text().contains(QStringLiteral("<img")));
        QCOMPARE(price->accessibleName(), QStringLiteral("개당 약 2.4 카오스"));

        QSignalSpy requests(&popup, &MainPopup::priceCheckRequested);
        tabs->setCurrentIndex(1);
        QCOMPARE(requests.size(), 1);
        QVERIFY(web->isVisible());
        QVERIFY(filters->isVisible());
        QVERIFY(!price->isVisible());
        tabs->setCurrentIndex(0);
        popup.settlementDone(std::nullopt);
        QVERIFY(popup.showingSettlement()); // 수동으로 연 탭은 실패 이유를 그대로 표시
        popup.clearPrices();
        popup.settlementDone(std::nullopt);
        QCOMPARE(tabs->currentIndex(), 1);
        QVERIFY(web->isVisible());
        QVERIFY(notice->isVisible());

        cfg.exchangeSearch = false;
        QVERIFY(popup.syncConfig(cfg, Lang::Ko));
        popup.clearPrices();
        QVERIFY(!tabs->isVisible());
        QVERIFY(web->isVisible());
        cfg.exchangeSearch = true;
        item.exchangeId.clear();
        popup.showItem(item, &db, cfg, Lang::Ko);
        QVERIFY(!tabs->isVisible());
        QVERIFY(web->isVisible());
    }

    // #1: 한도 도달 시 로컬 기록이 충분하면 가장 오래된 요청 만료까지만, 부족하면 전체 주기, restricted>0 면 제재 시간
    void rateLimiterWindowWait()
    {
        const auto P = RateLimiter::Policy::Search;
        const QHash<QByteArray, QByteArray> hdrFull{
            {"X-Rate-Limit-Rules", "Ip"},
            {"X-Rate-Limit-Ip", "5:10:60"},
            {"X-Rate-Limit-Ip-State", "5:10:0"},
        };

        // 1) 로컬 기록이 5개 모두 있고 첫 요청이 8초 전 -> 약 2.25초만 대기 (10초 전체 차단 X)
        RateLimiter rl;
        const qint64 base = 1000000;
        for (int i = 0; i < 5; ++i)
            rl.record(P, base + i * 2000); // 0s, 2s, 4s, 6s, 8s
        const qint64 now = base + 8000;
        rl.update(P, [&](const QByteArray& k) { return hdrFull.value(k); }, now);
        const qint64 w = rl.waitMs(P, now);
        QVERIFY2(w >= 2000 && w <= 2500, qPrintable(QStringLiteral("expected ~2250ms, got %1").arg(w)));

        // 2) 로컬 기록이 부족(1개뿐)인데 서버가 cur=5 보고 -> 보수적으로 전체 주기(10초) 대기
        RateLimiter rlSparse;
        rlSparse.record(P, now);
        rlSparse.update(P, [&](const QByteArray& k) { return hdrFull.value(k); }, now);
        QVERIFY(rlSparse.waitMs(P, now) >= 9500);

        // 3) 서버 restricted=60 보고 -> 로컬 기록과 무관하게 60초 차단
        const QHash<QByteArray, QByteArray> hdrRestricted{
            {"X-Rate-Limit-Rules", "Ip"},
            {"X-Rate-Limit-Ip", "5:10:60"},
            {"X-Rate-Limit-Ip-State", "6:10:60"},
        };
        rl.update(P, [&](const QByteArray& k) { return hdrRestricted.value(k); }, now);
        QVERIFY(rl.waitMs(P, now) >= 59000);
    }

    void priceFooterKeptOnSameTextBaseline()
    {
        MainPopup popup(m_kw);
        QPalette palette = popup.palette();
        palette.setColor(QPalette::Window, Qt::black);
        palette.setColor(QPalette::WindowText, Qt::white);
        palette.setColor(QPalette::Text, Qt::white);
        popup.setPalette(palette);
        const QString digits = QStringLiteral("8888");
        const QString summary = digits + QStringLiteral(" 카오스");
        popup.priceDone(summary, digits);
        popup.show();
        QVERIFY(QTest::qWaitForWindowExposed(&popup));

        QLabel* count = nullptr;
        QLabel* price = nullptr;
        for (QLabel* label : popup.findChildren<QLabel*>()) {
            if (label->isVisible() && label->text() == digits)
                count = label;
            if (label->isVisible() && label->text() == summary)
                price = label;
        }
        QVERIFY(count && price);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage icon(20, 20, QImage::Format_RGB32);
        icon.fill(QColor(160, 100, 20)); // 흰 글자 픽셀만 찾을 때 제외하는 아이콘
        const QString path = dir.filePath(QStringLiteral("chaos.png"));
        QVERIFY(icon.save(path));
        popup.setUnitIcon(QStringLiteral("카오스"), path);
        QVERIFY(price->text().contains(QStringLiteral("<img")));
        QCoreApplication::processEvents();

        const QImage image = popup.grab().toImage();
        auto topInk = [&popup, &image](QLabel* label) {
            const QRect area(label->mapTo(&popup, QPoint()), label->size());
            const qreal scale = image.devicePixelRatio();
            for (int y = qRound(area.top() * scale); y < qRound((area.bottom() + 1) * scale); ++y) {
                for (int x = qRound(area.left() * scale); x < qRound((area.right() + 1) * scale); ++x) {
                    const QColor pixel = image.pixelColor(x, y);
                    if (pixel.red() > 180 && pixel.green() > 180 && pixel.blue() > 180)
                        return y;
                }
            }
            return -1;
        };
        const int countTop = topInk(count);
        const int priceTop = topInk(price);
        QVERIFY(countTop >= 0 && priceTop >= 0);
        const int delta = qAbs(countTop - priceTop);
        QVERIFY2(delta <= qCeil(popup.devicePixelRatioF()),
                 qPrintable(QStringLiteral("Footer text shifted by %1 pixels").arg(delta)));
    }

    // 레이트 리밋 잔여 횟수 계산(3개 버킷 중 병목 선택·서버 집계 반영·만료 회복) 및 팝업 하단 표시/툴팁 검증
    void rateLimiterStatusAndPopupDisplay()
    {
        RateLimiter rl;
        constexpr auto P = RateLimiter::Policy::Search;
        const qint64 t0 = 500000;

        // 초기(미사용): 3구간 중 가장 짧은 10초 버킷 5/5 표시
        auto s0 = rl.status(P, t0);
        QCOMPARE(s0.buckets.size(), 3);
        QCOMPARE(s0.remaining, 5);
        QCOMPARE(s0.limit, 5);
        QCOMPARE(s0.waitMs, 0);
        QVERIFY(!s0.hasActivity());

        // 1회 기록 -> 4/5 남음, 회복 타이머 ~10초
        rl.record(P, t0);
        auto s1 = rl.status(P, t0 + 1000);
        QCOMPARE(s1.remaining, 4);
        QCOMPARE(s1.limit, 5);
        QVERIFY(s1.hasActivity());
        QCOMPARE(s1.buckets[0].resetMs, 9000);

        // 서버 헤더로 1분 버킷이 14/15 사용(브라우저 검색 포함) 보고 -> 10초(4/5)보다 1분(1/15)이 병목으로 선택
        const QHash<QByteArray, QByteArray> hdr = {
            {"X-Rate-Limit-Rules", "Ip"},
            {"X-Rate-Limit-Ip", "5:10:60,15:60:300,30:300:1800"},
            {"X-Rate-Limit-Ip-State", "1:10:0,14:60:0,20:300:0"},
        };
        rl.update(P, [&](const QByteArray& k) { return hdr.value(k); }, t0 + 1000);
        auto s2 = rl.status(P, t0 + 2000);
        QVERIFY(s2.synced);
        QCOMPARE(s2.remaining, 1);
        QCOMPARE(s2.limit, 15);
        QCOMPARE(s2.period, 60);

        // 팝업 표시 검증: 여유(회색) -> 경고(주황, <=1) -> 대기(붉은 주황)
        MainPopup popup(m_kw);
        auto* lbl = popup.findChild<QLabel*>(QStringLiteral("rateLimitLabel"));
        // 팝업은 포커스를 안 뺏는 비활성 창이라 툴팁을 항상 보이게 해야 마우스를 올렸을 때 설명이 뜸
        QVERIFY(popup.testAttribute(Qt::WA_AlwaysShowToolTips));
        QVERIFY(lbl != nullptr);

        // 한 번도 안 썼을 때(5/5)도 구간 설명 툴팁
        popup.setRateLimitStatus(s0);
        QCOMPARE(lbl->text(), QStringLiteral("요청 가능 5/5"));
        QVERIFY2(lbl->toolTip().contains(QStringLiteral("10초: 0/5 사용 (5회 남음")), qPrintable(lbl->toolTip()));

        popup.setRateLimitStatus(s1);
        QVERIFY(!lbl->isHidden());
        QCOMPARE(lbl->text(), QStringLiteral("요청 가능 4/5"));
        QVERIFY(lbl->styleSheet().contains(QStringLiteral("#8e8e8e")));
        QVERIFY(lbl->toolTip().contains(QStringLiteral("10초: 1/5 사용 (4회 남음")));

        popup.setRateLimitStatus(s2);
        QCOMPARE(lbl->text(), QStringLiteral("요청 가능 1/15"));
        QVERIFY(lbl->styleSheet().contains(QStringLiteral("#d8a050")));
        QVERIFY(lbl->toolTip().contains(QStringLiteral("1분: 14/15 사용 (1회 남음")));
        QVERIFY(lbl->toolTip().contains(QStringLiteral("5분: 20/30 사용 (10회 남음")));

        // 차단 상태 -> "요청 대기 N초"
        rl.block(P, t0 + 10000);
        auto s3 = rl.status(P, t0 + 2500);
        QCOMPARE(s3.remaining, 0);
        QVERIFY(s3.waitMs > 7000);
        popup.setRateLimitStatus(s3);
        QCOMPARE(lbl->text(), QStringLiteral("요청 대기 8초"));
        QVERIFY(lbl->styleSheet().contains(QStringLiteral("#e07a6f")));

        QPushButton* trade = nullptr;
        for (auto* button : popup.findChildren<QPushButton*>()) {
            if (button->text() == QStringLiteral("거래소에서 찾기")) {
                trade = button;
                break;
            }
        }
        QVERIFY(trade);
        popup.setSearchBusy(true);
        QVERIFY(!trade->isEnabled());
        popup.setTradeRateLimited(true);
        QVERIFY(trade->isEnabled());
        QCOMPARE(trade->text(), QStringLiteral("거래소에서 직접 검색"));
        QSignalSpy openRequested(&popup, &MainPopup::openTradeRequested);
        trade->click();
        QCOMPARE(openRequested.count(), 1);
        popup.setTradeRateLimited(false);
        QVERIFY(!trade->isEnabled());
        popup.setSearchBusy(false);
        QVERIFY(trade->isEnabled());
        QCOMPARE(trade->text(), QStringLiteral("거래소에서 찾기"));
    }

    // #9: matchers.ndjson 이 없어도 matchers.tried 가 있으면 매 시작마다 stale 로 보지 않음
    void dataManagerMatchersTried()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        DataManager dm(tmp.path(), nullptr);
        const QString dir = dm.cacheDir(Game::Poe1, Lang::Ko);
        QVERIFY(QDir().mkpath(dir));
        QVERIFY(json::writeRaw(QDir(dir).filePath(QStringLiteral("stats.json")), QByteArrayLiteral("{\"result\":[]}")));
        QVERIFY(json::writeRaw(QDir(dir).filePath(QStringLiteral("updated.txt")),
                               QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toUtf8()));
        QVERIFY(dm.isStale(Game::Poe1, 7));

        QVERIFY(json::writeRaw(QDir(dir).filePath(QStringLiteral("matchers.tried")), QByteArrayLiteral("1")));
        QVERIFY(!dm.isStale(Game::Poe1, 7));
    }

    // 304 Not Modified 조건부 갱신, 부분 갱신, force 강제 갱신, 매 실행(0일) 30분 쿨다운 검증
    void dataManagerConditional304AndCooldown()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        DataManager dm(tmp.path(), nullptr);

        int mode = 0; // 0: 최초 200, 1: 전부 304, 2: leagues 만 200 + 나머지 304
        QVector<TradeClient::HttpCacheHeaders> seenHeaders;
        dm.setFetcherForTest([&](const QUrl& url, const TradeClient::HttpCacheHeaders& cache,
                                 TradeClient::ConditionalCallback cb) {
            seenHeaders.push_back(cache);
            const QString u = url.toString();
            const bool isMatcher = u.endsWith(QStringLiteral("stats.ndjson"));
            const bool isLeagues = u.endsWith(QStringLiteral("/leagues"));
            if (mode == 0) {
                if (isMatcher)
                    cb(200, QByteArrayLiteral("{\"ref\":\"test\"}\n"), {QStringLiteral("\"etag-m\""), {}}, {});
                else
                    cb(200, isLeagues ? QByteArrayLiteral("{\"result\":[{\"id\":\"OldLeague\"}]}")
                                      : QByteArrayLiteral("{\"result\":[]}"),
                       {{}, QStringLiteral("Mon, 30 Nov 2026 12:00:00 GMT")}, {});
            } else if (mode == 1) {
                cb(304, {}, cache, {});
            } else {
                if (isLeagues)
                    cb(200, QByteArrayLiteral("{\"result\":[{\"id\":\"NewLeague\"}]}"),
                       {{}, QStringLiteral("Mon, 30 Nov 2026 13:00:00 GMT")}, {});
                else
                    cb(304, {}, cache, {});
            }
        });

        // 1) 최초 200 -> ok=true, changed=true, meta.json 저장
        bool ok = false, changed = false;
        QString err;
        dm.update(Game::Poe1, [&](bool o, bool c, const QString& e) { ok = o; changed = c; err = e; });
        QVERIFY2(ok, qPrintable(err));
        QVERIFY(changed);
        const QString koDir = dm.cacheDir(Game::Poe1, Lang::Ko);
        QVERIFY(QFileInfo::exists(QDir(koDir).filePath(QStringLiteral("meta.json"))));
        QVERIFY(QFileInfo::exists(QDir(koDir).filePath(QStringLiteral("matchers.ndjson"))));
        // 고유 그림(APT/EE2 en/items.ndjson)은 영문 폴더에만
        const QString enDir = dm.cacheDir(Game::Poe1, Lang::En);
        QVERIFY(QFileInfo::exists(QDir(enDir).filePath(QStringLiteral("unique-art.ndjson"))));
        QVERIFY(!QFileInfo::exists(QDir(koDir).filePath(QStringLiteral("unique-art.ndjson"))));
        QCOMPARE(DataManager::uniqueArtUrl(Game::Poe1).toString(),
                 QStringLiteral("https://raw.githubusercontent.com/SnosMe/awakened-poe-trade/master/renderer/public/data/en/items.ndjson"));
        QVERIFY(DataManager::uniqueArtUrl(Game::Poe2).toString().contains(QStringLiteral("Kvan7/Exiled-Exchange-2")));

        // 매 실행(0일) 30분 쿨다운 검증
        const QDateTime updated = dm.updatedAt(Game::Poe1);
        QVERIFY(updated.isValid());
        QVERIFY(!dm.isStale(Game::Poe1, 0, updated.addSecs(DataManager::kEveryRunCooldownSecs - 1)));
        QVERIFY(dm.isStale(Game::Poe1, 0, updated.addSecs(DataManager::kEveryRunCooldownSecs)));

        // 2) 전부 304 -> 헤더 전달 확인, ok=true, changed=false, 기존 파일 보존
        seenHeaders.clear();
        mode = 1;
        ok = false;
        changed = true;
        dm.update(Game::Poe1, [&](bool o, bool c, const QString& e) { ok = o; changed = c; err = e; }, false);
        QVERIFY2(ok, qPrintable(err));
        QVERIFY(!changed);
        bool sawEtag = false, sawLastMod = false;
        for (const auto& h : seenHeaders) {
            sawEtag |= (h.etag == QStringLiteral("\"etag-m\""));
            sawLastMod |= (h.lastModified == QStringLiteral("Mon, 30 Nov 2026 12:00:00 GMT"));
        }
        QVERIFY(sawEtag);
        QVERIFY(sawLastMod);

        // 3) leagues 만 200 + 나머지 304 -> 새 leagues 반영 + 304 파일(stats/matchers) 유지, changed=true
        mode = 2;
        ok = false;
        changed = false;
        dm.update(Game::Poe1, [&](bool o, bool c, const QString& e) { ok = o; changed = c; err = e; }, false);
        QVERIFY2(ok, qPrintable(err));
        QVERIFY(changed);
        QJsonDocument leaguesDoc;
        QVERIFY(json::readFile(QDir(koDir).filePath(QStringLiteral("leagues.json")), &leaguesDoc));
        QCOMPARE(leaguesDoc.object().value(QStringLiteral("result")).toArray().first().toObject().value(QStringLiteral("id")).toString(),
                 QStringLiteral("NewLeague"));
        QVERIFY(QFileInfo::exists(QDir(koDir).filePath(QStringLiteral("stats.json"))));
        QVERIFY(QFileInfo::exists(QDir(koDir).filePath(QStringLiteral("matchers.ndjson"))));
        QVERIFY(QFileInfo::exists(QDir(enDir).filePath(QStringLiteral("unique-art.ndjson")))); // 304 그림도 유지

        // 4) force=true(수동 갱신)는 조건부 헤더를 보내지 않고 새로 내려받음
        seenHeaders.clear();
        mode = 0;
        ok = false;
        changed = false;
        dm.update(Game::Poe1, [&](bool o, bool c, const QString& e) { ok = o; changed = c; err = e; }, true);
        QVERIFY2(ok, qPrintable(err));
        QVERIFY(changed);
        for (const auto& h : seenHeaders) {
            QVERIFY(h.etag.isEmpty());
            QVERIFY(h.lastModified.isEmpty());
        }
    }

    // 필수 파일이 전부 304 이고 선택 파일(그림)만 실패해도 .tried 를 남겨 매 시작마다 다시 받지 않음
    void dataManagerAll304KeepsTriedForMissingOptional()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        DataManager dm(tmp.path(), nullptr);

        bool fail = false;
        dm.setFetcherForTest([&](const QUrl& url, const TradeClient::HttpCacheHeaders& cache,
                                 TradeClient::ConditionalCallback cb) {
            const QString u = url.toString();
            const bool isArt = u.endsWith(QStringLiteral("items.ndjson"));
            const bool isMatcher = u.endsWith(QStringLiteral("stats.ndjson"));
            if (fail) {
                if (isArt)
                    cb(0, {}, {}, QStringLiteral("Operation canceled"));
                else
                    cb(304, {}, cache, {});
            } else if (isArt || isMatcher) {
                cb(200, QByteArrayLiteral("{\"ref\":\"test\"}\n"), {QStringLiteral("\"etag-o\""), {}}, {});
            } else {
                cb(200, QByteArrayLiteral("{\"result\":[]}"), {QStringLiteral("\"etag-r\""), {}}, {});
            }
        });

        bool ok = false, changed = false;
        QString err;
        dm.update(Game::Poe1, [&](bool o, bool c, const QString& e) { ok = o; changed = c; err = e; });
        QVERIFY2(ok, qPrintable(err));

        // 예전 버전 캐시처럼 그림 파일이 없는 상태
        const QDir enDir(dm.cacheDir(Game::Poe1, Lang::En));
        QVERIFY(QFile::remove(enDir.filePath(QStringLiteral("unique-art.ndjson"))));
        QVERIFY(dm.isStale(Game::Poe1, 7));

        fail = true;
        ok = false;
        changed = true;
        dm.update(Game::Poe1, [&](bool o, bool c, const QString& e) { ok = o; changed = c; err = e; });
        QVERIFY2(ok, qPrintable(err));
        QVERIFY(!changed);
        QVERIFY(QFileInfo::exists(enDir.filePath(QStringLiteral("art.tried"))));
        QVERIFY(!dm.isStale(Game::Poe1, 7));
    }

    // 설정창이 열린 동안 데이터 업데이트로 리그가 바뀌면 OK 가 지난 리그로 되돌리지 않음
    void settingsDialogRefreshLeaguesAfterDataUpdate()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QDir d(tmp.path());
        QVERIFY(json::writeRaw(d.filePath(QStringLiteral("stats.json")),
                               QByteArrayLiteral("{\"result\":[{\"id\":\"explicit\",\"label\":\"Explicit\",\"entries\":"
                                                 "[{\"id\":\"explicit.stat_1\",\"text\":\"+# to maximum Life\"}]}]}")));
        QVERIFY(json::writeRaw(d.filePath(QStringLiteral("leagues.json")),
                               QByteArrayLiteral("{\"result\":[{\"id\":\"NewLeague\"},{\"id\":\"Standard\"}]}")));

        Config cfg = Config::defaults();
        cfg.league = QStringLiteral("OldLeague");
        GameDb dbs[2];
        CheckedStore chk;
        SettingsDialog dlg(cfg, dbs, &chk, {}, QStringLiteral("vtest"), QStringLiteral("지금 확인"));
        QCOMPARE(dlg.result().league, QStringLiteral("OldLeague"));

        // 업데이트 후 앱이 리그를 NewLeague 로 고침 -> 사용자가 안 건드린 콤보는 앱 값을 따름
        GameDb fresh;
        QVERIFY(fresh[Lang::En].load(tmp.path()));
        dlg.refreshLeagues(0, fresh, QStringLiteral("NewLeague"));
        QCOMPARE(dlg.result().league, QStringLiteral("NewLeague"));

        // 사용자가 목록에 있는 리그를 직접 고른 경우는 유지
        QComboBox* combo = nullptr;
        for (auto* c : dlg.findChildren<QComboBox*>()) {
            if (c->currentText() == QStringLiteral("NewLeague"))
                combo = c;
        }
        QVERIFY(combo);
        combo->setCurrentText(QStringLiteral("Standard"));
        dlg.refreshLeagues(0, fresh, QStringLiteral("NewLeague"));
        QCOMPARE(dlg.result().league, QStringLiteral("Standard"));
    }

    // #3, #12, #16: SettingsDialog 스크롤 영역, onlineleague 포함, 타락 콤보, 버튼 재활성화
    void settingsDialogFixes()
    {
        Config cfg = Config::defaults();
        QCOMPARE(cfg.dataMaxAgeDays, 0);
        cfg.tradeStatus = QStringLiteral("onlineleague");
        cfg.autoSelectCorrupt = QStringLiteral("no");
        GameDb dbs[2];
        CheckedStore chk;
        SettingsDialog dlg(cfg, dbs, &chk, {}, QStringLiteral("vtest"), QStringLiteral("지금 확인"));
        QCOMPARE(dlg.result().dataMaxAgeDays, 0);

        // GitHub 뱃지 버튼만 있고, 라이선스 문구 라벨은 없음 (README 에만)
        auto* gh = dlg.findChild<QToolButton*>(QStringLiteral("githubLink"));
        QVERIFY(gh);
        QVERIFY(!gh->icon().isNull());
        QCOMPARE(gh->text(), QStringLiteral("GitHub"));
        QVERIFY(!dlg.findChild<QLabel*>(QStringLiteral("aboutText")));
        if (qEnvironmentVariableIsSet("PTS_SHOT_DIR")) {
            dlg.resize(660, 900);
            dlg.show();
            QTest::qWait(100);
            for (QScrollArea* a : dlg.findChildren<QScrollArea*>())
                a->ensureWidgetVisible(gh);
            QTest::qWait(50);
            dlg.grab().save(qEnvironmentVariable("PTS_SHOT_DIR") + QStringLiteral("/settings_about.png"));
        }
        // 기본 탭이 QScrollArea 로 감싸여 있어야 함
        QVERIFY(!dlg.findChildren<QScrollArea*>().isEmpty());

        const Config out = dlg.result();
        QCOMPARE(out.tradeStatus, QStringLiteral("onlineleague"));
        QCOMPARE(out.autoSelectCorrupt, QStringLiteral("no"));
        QVERIFY(out.shortcuts.size() >= 2);
        QCOMPARE(out.shortcuts[0].game, QStringLiteral("poe1"));
        QCOMPARE(out.shortcuts[1].game, QStringLiteral("poe2"));

        // 업데이트 버튼 클릭 -> 비활성화 -> 완료 알림 -> 재활성화
        QPushButton* appBtn = nullptr;
        QPushButton* poe1Btn = nullptr;
        for (QPushButton* b : dlg.findChildren<QPushButton*>()) {
            if (b->text() == QStringLiteral("지금 확인"))
                appBtn = b;
            else if (b->text() == QStringLiteral("PoE1 데이터 갱신"))
                poe1Btn = b;
        }
        QVERIFY(appBtn != nullptr);
        QVERIFY(poe1Btn != nullptr);
        appBtn->click();
        QVERIFY(!appBtn->isEnabled());
        dlg.setAppUpdateFinished(QStringLiteral("지금 확인"));
        QVERIFY(appBtn->isEnabled());
        QCOMPARE(appBtn->text(), QStringLiteral("지금 확인"));

        poe1Btn->click();
        QVERIFY(!poe1Btn->isEnabled());
        dlg.setDataUpdateFinished(0);
        QVERIFY(poe1Btn->isEnabled());
    }

    void settingsWheelScrollsWithoutEditing()
    {
        GameDb dbs[2];
        SettingsDialog dlg(Config::defaults(), dbs, nullptr, {}, QStringLiteral("vtest"));
        dlg.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dlg));
        auto* scroll = dlg.findChild<QScrollArea*>();
        QVERIFY(scroll);
        const QSize frame = dlg.size() - scroll->maximumViewportSize();
        dlg.resize(scroll->widget()->sizeHint() + frame);
        QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(), 0);
        QTRY_COMPARE(scroll->verticalScrollBar()->maximum(), 0);

        auto* game = scroll->findChild<QComboBox*>();
        auto* spin = scroll->findChild<QSpinBox*>();
        QVERIFY(game && spin);
        const auto wheelDown = [](QWidget* field) {
            const QPoint pos = field->rect().center();
#if __has_include(<QtTest/qtestwheel.h>)
            QWidget* window = field->window();
            QTest::wheelEvent(window->windowHandle(), field->mapTo(window, pos), QPoint(0, -120));
#else
            QWheelEvent wheel(pos, field->mapToGlobal(pos), {}, QPoint(0, -120),
                              Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(field, &wheel);
#endif
        };

        dlg.resize(dlg.width(), 360);
        auto* bar = scroll->verticalScrollBar();
        QTRY_VERIFY(bar->maximum() > 0);
        bar->setValue(0);
        game->setCurrentIndex(0);
        game->setFocus();
        wheelDown(game);
        QCOMPARE(game->currentIndex(), 0);
#if __has_include(<QtTest/qtestwheel.h>)
        QVERIFY(bar->value() > 0);
#endif

        spin->setValue(spin->maximum());
        spin->setFocus();
        scroll->ensureWidgetVisible(spin);
        wheelDown(spin);
        QCOMPARE(spin->value(), spin->maximum());
    }

    // 떠 있는 팝업에 옵션 많은 아이템을 띄우면 창이 커져서 옵션 영역이 최소 높이로 눌리지 않아야 함
    // 팝업 안 콤보·입력칸·표에 포커스가 있어도 Esc 로 팝업이 닫혀야 함
    void escClosesPopupFromChildFocus()
    {
        MainPopup popup(m_kw);
        GameDb gdb;
        Config cfg = Config::defaults();
        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::Ko;
        it.rarityId = QStringLiteral("rare");
        it.rarityText = QStringLiteral("희귀");
        it.name = QStringLiteral("이름");
        it.type = QStringLiteral("반지");
        it.rawType = it.type;
        ParsedMod m;
        m.raw = m.text = m.shown = QStringLiteral("옵션");
        m.cands.push_back({0, QStringLiteral("explicit"), QStringLiteral("명시"), QStringLiteral("explicit.stat_1"), QJsonValue()});
        m.value = 10;
        m.min = 10;
        m.checked = true;
        it.mods.push_back(m);
        popup.showItem(it, &gdb, cfg, Lang::Ko);
        popup.show();
        QVERIFY(QTest::qWaitForWindowExposed(&popup));
        QList<QWidget*> targets;
        for (QComboBox* c : popup.findChildren<QComboBox*>())
            if (c->isVisible())
                targets << c;
        for (QLineEdit* e : popup.findChildren<QLineEdit*>())
            if (e->isVisible())
                targets << e;
        for (QTableWidget* t : popup.findChildren<QTableWidget*>())
            targets << t;
        QVERIFY(targets.size() >= 3);
        for (QWidget* w : targets) {
            popup.show();
            QVERIFY(popup.isVisible());
            w->setFocus();
            QTest::keyClick(w, Qt::Key_Escape);
            QVERIFY2(!popup.isVisible(), qPrintable(QString::fromLatin1(w->metaObject()->className())));
        }
    }

    void popupGrowsForManyRows()
    {
        MainPopup popup(m_kw);
        GameDb gdb;
        Config cfg = Config::defaults();
        ParsedItem small;
        small.game = Game::Poe1;
        small.lang = Lang::Ko;
        small.rarityId = QStringLiteral("rare");
        small.rarityText = QStringLiteral("희귀");
        small.name = QStringLiteral("작은 아이템");
        small.type = QStringLiteral("반지");
        small.rawType = small.type;
        popup.showItem(small, &gdb, cfg, Lang::Ko);
        popup.fitToAvailableHeight(1000);
        popup.show();
        QVERIFY(QTest::qWaitForWindowExposed(&popup));
        QCoreApplication::processEvents();
        const int before = popup.height();

        ParsedItem big = small;
        big.name = QStringLiteral("옵션 많은 아이템");
        for (int i = 0; i < 10; ++i) {
            ParsedMod m;
            m.raw = m.text = m.shown = QStringLiteral("검색할 수 없는 옵션 %1").arg(i);
            m.unmatched = true;
            m.lockedOff = true;
            big.mods.push_back(m);
        }
        // Application 처럼 다시 띄우되, 창 크기는 예약된 다시 맞춤에 맡김
        popup.showItem(big, &gdb, cfg, Lang::Ko);
        QTest::qWait(50);
        QScrollArea* scroll = nullptr;
        for (QScrollArea* a : popup.findChildren<QScrollArea*>()) {
            if (a->maximumHeight() < QWIDGETSIZE_MAX)
                scroll = a;
        }
        QVERIFY(scroll);
        QVERIFY2(popup.height() > before, qPrintable(QStringLiteral("height %1 -> %2").arg(before).arg(popup.height())));
        QVERIFY2(scroll->height() >= scroll->maximumHeight() - 2,
                 qPrintable(QStringLiteral("scroll %1 / max %2").arg(scroll->height()).arg(scroll->maximumHeight())));
    }

    // 옵션 많은 아이템(속성 + 옵션 20줄)은 화면이 넉넉하면 스크롤 없이 다 보이고, 작은 화면에선 창 높이 안에서 스크롤
    void highAffixItemFitsWithoutScrolling()
    {
        GameDb gdb;
        Config cfg = Config::defaults();
        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::Ko;
        it.rarityId = QStringLiteral("rare");
        it.rarityText = QStringLiteral("희귀");
        it.name = QStringLiteral("옵션 많은 마법봉");
        it.type = QStringLiteral("마법봉");
        it.rawType = it.type;
        it.isGear = true;
        it.synthesised = true;
        for (int i = 0; i < 20; ++i) {
            ParsedMod m;
            m.raw = m.text = m.shown = QStringLiteral("옵션 %1").arg(i); // 한 줄짜리 옵션 20줄
            m.unmatched = true;
            m.lockedOff = true;
            it.mods.push_back(m);
        }
        auto filterScroll = [](MainPopup& p) {
            QScrollArea* scroll = nullptr;
            for (QScrollArea* a : p.findChildren<QScrollArea*>()) {
                if (a->maximumHeight() < QWIDGETSIZE_MAX)
                    scroll = a;
            }
            return scroll;
        };

        // 1440p 급 화면: 옵션 영역이 내용 전부를 담고 스크롤바 없음
        {
            MainPopup popup(m_kw);
            popup.showItem(it, &gdb, cfg, Lang::Ko);
            popup.fitToAvailableHeight(1040);
            popup.show();
            QVERIFY(QTest::qWaitForWindowExposed(&popup));
            QTest::qWait(50);
            QScrollArea* scroll = filterScroll(popup);
            QVERIFY(scroll);
            QVERIFY2(scroll->maximumHeight() > 420, qPrintable(QStringLiteral("cap %1").arg(scroll->maximumHeight())));
            QVERIFY2(popup.height() <= 1040, qPrintable(QStringLiteral("popup %1").arg(popup.height())));
            QVERIFY2(scroll->height() >= scroll->maximumHeight() - 2,
                     qPrintable(QStringLiteral("scroll %1 / max %2").arg(scroll->height()).arg(scroll->maximumHeight())));
            QVERIFY2(scroll->widget()->height() <= scroll->viewport()->height(),
                     qPrintable(QStringLiteral("content %1 > viewport %2")
                                    .arg(scroll->widget()->height())
                                    .arg(scroll->viewport()->height())));
            QVERIFY(!scroll->verticalScrollBar()->isVisible());
            QVERIFY2(scroll->widget()->height() > 420, "content should exceed the old fixed 420px cap");
        }
        // 작은 화면: 창은 화면 높이를 넘지 않고 옵션 영역은 스크롤
        {
            MainPopup popup(m_kw);
            popup.showItem(it, &gdb, cfg, Lang::Ko);
            popup.fitToAvailableHeight(700);
            popup.show();
            QVERIFY(QTest::qWaitForWindowExposed(&popup));
            QTest::qWait(50);
            QScrollArea* scroll = filterScroll(popup);
            QVERIFY(scroll);
            QVERIFY2(popup.height() <= 700, qPrintable(QStringLiteral("popup %1").arg(popup.height())));
            QVERIFY2(scroll->verticalScrollBar()->maximum() > 0, "expected scrolling on small screen");
        }
    }

    // 헤더 배지: 분열/결합은 양쪽, 엘드리치는 하나씩 나눠서. 누르면 검색 조건을 켜고 끔
    void headerBadgeTogglesAndSymmetry()
    {
        GameDb gdb;
        Config cfg = Config::defaults();
        auto gear = [](const QString& name) {
            ParsedItem it;
            it.game = Game::Poe1;
            it.lang = Lang::Ko;
            it.rarityId = QStringLiteral("rare");
            it.rarityText = QStringLiteral("희귀");
            it.name = name;
            it.type = QStringLiteral("반지");
            it.rawType = it.type;
            it.isGear = true;
            return it;
        };
        auto buttons = [](MainPopup& p, const QString& name, const QString& side = QString()) {
            QList<QToolButton*> out;
            for (QToolButton* b : p.findChildren<QToolButton*>(name)) {
                if (side.isEmpty() || b->property("badgeSide").toString() == side)
                    out << b;
            }
            return out;
        };

        // 1) 분열 + 작열 + 포식자: 왼쪽 [분열, 작열] / 오른쪽 [포식자, 분열]
        {
            MainPopup popup(m_kw);
            ParsedItem it = gear(QStringLiteral("경악의 손바닥"));
            it.fractured = it.searing = it.tangled = true;
            popup.showItem(it, &gdb, cfg, Lang::Ko);
            const auto frac = buttons(popup, QStringLiteral("badgeBtn_fractured"));
            QCOMPARE(frac.size(), 2);
            QCOMPARE(buttons(popup, QStringLiteral("badgeBtn_fractured"), QStringLiteral("left")).size(), 1);
            QCOMPARE(buttons(popup, QStringLiteral("badgeBtn_fractured"), QStringLiteral("right")).size(), 1);
            QCOMPARE(buttons(popup, QStringLiteral("badgeBtn_searing")).size(), 1);
            QCOMPARE(buttons(popup, QStringLiteral("badgeBtn_searing"), QStringLiteral("left")).size(), 1);
            QCOMPARE(buttons(popup, QStringLiteral("badgeBtn_tangled")).size(), 1);
            QCOMPARE(buttons(popup, QStringLiteral("badgeBtn_tangled"), QStringLiteral("right")).size(), 1);
            for (QLabel* l : popup.findChildren<QLabel*>())
                QVERIFY2(l->isHidden() || l->text() != QStringLiteral("엘드리치"), "old eldritch row still shown");
            // 바깥 = 분열, 안쪽 = 작열 / 포식자
            QWidget* leftBox = buttons(popup, QStringLiteral("badgeBtn_searing")).first()->parentWidget();
            QWidget* rightBox = buttons(popup, QStringLiteral("badgeBtn_tangled")).first()->parentWidget();
            QCOMPARE(leftBox->layout()->itemAt(0)->widget()->objectName(), QStringLiteral("badgeBtn_fractured"));
            QCOMPARE(rightBox->layout()->itemAt(1)->widget()->objectName(), QStringLiteral("badgeBtn_fractured"));
            QCOMPARE(leftBox->width(), rightBox->width());

            ItemFilterState st = popup.searchSnapshot().state;
            QVERIFY(!st.searing);
            QVERIFY(!st.tangled);
            QVERIFY(!st.fractured);

            QSignalSpy spy(&popup, &MainPopup::priceFiltersChanged);
            buttons(popup, QStringLiteral("badgeBtn_searing")).first()->click();
            st = popup.searchSnapshot().state;
            QVERIFY(st.searing);
            QVERIFY(!st.tangled);
            QCOMPARE(spy.count(), 1);
            QVERIFY(buttons(popup, QStringLiteral("badgeBtn_searing")).first()->isChecked());

            buttons(popup, QStringLiteral("badgeBtn_tangled")).first()->click();
            st = popup.searchSnapshot().state;
            QVERIFY(st.tangled);
            QVERIFY(st.searing);

            frac[0]->click();
            QVERIFY(popup.searchSnapshot().state.fractured);
            QVERIFY(frac[0]->isChecked());
            QVERIFY(frac[1]->isChecked());
            frac[1]->click();
            QVERIFY(!popup.searchSnapshot().state.fractured);
            QVERIFY(!frac[0]->isChecked());
            QVERIFY(!frac[1]->isChecked());
            QCOMPARE(spy.count(), 4);
        }

        // 2) 결합만: 양쪽에 결합. 기본 꺼짐, 결합 체크는 없고 헤더 배지로만 켜고 끔
        {
            MainPopup popup(m_kw);
            ParsedItem it = gear(QStringLiteral("괴로운 나뭇가지"));
            it.synthesised = true;
            popup.showItem(it, &gdb, cfg, Lang::Ko);
            const auto syn = buttons(popup, QStringLiteral("badgeBtn_synthesised"));
            QCOMPARE(syn.size(), 2);
            QCOMPARE(buttons(popup, QStringLiteral("badgeBtn_synthesised"), QStringLiteral("left")).size(), 1);
            for (QCheckBox* c : popup.findChildren<QCheckBox*>())
                QVERIFY2(c->isHidden() || c->text() != QStringLiteral("결합"), "synthesised checkbox still shown on gear");
            QVERIFY(!popup.searchSnapshot().state.synthesised);
            QVERIFY(!syn[0]->isChecked());
            QVERIFY(!syn[1]->isChecked());

            syn[1]->click();
            QVERIFY(popup.searchSnapshot().state.synthesised);
            QVERIFY(syn[0]->isChecked());
            QVERIFY(syn[1]->isChecked());
            syn[0]->click();
            QVERIFY(!popup.searchSnapshot().state.synthesised);
            QVERIFY(!syn[0]->isChecked());
            QVERIFY(!syn[1]->isChecked());

            // 3) 아이콘: 중복 없이 한 번만 요청, 붙이면 아이콘 모드
            const auto sources = popup.badgeIconSources();
            QCOMPARE(sources.size(), 1);
            QCOMPARE(sources[0].first, QStringLiteral("synthesised"));
            QTemporaryDir dir;
            QVERIFY(dir.isValid());
            const QString png = dir.filePath(QStringLiteral("syn.png"));
            QPixmap pm(27, 27);
            pm.fill(Qt::cyan);
            QVERIFY(pm.save(png));
            popup.setBadgeSymbol(QStringLiteral("synthesised"), png);
            for (QToolButton* b : syn) {
                QVERIFY(!b->icon().isNull());
                QVERIFY(b->text().isEmpty());
            }
        }

        // 4) 영향 둘: 왼쪽 첫째 / 오른쪽 둘째. 영향 콤보 없이 헤더 배지로만 켜고 끔
        {
            MainPopup popup(m_kw);
            ParsedItem it = gear(QStringLiteral("영향 반지"));
            it.influences = {0, 1};
            popup.showItem(it, &gdb, cfg, Lang::Ko);
            const auto a = buttons(popup, QStringLiteral("badgeBtn_infl_0"), QStringLiteral("left"));
            const auto b = buttons(popup, QStringLiteral("badgeBtn_infl_1"), QStringLiteral("right"));
            QCOMPARE(a.size(), 1);
            QCOMPARE(b.size(), 1);
            QCOMPARE(buttons(popup, QStringLiteral("badgeBtn_infl_0")).size(), 1);
            QCOMPARE(popup.searchSnapshot().state.influences, (QVector<int>{0, 1}));
            // 켜짐: 1px 테두리 (2px 아님), 켜짐/꺼짐 크기 같음
            QVERIFY(a[0]->isChecked());
            QVERIFY(a[0]->styleSheet().contains(QStringLiteral("border:1px solid")));
            QVERIFY(!a[0]->styleSheet().contains(QStringLiteral("border:2px")));
            const QSize onSize = a[0]->sizeHint();
            QSignalSpy spy(&popup, &MainPopup::priceFiltersChanged);
            a[0]->click();
            QCOMPARE(spy.count(), 1);
            QCOMPARE(popup.searchSnapshot().state.influences, (QVector<int>{1}));
            QVERIFY(!a[0]->isChecked());
            QVERIFY(b[0]->isChecked());
            QVERIFY(a[0]->styleSheet().contains(QStringLiteral("border:1px solid")));
            QCOMPARE(a[0]->sizeHint(), onSize);
            // 둘 다 끄면 영향 조건 없음 (거래소 "모두")
            b[0]->click();
            QVERIFY(popup.searchSnapshot().state.influences.isEmpty());
            QVERIFY(!b[0]->isChecked());
            // 다시 켜도 아이템 배지 순서 유지
            b[0]->click();
            a[0]->click();
            QCOMPARE(popup.searchSnapshot().state.influences, (QVector<int>{0, 1}));
            QVERIFY(a[0]->isChecked());
            QVERIFY(b[0]->isChecked());
        }
    }

    // 아래 영향 콤보는 없앰 (헤더 배지로만)
    void noInfluenceCombos()
    {
        MainPopup popup(m_kw);
        GameDb gdb;
        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::Ko;
        it.rarityId = QStringLiteral("rare");
        it.rarityText = QStringLiteral("희귀");
        it.name = QStringLiteral("영향 반지");
        it.type = QStringLiteral("반지");
        it.rawType = it.type;
        it.isGear = true;
        it.influences = {0};
        popup.showItem(it, &gdb, Config::defaults(), Lang::Ko);
        for (QComboBox* c : popup.findChildren<QComboBox*>()) {
            for (int k = 0; k < c->count(); ++k)
                QVERIFY2(c->itemText(k) != QStringLiteral("영향 없음"), "influence combo still exists");
        }
    }

    // 콤보 첫 항목은 거래소 사이트처럼 "모두"
    void comboAllLabels()
    {
        MainPopup popup(m_kw);
        GameDb gdb;
        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::Ko;
        it.rarityId = QStringLiteral("unique");
        it.rarityText = QStringLiteral("고유");
        it.name = QStringLiteral("고유 반지");
        it.type = QStringLiteral("반지");
        it.rawType = it.type;
        it.isGear = true;
        popup.showItem(it, &gdb, Config::defaults(), Lang::Ko);
        for (QComboBox* c : popup.findChildren<QComboBox*>()) {
            for (int k = 0; k < c->count(); ++k)
                QVERIFY2(!c->itemText(k).contains(QStringLiteral("무관")), qPrintable(c->itemText(k)));
        }
        // 타락 / 삿된은 속성 칸 이름이 붙어서 콤보는 "모두"만
        for (const char* name : {"타락", "삿된 아이템"}) {
            PropRow* row = propRowNamed(popup, QString::fromUtf8(name));
            QVERIFY2(row, name);
            auto* combo = row->findChild<QComboBox*>();
            QVERIFY2(combo && combo->itemText(0) == QStringLiteral("모두"), name);
        }
    }

    // 속성 줄 2열: 보이는 줄만 짝 지어 배치, 이름 폭이 같아 값이 같은 X 에서 시작, 옵션 머리줄은 구분선 아래
    void propRowsTwoColumns()
    {
        MainPopup popup(m_kw);
        GameDb gdb;
        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::Ko;
        it.rarityId = QStringLiteral("rare");
        it.rarityText = QStringLiteral("희귀");
        it.name = QStringLiteral("2열 갑옷");
        it.type = QStringLiteral("판금 갑옷");
        it.rawType = it.type;
        it.isGear = true;
        it.itemLevel = 84;
        it.quality = 20;
        it.sockets = 6;
        it.links = 6;
        it.props = {{QStringLiteral("ar"), 1200, true}, {QStringLiteral("es"), 300, false}};
        for (int i = 0; i < 3; ++i) {
            ParsedMod m;
            m.raw = m.text = m.shown = QStringLiteral("옵션 %1").arg(i);
            m.unmatched = true;
            m.lockedOff = true;
            it.mods.push_back(m);
        }
        popup.showItem(it, &gdb, Config::defaults(), Lang::Ko);
        popup.fitToAvailableHeight(1040);
        popup.show();
        QVERIFY(QTest::qWaitForWindowExposed(&popup));
        QTest::qWait(50);

        QList<PropRow*> shown;
        for (PropRow* r : popup.findChildren<PropRow*>()) {
            if (r->isVisible())
                shown << r;
        }
        // 희귀도 | 분열 없음, 레벨 | 퀄리티, 홈 | 링크, 방어도 | 에너지 보호막, 타락
        QCOMPARE(shown.size(), 9);
        QWidget* propBox = shown.first()->parentWidget();
        auto* grid = qobject_cast<QGridLayout*>(propBox->layout());
        QVERIFY(grid);
        QSet<int> lefts;
        int rows = 0;
        for (PropRow* r : shown) {
            int row = 0, col = 0, rs = 0, cs = 0;
            const int idx = grid->indexOf(r);
            QVERIFY(idx >= 0);
            grid->getItemPosition(idx, &row, &col, &rs, &cs);
            rows = qMax(rows, row + 1);
            lefts << r->x();
        }
        QCOMPARE(rows, 5);
        QCOMPARE(lefts.size(), 2); // 두 열
        // 모든 줄 이름 칸 폭이 같음 -> 값(ToggleLabel) 시작 X 가 열 안에서 같음
        QSet<int> labelW, valueX;
        for (PropRow* r : shown) {
            QLabel* name = r->findChild<QLabel*>(QString(), Qt::FindDirectChildrenOnly);
            QVERIFY(name);
            labelW << name->width();
            for (QWidget* w : r->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) {
                if (w != name && w->inherits("pts::ToggleLabel"))
                    valueX << w->x();
            }
        }
        QCOMPARE(labelW.size(), 1);
        QVERIFY(*labelW.begin() >= 48 && *labelW.begin() <= 120);
        QCOMPARE(valueX.size(), 1);
        // 최소/최대 자리 안내
        QCOMPARE(shown[2]->minEdit()->placeholderText(), QStringLiteral("최소"));
        QCOMPARE(shown[2]->maxEdit()->placeholderText(), QStringLiteral("최대"));

        // 옵션 머리줄: 옵션 영역 안, 구분선 바로 아래
        QWidget* header = popup.findChild<QWidget*>(QStringLiteral("filterHeader"));
        QVERIFY(header);
        QVERIFY(header->isVisible());
        QWidget* rowsBox = propBox->parentWidget();
        QCOMPARE(header->parentWidget(), rowsBox);
        auto* vl = qobject_cast<QVBoxLayout*>(rowsBox->layout());
        QVERIFY(vl);
        const QList<FilterRow*> options = rowsBox->findChildren<FilterRow*>(QString(), Qt::FindDirectChildrenOnly);
        QCOMPARE(options.size(), 3);
        auto* scroll = qobject_cast<QScrollArea*>(rowsBox->parentWidget()->parentWidget());
        QVERIFY(scroll);
        const int lastOptionBottom = options.last()->mapTo(scroll->viewport(), QPoint(0, options.last()->height())).y();
        const int bottomGap = scroll->viewport()->height() - lastOptionBottom;
        QVERIFY2(bottomGap >= 0 && bottomGap <= vl->spacing(),
                 qPrintable(QStringLiteral("blank option area: %1 px").arg(bottomGap)));
        QCOMPARE(vl->indexOf(propBox), 0);
        QVERIFY(!rowsBox->findChild<QWidget*>(QStringLiteral("itemSearchOptions"))); // 따로 있던 조건 줄은 없어짐
        QCOMPARE(vl->indexOf(header), 2);
        QVERIFY(vl->itemAt(1)->widget()->isVisible()); // 구분선
        QVERIFY(header->y() > vl->itemAt(1)->widget()->y());
        QVERIFY(qobject_cast<FilterRow*>(vl->itemAt(3)->widget()));
        // 범위 콤보는 옵션 머리줄의 "최소" 바로 왼쪽
        QComboBox* range = header->findChild<QComboBox*>();
        QVERIFY(range && range->isVisible());
        QCOMPARE(range->itemText(0), QStringLiteral("일치"));
        QLabel* minHeader = nullptr;
        for (QLabel* l : header->findChildren<QLabel*>()) {
            if (l->text() == QStringLiteral("최소"))
                minHeader = l;
        }
        QVERIFY(minHeader && range->geometry().right() < minHeader->x());
        // 속성 영역 높이: 5줄 높이만큼 (9줄 세로 나열보다 훨씬 낮음)
        const int rowH = shown.first()->sizeHint().height();
        QVERIFY2(propBox->height() <= 5 * rowH + 4 * grid->verticalSpacing() + 4,
                 qPrintable(QStringLiteral("prop height %1 row %2").arg(propBox->height()).arg(rowH)));
    }

    void selectAllFollowsOptionChecks()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QVERIFY(json::writeRaw(tmp.filePath(QStringLiteral("stats.json")), QByteArrayLiteral(R"json(
            {"result":[{"id":"pseudo","label":"유사","entries":[
                {"id":"pseudo.pseudo_number_of_unrevealed_prefix_mods","text":"# 드러나지 않은 접두어 속성"},
                {"id":"pseudo.pseudo_number_of_unrevealed_suffix_mods","text":"# 드러나지 않은 접미어 속성"}
            ]}]}
        )json")));
        GameDb dbs[2];
        GameDb& gdb = dbs[gi(Game::Poe2)];
        QVERIFY(gdb[Lang::Ko].load(tmp.path()));
        ItemParser parser(m_kw, dbs, nullptr);
        const auto item = parser.parse(QStringLiteral(
            "아이템 종류: 주얼\n아이템 희귀도: 고유\n우물의 심장\n다이아몬드\n--------\n아이템 레벨: 81\n--------\n"
            "{ 접두어 속성 부여 \"\" }\n훼손된 접두어\n{ 접두어 속성 부여 \"\" }\n훼손된 접두어\n"
            "{ 접미어 속성 부여 \"\" }\n훼손된 접미어\n{ 접미어 속성 부여 \"\" }\n훼손된 접미어\n"),
            Game::Poe2, ParseOptions{});
        QVERIFY(item);
        QCOMPARE(item->mods.size(), 4);
        for (const ParsedMod& mod : item->mods)
            QVERIFY(!mod.checked);

        MainPopup popup(m_kw);
        popup.showItem(*item, &gdb, Config::defaults(), Lang::Ko);
        QWidget* header = popup.findChild<QWidget*>(QStringLiteral("filterHeader"));
        QVERIFY(header);
        auto* all = header->findChild<ToggleLabel*>();
        QVERIFY(all && !all->isHidden());
        QVERIFY(!all->isChecked());

        QTest::mouseClick(all, Qt::LeftButton);
        QVERIFY(all->isChecked());
        for (const ParsedMod& mod : popup.collectItem().mods)
            QVERIFY(mod.checked);

        auto* first = popup.findChild<FilterRow*>();
        QVERIFY(first);
        first->setChecked(false);
        QVERIFY(!all->isChecked());
        QTest::mouseClick(all, Qt::LeftButton);
        QVERIFY(popup.collectItem().mods.first().checked);
        QTest::mouseClick(all, Qt::LeftButton);
        QVERIFY(!all->isChecked());
        for (const ParsedMod& mod : popup.collectItem().mods)
            QVERIFY(!mod.checked);
    }

    void rememberedOptionsReturnOnNextSearch()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QVERIFY(json::writeRaw(tmp.filePath(QStringLiteral("stats.json")), QByteArrayLiteral(R"json(
            {"result":[
                {"id":"implicit","entries":[{"id":"implicit.stat_9001","text":"+# to Intelligence"}]},
                {"id":"explicit","entries":[{"id":"explicit.stat_9002","text":"#% increased Stun Threshold"}]}
            ]}
        )json")));
        GameDb dbs[2];
        GameDb& gdb = dbs[gi(Game::Poe2)];
        QVERIFY(gdb[Lang::En].load(tmp.path()));
        const QString path = tmp.filePath(QStringLiteral("Checked.txt"));
        CheckedStore checked;
        checked.load(path);
        ItemParser parser(m_kw, dbs, &checked);
        const QString clip = QStringLiteral(
            "Item Class: Body Armours\nRarity: Rare\n%1\nTest Plate\n--------\nItem Level: 80\n--------\n"
            "{ Implicit Modifier }\n+12 to Intelligence\n"
            "{ Suffix Modifier \"of Resolve\" (Tier: 3) }\n25% increased Stun Threshold\n");
        const auto first = parser.parse(clip.arg(QStringLiteral("Havoc Shell")), Game::Poe2, {});
        QVERIFY(first);
        QCOMPARE(first->top, QStringLiteral("armour"));
        QCOMPARE(first->mods.size(), 2);
        QCOMPARE(first->mods[0].modType, QStringLiteral("implicit"));
        QCOMPARE(first->mods[1].tier, 3);

        MainPopup popup(m_kw);
        connect(&popup, &MainPopup::rememberToggled, &popup, [&](const QString& id, const QString& top, bool on) {
            checked.toggle(id, top, on);
            QVERIFY(checked.save());
        });
        popup.showItem(*first, &gdb, Config::defaults(), Lang::En);
        const auto rows = popup.findChildren<FilterRow*>();
        QCOMPARE(rows.size(), 2);
        for (FilterRow* row : rows) {
            QVERIFY(!row->isChecked());
            auto* label = row->findChild<ToggleLabel*>();
            QVERIFY(label);
            QTest::mouseClick(label, Qt::RightButton);
            QVERIFY(row->isChecked());
        }
        QComboBox* preset = nullptr;
        for (auto* combo : popup.findChildren<QComboBox*>()) {
            if (combo->findText(QStringLiteral("프리셋: 베이스")) >= 0) {
                preset = combo;
                break;
            }
        }
        QVERIFY(preset);
        preset->setCurrentIndex(preset->findData(static_cast<int>(Preset::Base)));
        for (const ParsedMod& mod : popup.collectItem().mods)
            QVERIFY(!mod.checked);
        preset->setCurrentIndex(preset->findData(static_cast<int>(Preset::Default)));
        for (const ParsedMod& mod : popup.collectItem().mods)
            QVERIFY(mod.checked);

        QVERIFY(checked.load(path));
        QCOMPARE(checked.entries().size(), 2);
        const auto next = parser.parse(clip.arg(QStringLiteral("Viper Shell")), Game::Poe2, {});
        QVERIFY(next);
        QCOMPARE(next->mods.size(), 2);
        popup.showItem(*next, &gdb, Config::defaults(), Lang::En);
        const auto snapshot = popup.searchSnapshot();
        for (const ParsedMod& mod : snapshot.item.mods)
            QVERIFY(mod.autoChecked && mod.checked);
        const auto context = snapshot.requestContext(QStringLiteral("Standard"), false);
        const auto query = buildTradeQuery(snapshot.item, snapshot.state, m_kw, &gdb, context).query;
        const auto groups = query.value(QStringLiteral("query")).toObject().value(QStringLiteral("stats")).toArray();
        QVERIFY(!groups.isEmpty());
        const auto filters = groups.first().toObject().value(QStringLiteral("filters")).toArray();
        QCOMPARE(filters.size(), 2);
        QCOMPARE(filters[0].toObject().value(QStringLiteral("id")).toString(), QStringLiteral("implicit.stat_9001"));
        QCOMPARE(filters[1].toObject().value(QStringLiteral("id")).toString(), QStringLiteral("explicit.stat_9002"));

        for (const ParsedMod& mod : applyPreset(*next, Preset::Exact, 0, nullptr).mods)
            QVERIFY(mod.checked);
    }

    // 코드 점검(v0.0.48): 값 완화를 바꿔도 손으로 바꾼 체크는 유지, 일반/교환 줄은 따로, 새 아이템은 "더 불러오기" 상태를 물려받지 않음
    void auditPopupFixes()
    {
        MainPopup popup(m_kw);
        GameDb gdb;
        Config cfg = Config::defaults();
        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::Ko;
        it.rarityId = QStringLiteral("rare");
        it.rarityText = QStringLiteral("희귀");
        it.name = QStringLiteral("점검 반지");
        it.type = QStringLiteral("반지");
        it.rawType = it.type;
        for (int i = 0; i < 2; ++i) {
            ParsedMod m;
            m.raw = m.text = m.shown = QStringLiteral("옵션 %1 +50").arg(i);
            m.statKey = QStringLiteral("stat_%1").arg(900000 + i);
            ModCandidate c;
            c.group = QStringLiteral("explicit");
            c.label = QStringLiteral("일반");
            c.id = QStringLiteral("explicit.") + m.statKey;
            m.cands.push_back(c);
            m.value = 50;
            m.checked = true;
            it.mods.push_back(m);
        }
        popup.showItem(it, &gdb, cfg, Lang::Ko);
        auto rows = popup.findChildren<FilterRow*>();
        QVERIFY(rows.size() >= 2);
        FilterRow* row = nullptr;
        for (FilterRow* r : rows) {
            ParsedMod m;
            r->apply(m);
            if (r->isCheckable() && m.checked) {
                row = r;
                break;
            }
        }
        QVERIFY(row);
        row->setChecked(false);
        QComboBox* range = nullptr;
        for (QComboBox* c : popup.findChildren<QComboBox*>()) {
            if (c->findText(QStringLiteral("일치")) >= 0 && c->count() >= 2)
                range = c;
        }
        QVERIFY(range);
        range->setCurrentIndex(range->currentIndex() == 0 ? 1 : 0);
        const SearchSnapshot snapshot = popup.searchSnapshot();
        QCOMPARE(snapshot.item.mods.size(), 2);
        QVERIFY(snapshot.item.mods[0].checked != snapshot.item.mods[1].checked);
        const double expected = range->currentIndex() == 0 ? 50.0 : 45.0;
        for (const ParsedMod& mod : snapshot.item.mods)
            QCOMPARE(mod.min.value_or(-1), expected);

        // 가격·판매자가 같아도 일반/교환 줄은 묶지 않음, 완전히 같은 줄은 ×2 로 묶음
        popup.priceColumns();
        auto priceRow = [](const QString& kind, const QString& ago) {
            PriceRow r;
            r.priceText = QStringLiteral("10 카오스");
            r.kindText = kind;
            r.isExchange = kind == QStringLiteral("교환");
            r.agoText = ago;
            r.account = QStringLiteral("seller");
            r.online = 1;
            r.amount = 10;
            r.currency = QStringLiteral("chaos");
            return r;
        };
        popup.priceAddRow(priceRow(QStringLiteral("일반"), QStringLiteral("1분")));
        popup.priceAddRow(priceRow(QStringLiteral("교환"), QStringLiteral("1분")));
        popup.priceAddRow(priceRow(QStringLiteral("교환"), QStringLiteral("2분")));
        QTableWidget* table = popup.findChild<QTableWidget*>();
        QVERIFY(table);
        QCOMPARE(table->rowCount(), 2);

        // 더 불러올 매물이 있던 상태에서 새 아이템을 띄우면 휠로 "더 불러오기"가 나가면 안 됨
        popup.pricePageStatus(true, 20, 100);
        popup.showItem(it, &gdb, cfg, Lang::Ko);
        QSignalSpy more(&popup, &MainPopup::moreListingsRequested);
        QWheelEvent wheel(QPointF(5, 5), QPointF(5, 5), QPoint(0, -120), QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(table->viewport(), &wheel);
        QCOMPARE(more.count(), 0);
    }

    // 용병 소환장: 범위 콤보가 등급 조건 3단계로 바뀌고 프리셋은 숨김, 영문 복사 버튼은 소환장에서만 보임
    void warrantPopupControls()
    {
        MainPopup popup(m_kw);
        GameDb gdb;
        Config cfg = Config::defaults();
        ParsedItem w;
        w.game = Game::Poe1;
        w.lang = Lang::Ko;
        w.rarityId = QStringLiteral("normal");
        w.rarityText = QStringLiteral("일반");
        w.type = QStringLiteral("PhysicalDuelistBleed");
        w.rawType = QStringLiteral("용병 소환장 (사혈자)");
        w.disc = QStringLiteral("mercenary_warrant");
        w.isWarrant = true;
        ParsedMod skill;
        skill.raw = skill.text = skill.shown = QStringLiteral("피의 갈증");
        skill.optionStat = skill.rangeLocked = skill.checked = true;
        w.mods.push_back(skill);
        popup.showItem(w, &gdb, cfg, Lang::Ko);

        QComboBox* range = nullptr;
        for (QComboBox* c : popup.findChildren<QComboBox*>()) {
            if (c->findText(QStringLiteral("등급 이상")) >= 0)
                range = c;
        }
        QVERIFY(range);
        QCOMPARE(range->count(), 3);
        QCOMPARE(popup.searchSnapshot().item.warrantMode, static_cast<int>(WarrantTier::AtLeast));
        range->setCurrentIndex(2);
        QCOMPARE(popup.searchSnapshot().item.warrantMode, static_cast<int>(WarrantTier::Broad));
        QVERIFY(!range->isHidden());
        QPushButton* copy = nullptr;
        for (QPushButton* b : popup.findChildren<QPushButton*>()) {
            if (b->text() == QStringLiteral("영문 복사"))
                copy = b;
        }
        QVERIFY(copy);
        QVERIFY(!copy->isHidden());
        for (QComboBox* c : popup.findChildren<QComboBox*>())
            QVERIFY(c->findText(QStringLiteral("프리셋: 베이스")) < 0 || c->isHidden());
        QCOMPARE(range->findText(QStringLiteral("등급 정확히")), 0);
        QCOMPARE(range->findText(QStringLiteral("등급 이상 +")), 2);

        // 일반 아이템으로 바꾸면 원래 범위 콤보와 프리셋, 버튼 숨김
        ParsedItem ring = w;
        ring.isWarrant = false;
        ring.rarityId = QStringLiteral("rare");
        ring.type = ring.rawType = QStringLiteral("반지");
        ring.disc.clear();
        ring.mods[0].cands.clear();
        popup.showItem(ring, &gdb, cfg, Lang::Ko);
        QVERIFY(copy->isHidden());
        QCOMPARE(range->findText(QStringLiteral("일치")), 0);
        bool presetShown = false;
        for (QComboBox* c : popup.findChildren<QComboBox*>())
            presetShown = presetShown || (c->findText(QStringLiteral("프리셋: 베이스")) >= 0 && !c->isHidden());
        QVERIFY(presetShown);
    }

    // #3, #9, #13, #15: MainPopup onlineleague 유지, syncConfig, 반짝이 콤보 폭, stale 클릭 재조회
    void mainPopupFixes()
    {
        MainPopup popup(m_kw);
        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::Ko;
        it.rarityId = QStringLiteral("unique");
        it.rarityFilter = QStringLiteral("uniquefoil");
        it.rarityText = QStringLiteral("고유");
        it.name = QStringLiteral("니미스");
        it.type = QStringLiteral("토파즈 반지");
        it.rawType = it.type;

        Config cfg = Config::defaults();
        cfg.tradeStatus = QStringLiteral("onlineleague");
        cfg.searchPriceMinimum = 5;
        GameDb gdb;
        popup.showItem(it, &gdb, cfg, Lang::Ko);

        // #3: onlineleague 가 securable 로 초기화되지 않고 유지돼야 함
        QCOMPARE(popup.searchSnapshot().tradeStatus, QStringLiteral("onlineleague"));

        // #13: 희귀도 콤보 폭이 내용(고유 (반짝이 버전))을 수용해야 함
        QComboBox* rarityCombo = nullptr;
        for (QComboBox* c : popup.findChildren<QComboBox*>()) {
            if (c->findData(QStringLiteral("uniquefoil")) >= 0) {
                rarityCombo = c;
                break;
            }
        }
        QVERIFY(rarityCombo != nullptr);
        QVERIFY2(rarityCombo->width() >= rarityCombo->sizeHint().width(),
                 qPrintable(QStringLiteral("width=%1 < sizeHint=%2").arg(rarityCombo->width()).arg(rarityCombo->sizeHint().width())));

        // #9: syncConfig 가 서버·판매방식·가격화폐 변경을 반영해야 함
        cfg.tradeStatus = QStringLiteral("available");
        cfg.priceCurrency = QStringLiteral("divine");
        QVERIFY(popup.syncConfig(cfg, Lang::En));
        const SearchSnapshot snapshot = popup.searchSnapshot();
        QCOMPARE(snapshot.server, Lang::En);
        QCOMPARE(snapshot.tradeStatus, QStringLiteral("available"));
        QCOMPARE(snapshot.priceCurrency, QStringLiteral("divine"));
        QCOMPARE(snapshot.state.rarity, QStringLiteral("uniquefoil"));
        QCOMPARE(snapshot.item.name, it.name);
        QCOMPARE(snapshot.indexed, QStringLiteral("3days"));
        QCOMPARE(snapshot.listCount, cfg.searchListCount);
        QCOMPARE(snapshot.collapse, cfg.collapseListings);
        QCOMPARE(snapshot.priceMin.value_or(-1), 5.0);
        const QString league = QStringLiteral("Standard");
        const RequestContext browser = snapshot.requestContext(league, true);
        const RequestContext price = snapshot.requestContext(league, false);
        QVERIFY(browser.forBrowser && !browser.priceMin && !browser.collapse);
        QVERIFY(!price.forBrowser && price.collapse);
        QCOMPARE(price.priceMin.value_or(-1), 5.0);
        QCOMPARE(price.league, league);
        QVERIFY(!popup.syncConfig(cfg, Lang::En)); // 변경 없으면 false
        QCOMPARE(popup.server(), Lang::En);
        QVERIFY(popup.syncConfig(cfg, Lang::Ko)); // 서버 콤보 없이도 서버만 바뀌어도 반영
        QCOMPARE(popup.server(), Lang::Ko);
        QCOMPARE(popup.searchSnapshot().server, Lang::Ko);
        QVERIFY(popup.syncConfig(cfg, Lang::En));
        // 서버는 설정 > 기본 > 검색 서버에만 있음 (팝업 위 줄에 서버 콤보 없음)
        for (QComboBox* c : popup.findChildren<QComboBox*>()) {
            QVERIFY(c->findText(QStringLiteral("한국 서버")) < 0);
            QVERIFY(c->findText(QStringLiteral("글로벌 서버")) < 0);
        }

        // #15: 추정가 표시 후 클릭 -> 가격 노트 복사, 필터 변경(stale) 후 클릭 -> 시세 재조회
        popup.priceDone(QStringLiteral("≈ 13 디바인"), QStringLiteral("10/10 검색"), QString(), 13, QStringLiteral("divine"));
        QLabel* priceLbl = nullptr;
        for (QLabel* l : popup.findChildren<QLabel*>()) {
            if (l->text().contains(QStringLiteral("13 디바인"))) {
                priceLbl = l;
                break;
            }
        }
        QVERIFY(priceLbl != nullptr);

        QSignalSpy copySpy(&popup, &MainPopup::copyPriceNoteRequested);
        QSignalSpy refreshSpy(&popup, &MainPopup::priceCheckRequested);
        QMouseEvent click(QEvent::MouseButtonPress, QPointF(4, 4), QPointF(4, 4), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(priceLbl, &click);
        QCOMPARE(copySpy.count(), 1);
        QCOMPARE(refreshSpy.count(), 0);

        // 판매 방식 콤보를 바꿔 markStale() 유발
        QComboBox* statusCombo = nullptr;
        for (QComboBox* c : popup.findChildren<QComboBox*>()) {
            if (c->findData(QStringLiteral("onlineleague")) >= 0) {
                statusCombo = c;
                break;
            }
        }
        QVERIFY(statusCombo != nullptr);
        statusCombo->setCurrentIndex(0);
        QVERIFY(priceLbl->toolTip().contains(QStringLiteral("다시 조회")));

        QCoreApplication::sendEvent(priceLbl, &click);
        QCOMPARE(copySpy.count(), 1);
        QCOMPARE(refreshSpy.count(), 1);
    }

    void popupDragEmitsMoved()
    {
        MainPopup popup(m_kw);
        popup.resize(660, 420);
        popup.move(50, 50);
        popup.show();
        QVERIFY(QTest::qWaitForWindowExposed(&popup));
        QCoreApplication::processEvents();

        QSignalSpy moved(&popup, &MainPopup::popupMoved);
        const QPoint startLocal(popup.width() / 2, 4);
        const QPoint startGlobal = popup.frameGeometry().topLeft() + startLocal;
        const QPoint endGlobal = startGlobal + QPoint(80, 60);

        // 단순 클릭(이동 없음)은 popupMoved 를 내지 않음
        {
            QMouseEvent press0(QEvent::MouseButtonPress, startLocal, startGlobal, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&popup, &press0);
            QMouseEvent release0(QEvent::MouseButtonRelease, startLocal, startGlobal, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&popup, &release0);
        }
        QCOMPARE(moved.count(), 0);

        // 드래그로 위치를 바꾸면 새 위치와 함께 popupMoved 발생 (Qt6 QMouseEvent 는 생성 시 device point 를 갱신하므로 순서대로 생성)
        {
            const QPoint endLocal = startLocal + QPoint(80, 60);
            QMouseEvent press(QEvent::MouseButtonPress, startLocal, startGlobal, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&popup, &press);
            QMouseEvent drag(QEvent::MouseMove, endLocal, endGlobal, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&popup, &drag);
            QMouseEvent release(QEvent::MouseButtonRelease, startLocal, endGlobal, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&popup, &release);
        }
        QCOMPARE(moved.count(), 1);
        QCOMPARE(moved.first().first().toPoint(), QPoint(130, 110));
    }

    // 아이템 아이콘은 헤더 띠 바깥이 아니라 헤더 내부(아이템 이름 왼쪽)에 놓여 좌우 대칭을 유지해야 함
    void itemIconInsideHeaderLeftOfName()
    {
        MainPopup popup(m_kw);
        GameDb gdb;
        Config cfg = Config::defaults();
        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::Ko;
        it.isGear = true;
        it.rarityId = QStringLiteral("rare");
        it.rarityText = QStringLiteral("희귀");
        it.rawName = QStringLiteral("경악의 손바닥");
        it.rawType = QStringLiteral("암살자의 미트");
        it.type = it.rawType;
        it.fractured = true;
        it.searing = true;
        it.tangled = true;

        popup.showItem(it, &gdb, cfg, Lang::Ko);
        popup.resize(660, 500);
        popup.show();
        QCoreApplication::processEvents();

        auto* header = popup.findChild<QFrame*>(QStringLiteral("itemHeader"));
        auto* icon = popup.findChild<QLabel*>(QStringLiteral("itemIcon"));
        QVERIFY(header != nullptr);
        QVERIFY(icon != nullptr);
        QCOMPARE(icon->parentWidget(), static_cast<QWidget*>(header));
        QVERIFY(!icon->isVisible());

        const int headerWidthBefore = header->width();

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString png = dir.filePath(QStringLiteral("gloves.png"));
        QPixmap pm(48, 48);
        pm.fill(Qt::darkYellow);
        QVERIFY(pm.save(png));

        popup.setIcon(png);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        QCoreApplication::processEvents();
        if (QLayout* hl = header->layout())
            hl->activate();
        QVERIFY(icon->isVisible());
        // 아이콘이 생겨도 헤더 띠는 팝업 전체 폭과 좌우 대칭을 유지
        QCOMPARE(header->width(), headerWidthBefore);
        const int leftGap = header->geometry().left();
        const int rightGap = popup.width() - (header->geometry().right() + 1);
        QCOMPARE(leftGap, rightGap);

        // 아이콘은 아이템 이름 라벨 바로 왼쪽에 위치
        QLabel* nameLabel = nullptr;
        for (QLabel* l : header->findChildren<QLabel*>()) {
            if (l->isVisible() && l->text() == it.rawName) {
                nameLabel = l;
                break;
            }
        }
        QVERIFY(nameLabel != nullptr);
        QVERIFY(icon->geometry().right() < nameLabel->geometry().left());
    }

    // 메인 구분선은 1px 플랫 라인, 인챈트/고정/일반 옵션 경계에는 연한 1px 서브 구분선이 들어가고 아이템 전환 시 정리됨
    void thinDividersAndModGroupSeparators()
    {
        MainPopup popup(m_kw);
        GameDb gdb;
        Config cfg = Config::defaults();

        auto makeMod = [](const QString& text, const QString& modType) {
            ParsedMod m;
            m.raw = text;
            m.text = text;
            m.modType = modType;
            ModCandidate c;
            c.group = modType.isEmpty() ? QStringLiteral("explicit") : modType;
            c.label = c.group;
            c.id = c.group + QStringLiteral(".stat_1");
            m.cands.push_back(c);
            m.selected = 0;
            return m;
        };

        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::Ko;
        it.isGear = true;
        it.rarityId = QStringLiteral("rare");
        it.rarityText = QStringLiteral("희귀");
        it.rawName = QStringLiteral("괴로운 나뭇가지");
        it.rawType = QStringLiteral("부여된 마법봉");
        it.type = it.rawType;
        it.itemLevel = 87;
        it.mods.push_back(makeMod(QStringLiteral("퀄리티 8%당 공격 속도 1% 증가"), QStringLiteral("enchant")));
        it.mods.push_back(makeMod(QStringLiteral("공격 속도 8% 증가"), QStringLiteral("implicit")));
        it.mods.push_back(makeMod(QStringLiteral("지능 16당 주문 피해 1% 증가"), QStringLiteral("implicit")));
        it.mods.push_back(makeMod(QStringLiteral("주문 피해 109% 증가"), QStringLiteral("explicit")));
        it.mods.push_back(makeMod(QStringLiteral("힘 및 지능 +24"), QStringLiteral("crafted")));

        popup.showItem(it, &gdb, cfg, Lang::Ko);

        auto* propSep = popup.findChild<QFrame*>(QStringLiteral("propSep"));
        auto* miscSep = popup.findChild<QFrame*>(QStringLiteral("miscSep"));
        QVERIFY(propSep != nullptr);
        QVERIFY(miscSep != nullptr);
        QCOMPARE(propSep->frameShape(), QFrame::NoFrame);
        QCOMPARE(miscSep->frameShape(), QFrame::NoFrame);
        QCOMPARE(propSep->maximumHeight(), 1);
        QCOMPARE(miscSep->maximumHeight(), 1);

        // enchant -> implicit (1), implicit -> explicit/crafted (1) = 총 2개 서브 구분선
        const auto seps = popup.findChildren<QFrame*>(QStringLiteral("modGroupSep"));
        QCOMPARE(seps.size(), 2);
        for (QFrame* s : seps) {
            QCOMPARE(s->frameShape(), QFrame::NoFrame);
            QCOMPARE(s->maximumHeight(), 1);
        }

        // 고정/인챈트가 없는 일반 아이템으로 전환하면 서브 구분선도 전부 제거돼야 함
        ParsedItem plain = it;
        plain.mods.clear();
        plain.mods.push_back(makeMod(QStringLiteral("생명력 최대치 +100"), QStringLiteral("explicit")));
        plain.mods.push_back(makeMod(QStringLiteral("화염 저항 +40%"), QStringLiteral("crafted")));
        popup.showItem(plain, &gdb, cfg, Lang::Ko);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(popup.findChildren<QFrame*>(QStringLiteral("modGroupSep")).size(), 0);
    }

    // 옵션 영역은 내용의 최소 높이까지 잡음: 화면이 넉넉하면 체크된 옵션이 많아도 스크롤바 없음
    void optionAreaNoScrollbarWhenRoomy()
    {
        MainPopup popup(m_kw);
        GameDb gdb;
        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::Ko;
        it.isGear = true;
        it.rarityId = QStringLiteral("rare");
        it.rarityText = QStringLiteral("희귀");
        it.type = it.rawType = QStringLiteral("암살자의 미트");
        it.itemLevel = 84;
        it.fractured = true;
        const QStringList colors = {QStringLiteral("implicit"), QStringLiteral("implicit"), QStringLiteral("fractured"),
                                    QString(), QStringLiteral("crafted"), QString(), QString(), QString()};
        for (int i = 0; i < colors.size(); ++i) {
            ParsedMod m;
            // 긴 문구: 최소 폭에선 두 줄이라 최소 높이가 실제 폭 높이보다 큼 (예전엔 그 차이만큼 스크롤바가 생김)
            m.raw = m.text = m.shown = i == 0 ? QStringLiteral("플레이어가 유발한 동결이 1.2미터 내의 다른 적에게 확산")
                                              : QStringLiteral("옵션 %1 생명력 최대치 +%2").arg(i).arg(100 + i);
            m.cands.push_back({0, QStringLiteral("explicit"), QStringLiteral("명시"), QStringLiteral("explicit.stat_%1").arg(i), QJsonValue()});
            m.value = m.min = 100 + i;
            m.checked = i % 2 == 0;
            m.color = colors[i];
            it.mods.push_back(m);
        }
        popup.showItem(it, &gdb, Config::defaults(), Lang::Ko);
        popup.fitToAvailableHeight(1040);
        popup.show();
        QVERIFY(QTest::qWaitForWindowExposed(&popup));
        QTest::qWait(50);
        QScrollArea* scroll = nullptr;
        for (QScrollArea* a : popup.findChildren<QScrollArea*>()) {
            if (a->maximumHeight() < QWIDGETSIZE_MAX && a->isVisible() && a->widget()->findChild<FilterRow*>())
                scroll = a;
        }
        QVERIFY(scroll);
        QVERIFY2(scroll->verticalScrollBar()->maximum() == 0,
                 qPrintable(QStringLiteral("viewport %1 content %2").arg(scroll->viewport()->height()).arg(scroll->widget()->height())));
    }

    // 글꼴·화면 배율 차이로 옵션 영역 추정 높이가 모자라도, 다시 맞출 때 화면에 남은 만큼 늘려 스크롤바를 없앰
    void optionAreaGrowsWhenEstimateFallsShort()
    {
        MainPopup popup(m_kw);
        GameDb gdb;
        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::Ko;
        it.isGear = true;
        it.rarityId = QStringLiteral("rare");
        it.rarityText = QStringLiteral("희귀");
        it.type = it.rawType = QStringLiteral("암살자의 장화");
        it.itemLevel = 84;
        for (int i = 0; i < 9; ++i) {
            ParsedMod m;
            m.raw = m.text = m.shown = QStringLiteral("옵션 %1 냉기 저항 +%2%").arg(i).arg(30 + i);
            m.cands.push_back({0, QStringLiteral("explicit"), QStringLiteral("명시"), QStringLiteral("explicit.stat_%1").arg(i), QJsonValue()});
            m.value = m.min = 30 + i;
            it.mods.push_back(m);
        }
        popup.showItem(it, &gdb, Config::defaults(), Lang::Ko);
        popup.fitToAvailableHeight(1040);
        popup.show();
        QVERIFY(QTest::qWaitForWindowExposed(&popup));
        QTest::qWait(50);
        QScrollArea* scroll = nullptr;
        for (QScrollArea* a : popup.findChildren<QScrollArea*>()) {
            if (a->maximumHeight() < QWIDGETSIZE_MAX && a->isVisible() && a->widget()->findChild<FilterRow*>())
                scroll = a;
        }
        QVERIFY(scroll);
        QCOMPARE(scroll->verticalScrollBar()->maximum(), 0);
        const int estimated = scroll->maximumHeight();
        // Windows 처럼 실제 줄 높이가 추정보다 커진 상황: 배치 뒤에 옵션 줄 글꼴만 키움
        for (FilterRow* r : scroll->widget()->findChildren<FilterRow*>()) {
            QFont f = r->font();
            f.setPointSizeF(f.pointSizeF() * 1.25);
            r->setFont(f);
        }
        // 다른 계기(아이콘 도착 등) 없이도 옵션 영역 내용 변화만으로 다시 맞춰 넘친 만큼 늘어나야 함
        QTest::qWait(100); // 글꼴 변경 배치 -> 옵션 영역 LayoutRequest -> 예약된 다시 맞춤
        QVERIFY2(scroll->verticalScrollBar()->maximum() == 0,
                 qPrintable(QStringLiteral("still overflowing by %1").arg(scroll->verticalScrollBar()->maximum())));
        QVERIFY2(scroll->maximumHeight() > estimated, "option area did not grow (simulation had no effect?)");
        QVERIFY(popup.height() <= 1040);
    }

    // 설정은 톱니바퀴 아이콘 버튼, 새로고침은 흰색 그림 아이콘, 거래소 버튼은 보통 굵기, 속성 이름은 흰색
    void popupButtonsAndPropertyLabels()
    {
        MainPopup popup(m_kw);
        GameDb gdb;
        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::Ko;
        it.isGear = true;
        it.rarityId = QStringLiteral("rare");
        it.rarityText = QStringLiteral("희귀");
        it.type = it.rawType = QStringLiteral("암살자의 장화");
        it.itemLevel = 84;
        popup.showItem(it, &gdb, Config::defaults(), Lang::Ko);
        QPushButton* settings = nullptr;
        QPushButton* search = nullptr;
        for (QPushButton* b : popup.findChildren<QPushButton*>()) {
            if (b->accessibleName() == QStringLiteral("설정"))
                settings = b;
            if (b->text() == QStringLiteral("거래소에서 찾기"))
                search = b;
        }
        QVERIFY(settings);
        QVERIFY(settings->text().isEmpty());
        QVERIFY(!settings->icon().isNull());
        QCOMPARE(settings->toolTip(), QStringLiteral("설정"));
        QVERIFY(search);
        QVERIFY(!search->font().bold());
        // 새로고침: 그림 아이콘이 흰색 (가운데 위쪽 원호 픽셀이 밝음)
        QPushButton* refresh = nullptr;
        for (QPushButton* b : popup.findChildren<QPushButton*>()) {
            if (b->toolTip().startsWith(QStringLiteral("새로고침")))
                refresh = b;
        }
        QVERIFY(refresh && !refresh->icon().isNull());
        const QImage img = refresh->icon().pixmap(QSize(16, 16), 1.0).toImage();
        int bright = 0, blue = 0;
        for (int y = 0; y < img.height(); ++y) {
            for (int x = 0; x < img.width(); ++x) {
                const QColor c = img.pixelColor(x, y);
                if (c.alpha() < 128)
                    continue;
                bright += c.lightness() > 180;
                blue += c.blue() > c.red() + 40;
            }
        }
        QVERIFY(bright > 10);
        QCOMPARE(blue, 0);
        // 속성 이름(아이템 레벨 등)은 흰색
        PropRow* level = propRowNamed(popup, QStringLiteral("아이템 레벨"));
        QVERIFY(level);
        QLabel* name = level->findChild<QLabel*>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(name && name->styleSheet().contains(QStringLiteral("#e6e6e6")));
    }

    // 아이템 상태 조건은 속성 2열 칸: 타락(+수정 가능), 삿된, 역병(콤보 하나), 강탈·결전(두 칸 합침)
    void stateRowsInPropGrid()
    {
        GameDb gdb;
        Config cfg = Config::defaults();
        auto gridPos = [](PropRow* r) {
            auto* grid = qobject_cast<QGridLayout*>(r->parentWidget()->layout());
            int row = -1, col = -1, rs = 0, cs = 0;
            if (grid && grid->indexOf(r) >= 0)
                grid->getItemPosition(grid->indexOf(r), &row, &col, &rs, &cs);
            return std::array<int, 3>{row, col, cs};
        };
        auto corruptCombo = [](PropRow* r) { return r->findChild<QComboBox*>(); };

        // 1) 분열 희귀 장화: 희귀도 옆 빈 칸에 타락, 4줄. 따로 있던 체크박스 줄 없음
        ParsedItem boots;
        boots.game = Game::Poe1;
        boots.lang = Lang::Ko;
        boots.isGear = true;
        boots.rarityId = QStringLiteral("rare");
        boots.rarityText = QStringLiteral("희귀");
        boots.rarityFilter = QStringLiteral("nonunique");
        boots.type = boots.rawType = QStringLiteral("암살자의 장화");
        boots.fractured = true;
        boots.itemLevel = 84;
        boots.quality = 24;
        boots.sockets = 4;
        boots.links = 4;
        boots.corruptDefault = 2;
        boots.props = {{QStringLiteral("ev"), 250, false}, {QStringLiteral("es"), 63, false}};
        MainPopup popup(m_kw);
        popup.showItem(boots, &gdb, cfg, Lang::Ko);
        popup.fitToAvailableHeight(1040);
        popup.show();
        QVERIFY(QTest::qWaitForWindowExposed(&popup));
        PropRow* corrupt = propRowNamed(popup, QStringLiteral("타락"));
        QVERIFY(corrupt);
        QCOMPARE(gridPos(corrupt)[0], 0);
        QCOMPARE(gridPos(corrupt)[1], 1);
        int maxRow = 0;
        for (PropRow* r : popup.findChildren<PropRow*>()) {
            if (!r->isHidden())
                maxRow = qMax(maxRow, gridPos(r)[0]);
        }
        QCOMPARE(maxRow, 3); // 희귀도|타락, 레벨|퀄리티, 홈|링크, 회피|에너지 보호막
        for (QCheckBox* c : popup.findChildren<QCheckBox*>()) {
            QVERIFY2(c->isHidden() || (c->text() != QStringLiteral("수정 가능") && !c->text().startsWith(QStringLiteral("역병"))),
                     qPrintable(c->text()));
        }
        QComboBox* cc = corruptCombo(corrupt);
        QCOMPARE(cc->currentText(), QStringLiteral("아니요"));
        QVERIFY(!popup.findChild<QFrame*>(QStringLiteral("itemHeader"))->styleSheet().contains(
            QColor(0xe0, 0x66, 0x66).darker(130).name())); // 안 타락한 아이템은 희귀도 색 테두리
        QVERIFY(propRowStatus(corrupt).isEmpty()); // 안 타락한 아이템은 상태 글자 없음
        // 수정 가능 = 타락 아님 + 복제 아님
        const int mi = cc->findText(QStringLiteral("수정 가능"));
        QVERIFY(mi >= 0);
        cc->setCurrentIndex(mi);
        QVERIFY(propRowStatus(corrupt).isEmpty()); // 이름이 곧 상태라 값 칸 글자는 안 씀
        SearchSnapshot snap = popup.searchSnapshot();
        QVERIFY(snap.state.modifiable);
        QCOMPARE(snap.state.corrupted, 2);
        RequestContext ctx;
        ctx.server = Lang::Ko;
        const QJsonObject misc = buildTradeQuery(snap.item, snap.state, m_kw, nullptr, ctx).query.value(QStringLiteral("query"))
                                     .toObject().value(QStringLiteral("filters")).toObject().value(QStringLiteral("misc_filters"))
                                     .toObject().value(QStringLiteral("filters")).toObject();
        QCOMPARE(misc.value(QStringLiteral("corrupted")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("false"));
        QCOMPARE(misc.value(QStringLiteral("mirrored")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("false"));

        // 2) 타락·복제된 희귀: 상태 글자 빨강, 수정 가능 고르면 복제 줄 잠금
        ParsedItem mirrored = boots;
        mirrored.fractured = false;
        mirrored.mirrored = true;
        mirrored.corrupted = true;
        mirrored.corruptDefault = 1;
        popup.showItem(mirrored, &gdb, cfg, Lang::Ko);
        corrupt = propRowNamed(popup, QStringLiteral("타락"));
        PropRow* mirrorRow = propRowNamed(popup, QStringLiteral("복제된"));
        QVERIFY(corrupt && mirrorRow);
        QVERIFY(propRowStatus(corrupt).isEmpty());
        QVERIFY(corruptCombo(corrupt)->styleSheet().contains(QStringLiteral("#e06666"))); // 타락된 아이템: 콤보 빨강
        QVERIFY(mirrorRow->isEnabled());
        QComboBox* mirrorCombo = mirrorRow->findChild<QComboBox*>();
        QCOMPARE(mirrorCombo->currentText(), QStringLiteral("예")); // 복제된 아이템이라 기본 예
        QCOMPARE(popup.searchSnapshot().state.mirrored, 1);
        cc = corruptCombo(corrupt);
        cc->setCurrentIndex(cc->findText(QStringLiteral("수정 가능")));
        QVERIFY(!mirrorRow->isEnabled()); // 수정 가능은 복제 아님까지 포함
        QVERIFY(!mirrorCombo->isEnabled());
        QCOMPARE(mirrorCombo->currentText(), QStringLiteral("아니요")); // 잠긴 동안 실제 검색값(복제 아님)을 보여 줌
        {
            const SearchSnapshot sn = popup.searchSnapshot();
            const QJsonObject m = buildTradeQuery(sn.item, sn.state, m_kw, nullptr, ctx).query.value(QStringLiteral("query"))
                                      .toObject().value(QStringLiteral("filters")).toObject().value(QStringLiteral("misc_filters"))
                                      .toObject().value(QStringLiteral("filters")).toObject();
            QCOMPARE(m.value(QStringLiteral("mirrored")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("false"));
        }
        cc->setCurrentIndex(cc->findText(QStringLiteral("모두")));
        QVERIFY(mirrorRow->isEnabled());
        QCOMPARE(mirrorCombo->currentText(), QStringLiteral("예")); // 풀면 이전 선택으로
        QCOMPARE(popup.searchSnapshot().state.corrupted, 0);
        QVERIFY(!popup.searchSnapshot().state.modifiable);

        // 2-1) 분할된 희귀: 희귀도 옆에 분할 칸(기본 예), 분할 안 된 아이템엔 칸 없음
        QVERIFY(!propRowNamed(popup, QStringLiteral("분할됨")));
        ParsedItem split = boots;
        split.fractured = false;
        split.split = true;
        popup.showItem(split, &gdb, cfg, Lang::Ko);
        PropRow* splitRow = propRowNamed(popup, QStringLiteral("분할됨"));
        QVERIFY(splitRow);
        QCOMPARE(gridPos(splitRow)[0], 0);
        QCOMPARE(gridPos(splitRow)[1], 1);
        QVERIFY(propRowStatus(splitRow).isEmpty()); // "분할됨 분할됨 [예]" 처럼 겹치지 않음
        QComboBox* sc = splitRow->findChild<QComboBox*>();
        QCOMPARE(sc->currentText(), QStringLiteral("예"));
        QCOMPARE(popup.searchSnapshot().state.split, 1);
        sc->setCurrentIndex(0);
        QCOMPARE(popup.searchSnapshot().state.split, 0);
        auto miscOf = [&]() {
            const SearchSnapshot sn = popup.searchSnapshot();
            return buildTradeQuery(sn.item, sn.state, m_kw, nullptr, ctx).query.value(QStringLiteral("query")).toObject()
                .value(QStringLiteral("filters")).toObject().value(QStringLiteral("misc_filters")).toObject()
                .value(QStringLiteral("filters")).toObject();
        };
        QVERIFY(!miscOf().contains(QStringLiteral("split"))); // 모두: 조건 없음
        sc->setCurrentIndex(2);
        QCOMPARE(miscOf().value(QStringLiteral("split")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("false"));
        // 분열 안 된 장비의 분열된 아이템 콤보: 아니요(기본) -> 모두 -> 예 = false -> 없음 -> true
        PropRow* fracRow = propRowNamed(popup, QStringLiteral("분열된 아이템"));
        QVERIFY(fracRow);
        QComboBox* fc = fracRow->findChild<QComboBox*>();
        QCOMPARE(fc->currentText(), QStringLiteral("아니요"));
        QCOMPARE(miscOf().value(QStringLiteral("fractured_item")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("false"));
        fc->setCurrentIndex(0);
        QVERIFY(!miscOf().contains(QStringLiteral("fractured_item")));
        fc->setCurrentIndex(1);
        QCOMPARE(miscOf().value(QStringLiteral("fractured_item")).toObject().value(QStringLiteral("option")).toString(), QStringLiteral("true"));
        // 다음 아이템(분할 안 됨)에는 분할 선택이 남지 않음
        popup.showItem(boots, &gdb, cfg, Lang::Ko);
        QCOMPARE(popup.searchSnapshot().state.split, -1);
        QVERIFY(!propRowNamed(popup, QStringLiteral("분할됨")));
        QVERIFY(!propRowNamed(popup, QStringLiteral("분열된 아이템"))); // 분열된 장화는 이름띠 분열 문양으로

        // 3) 두 번 타락 젬: 희귀도 줄 없음 -> 빈 칸 없이 레벨|퀄리티 다음 줄, 수정 가능 항목 없음
        ParsedItem gem;
        gem.game = Game::Poe1;
        gem.lang = Lang::Ko;
        gem.isGem = true;
        gem.rarityId = QStringLiteral("gem");
        gem.rarityText = QStringLiteral("젬");
        gem.type = gem.rawType = QStringLiteral("분노");
        gem.level = 21;
        gem.quality = 20;
        gem.corrupted = gem.twiceCorrupted = true;
        gem.corruptDefault = 1;
        gem.twiceCorruptDefault = 1;
        popup.showItem(gem, &gdb, cfg, Lang::Ko);
        corrupt = propRowNamed(popup, QStringLiteral("타락"));
        QVERIFY(corrupt);
        QVERIFY(propRowStatus(corrupt).isEmpty());
        QVERIFY(corruptCombo(corrupt)->styleSheet().contains(QStringLiteral("#e06666")));
        // 타락된 아이템은 이름 띠 테두리가 빨강 (희귀도 색은 이름 글자에 남음)
        const QString redBorder = QColor(0xe0, 0x66, 0x66).darker(130).name();
        auto* header = popup.findChild<QFrame*>(QStringLiteral("itemHeader"));
        QVERIFY(header && header->styleSheet().contains(redBorder));
        QCOMPARE(gridPos(corrupt)[0], 1);
        QCOMPARE(gridPos(corrupt)[1], 0);
        QVERIFY(corruptCombo(corrupt)->findText(QStringLiteral("수정 가능")) < 0);
        QCOMPARE(corruptCombo(corrupt)->currentText(), QStringLiteral("두 번"));

        // 4) PoE1 역병 지도: 역병 콤보 하나 (두 조건이 같이 켜지지 않음)
        ParsedItem map;
        map.game = Game::Poe1;
        map.lang = Lang::Ko;
        map.isMap = true;
        map.rarityId = QStringLiteral("rare");
        map.rarityText = QStringLiteral("희귀");
        map.type = map.rawType = QStringLiteral("지도");
        map.mapTier = 16;
        map.blighted = true;
        popup.showItem(map, &gdb, cfg, Lang::Ko);
        PropRow* blight = propRowNamed(popup, QStringLiteral("역병"));
        QVERIFY(blight);
        QComboBox* bc = blight->findChild<QComboBox*>();
        QCOMPARE(bc->count(), 3);
        QCOMPARE(bc->currentText(), QStringLiteral("역병"));
        QVERIFY(popup.searchSnapshot().state.blighted);
        bc->setCurrentIndex(2);
        QVERIFY(popup.searchSnapshot().state.blightRavaged);
        QVERIFY(!popup.searchSnapshot().state.blighted);
        QVERIFY(corruptCombo(propRowNamed(popup, QStringLiteral("타락")))->findText(QStringLiteral("수정 가능")) >= 0);

        // 5) 삿된 고유: 삿된 아이템 칸 (콤보 빨강)
        ParsedItem unique = boots;
        unique.fractured = false;
        unique.rarityId = QStringLiteral("unique");
        unique.rarityText = QStringLiteral("고유");
        unique.rarityFilter = QStringLiteral("unique");
        unique.name = QStringLiteral("삿된 장화");
        unique.foulborn = true;
        unique.mutatedDefault = 1;
        popup.showItem(unique, &gdb, cfg, Lang::Ko);
        PropRow* mutated = propRowNamed(popup, QStringLiteral("삿된 아이템"));
        QVERIFY(mutated);
        QVERIFY(propRowStatus(mutated).isEmpty());
        QVERIFY(mutated->findChild<QComboBox*>()->styleSheet().contains(QStringLiteral("#e06666"))); // 삿된 고유: 빨강
        QCOMPARE(popup.searchSnapshot().state.mutated, 1);

        // 6) 결전 보상: 두 칸을 합친 한 줄
        ParsedItem ultimatum;
        ultimatum.game = Game::Poe1;
        ultimatum.lang = Lang::Ko;
        ultimatum.isUltimatum = true;
        ultimatum.rarityId = QStringLiteral("normal");
        ultimatum.rarityText = QStringLiteral("일반");
        ultimatum.type = ultimatum.rawType = QStringLiteral("결전 새김글");
        ultimatum.itemLevel = 80;
        popup.showItem(ultimatum, &gdb, cfg, Lang::Ko);
        PropRow* alt = propRowNamed(popup, QStringLiteral("결전 보상"));
        QVERIFY(alt);
        QCOMPARE(gridPos(alt)[2], 2);
        QCOMPARE(gridPos(alt)[1], 0);
    }

    // 미감정 고유: 후보를 고를 때까지 매물 표 대신 후보 그리드, 고르면 이름 + 미확인 매물로 조회
    void unidentifiedUniquePicker()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        // 거래소 items 형식 최소 데이터: 가죽 허리띠 고유 5개, 금 반지 고유 1개, 코발트색 주얼 고유 30개
        QJsonArray entries;
        auto add = [&](const QString& type, const QString& name) {
            QJsonObject e{{QStringLiteral("type"), type}};
            if (!name.isEmpty()) {
                e.insert(QStringLiteral("name"), name);
                e.insert(QStringLiteral("flags"), QJsonObject{{QStringLiteral("unique"), true}});
            }
            entries.append(e);
        };
        add(QStringLiteral("Leather Belt"), {});
        for (const char* n : {"Headhunter", "Gluttony", "Wurm's Molt", "Bear's Girdle", "Headhunter"})
            add(QStringLiteral("Leather Belt"), QString::fromLatin1(n));
        add(QStringLiteral("Gold Ring"), {});
        add(QStringLiteral("Gold Ring"), QStringLiteral("Only One"));
        add(QStringLiteral("Cobalt Jewel"), {});
        for (int i = 1; i <= 30; ++i)
            add(QStringLiteral("Cobalt Jewel"), QStringLiteral("Jewel %1").arg(i));
        const QJsonObject items{{QStringLiteral("result"),
                                 QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("accessory")},
                                                        {QStringLiteral("entries"), entries}}}}};
        QVERIFY(json::writeRaw(tmp.filePath(QStringLiteral("items.json")), QJsonDocument(items).toJson()));
        QVERIFY(json::writeRaw(tmp.filePath(QStringLiteral("stats.json")),
                               QByteArrayLiteral("{\"result\":[{\"id\":\"explicit\",\"label\":\"Explicit\",\"entries\":"
                                                 "[{\"id\":\"explicit.stat_1\",\"text\":\"# to maximum Life\"}]}]}")));
        QVERIFY(json::writeRaw(tmp.filePath(QStringLiteral("art.ndjson")),
                               QByteArrayLiteral("{\"refName\":\"Leather Belt\",\"namespace\":\"ITEM\",\"w\":2}\n"
                                                 "{\"refName\":\"Cobalt Jewel\",\"namespace\":\"ITEM\"}\n"
                                                 "{\"refName\":\"Gluttony\",\"namespace\":\"UNIQUE\",\"unique\":{\"base\":\"Leather Belt\"},"
                                                 "\"icon\":\"https://x/Gluttony.png\"}\n")));
        GameDb gdb;
        QString err;
        QVERIFY2(gdb[Lang::En].load(tmp.path(), &err), qPrintable(err));
        QVERIFY(gdb.art.load(tmp.filePath(QStringLiteral("art.ndjson"))));

        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::En;
        it.isGear = true;
        it.rarityId = QStringLiteral("unique");
        it.rarityText = QStringLiteral("Unique");
        it.rarityFilter = QStringLiteral("unique");
        it.type = it.rawType = it.rawName = QStringLiteral("Leather Belt");
        it.unidentified = true;
        it.itemLevel = 84;

        MainPopup popup(m_kw);
        Config cfg = Config::defaults();
        QSignalSpy checks(&popup, &MainPopup::priceCheckRequested);
        popup.showItem(it, &gdb, cfg, Lang::En);
        popup.fitToAvailableHeight(1000);
        popup.show();
        QVERIFY(QTest::qWaitForWindowExposed(&popup));
        QCoreApplication::processEvents();

        auto* pick = popup.findChild<QWidget*>(QStringLiteral("uniquePick"));
        auto* table = popup.findChild<QTableWidget*>();
        QVERIFY(pick && table);
        QVERIFY(popup.awaitingUniquePick());
        QVERIFY(pick->isVisible());
        QVERIFY(!table->isVisible());
        QList<QPushButton*> tiles = pick->findChildren<QPushButton*>(QStringLiteral("uniquePickTile"));
        QCOMPARE(tiles.size(), 4); // 같은 이름(Headhunter 두 번)은 하나만
        const QStringList urls = popup.uniquePickIconUrls();
        QCOMPARE(urls.size(), 4);
        QCOMPARE(urls[1], QStringLiteral("https://x/Gluttony.png"));
        QVERIFY(urls[0].isEmpty()); // 그림이 없어도 이름으로 고를 수 있음
        // 고르기 전: 이름 없이 미확인 매물만
        SearchSnapshot snap = popup.searchSnapshot();
        QVERIFY(snap.item.name.isEmpty());
        QCOMPARE(snap.state.identified, 2); // 식별됨: 아니요

        // 그림: 세대가 다르면 버림
        const QString png = tmp.filePath(QStringLiteral("g.png"));
        QPixmap pm(78, 39);
        pm.fill(Qt::darkYellow);
        QVERIFY(pm.save(png));
        popup.setUniquePickIcon(popup.uniquePickGeneration() - 1, 1, png);
        QList<QLabel*> tileIcons;
        for (QLabel* l : tiles[1]->findChildren<QLabel*>()) {
            if (l->text().isEmpty())
                tileIcons << l;
        }
        QCOMPARE(tileIcons.size(), 1);
        QVERIFY(tileIcons.first()->pixmap().isNull());
        popup.setUniquePickIcon(popup.uniquePickGeneration(), 1, png);
        QVERIFY(!tileIcons.first()->pixmap().isNull());
        QCOMPARE(tileIcons.first()->size(), QSize(56, 28)); // 2x1 베이스

        // 고르면 이름 + 미확인 매물로 한 번 조회, 매물 표로 돌아옴
        QTest::mouseClick(tiles[1], Qt::LeftButton);
        QCOMPARE(checks.count(), 1);
        QVERIFY(!popup.awaitingUniquePick());
        QCoreApplication::processEvents();
        QVERIFY(!pick->isVisible());
        QVERIFY(table->isVisible());
        auto* header = popup.findChild<QLabel*>(QStringLiteral("itemIcon"));
        QVERIFY(header && header->isVisible()); // 고른 고유 그림을 헤더에
        snap = popup.searchSnapshot();
        QCOMPARE(snap.item.name, QStringLiteral("Gluttony"));
        QCOMPARE(popup.parsedItem().name, QStringLiteral("Gluttony"));
        RequestContext ctx;
        ctx.server = Lang::En;
        const QJsonObject q = buildTradeQuery(snap.item, snap.state, m_kw, &gdb, ctx).query.value(QStringLiteral("query")).toObject();
        QCOMPARE(q.value(QStringLiteral("name")).toString(), QStringLiteral("Gluttony"));
        QCOMPARE(q.value(QStringLiteral("type")).toString(), QStringLiteral("Leather Belt"));
        QCOMPARE(q.value(QStringLiteral("filters")).toObject().value(QStringLiteral("misc_filters")).toObject()
                     .value(QStringLiteral("filters")).toObject().value(QStringLiteral("identified")).toObject()
                     .value(QStringLiteral("option")).toString(),
                 QStringLiteral("false"));
        QPushButton* repick = nullptr;
        for (QPushButton* b : popup.findChildren<QPushButton*>()) {
            if (b->text() == QStringLiteral("다시 고르기"))
                repick = b;
        }
        QVERIFY(repick && repick->isVisible());

        // 다시 고르기: 이름을 비우고 그리드로, 조회는 안 함
        QTest::mouseClick(repick, Qt::LeftButton);
        QCoreApplication::processEvents();
        QVERIFY(popup.awaitingUniquePick());
        QVERIFY(pick->isVisible());
        QVERIFY(!table->isVisible());
        QVERIFY(popup.searchSnapshot().item.name.isEmpty());
        QCOMPARE(checks.count(), 1);

        // 후보가 하나뿐이면 바로 그 이름 (그리드 없음)
        ParsedItem ring = it;
        ring.type = ring.rawType = ring.rawName = QStringLiteral("Gold Ring");
        popup.showItem(ring, &gdb, cfg, Lang::En);
        QCoreApplication::processEvents();
        QVERIFY(!popup.awaitingUniquePick());
        QVERIFY(!pick->isVisible());
        QVERIFY(!repick->isVisible());
        QCOMPARE(popup.searchSnapshot().item.name, QStringLiteral("Only One"));
        QVERIFY(popup.uniquePickIconUrls().isEmpty());

        // 후보가 많으면 4열(1칸 그림) + 높이 상한 안에서 스크롤
        ParsedItem jewel = it;
        jewel.isGear = false;
        jewel.isJewel = true;
        jewel.type = jewel.rawType = jewel.rawName = QStringLiteral("Cobalt Jewel");
        popup.showItem(jewel, &gdb, cfg, Lang::En);
        popup.fitToAvailableHeight(1000);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();
        QVERIFY(popup.awaitingUniquePick());
        tiles = pick->findChildren<QPushButton*>(QStringLiteral("uniquePickTile"));
        QCOMPARE(tiles.size(), 30);
        auto* grid = qobject_cast<QGridLayout*>(tiles.first()->parentWidget()->layout());
        QVERIFY(grid);
        int row = -1, col = -1, rs = 0, cs = 0;
        grid->getItemPosition(grid->indexOf(tiles.last()), &row, &col, &rs, &cs);
        QCOMPARE(row, 29 / 4);
        QCOMPARE(col, 29 % 4);
        auto* scroll = pick->findChild<QScrollArea*>();
        QVERIFY(scroll);
        QVERIFY2(scroll->height() <= 300, qPrintable(QString::number(scroll->height())));
        QVERIFY(scroll->verticalScrollBar()->maximum() > 0);
        QVERIFY(popup.height() <= 1000);
    }

    void popupAppearanceAndFallbackNotice()
    {
        MainPopup popup(m_kw);
        GameDb gdb;
        Config cfg = Config::defaults();
        ParsedItem it;
        it.game = Game::Poe1;
        it.lang = Lang::Ko;
        it.isGear = true;
        it.rarityId = QStringLiteral("rare");
        it.rarityText = QStringLiteral("희귀");
        it.rawName = QStringLiteral("테스트 반지");
        it.rawType = QStringLiteral("다이아몬드 반지");
        it.type = it.rawType;
        it.itemLevel = 84;
        ParsedMod mod;
        mod.shown = QStringLiteral("최대 생명력 +70");
        mod.text = QStringLiteral("최대 생명력 +#");
        mod.statKey = QStringLiteral("stat_3299347043");
        mod.value = 70;
        mod.min = 70;
        mod.checked = true;
        mod.cands.push_back({0, QStringLiteral("explicit"), QStringLiteral("일반"),
                             QStringLiteral("explicit.stat_3299347043"), {}});
        it.mods.push_back(mod);

        popup.showItem(it, &gdb, cfg, Lang::Ko);
        popup.show();
        QCoreApplication::processEvents();

        const double basePt = popup.font().pointSizeF();
        const int baseMinW = popup.minimumWidth();
        QCOMPARE(popup.windowOpacity(), 1.0);

        // 글자 크기·투명도만 바꾸면 시세 재조회 없이(syncConfig == false) 바로 반영
        cfg.popupFontScale = 130;
        cfg.popupOpacity = 85;
        QVERIFY(!popup.syncConfig(cfg, Lang::Ko));
        QCoreApplication::processEvents();
        QVERIFY(popup.font().pointSizeF() > basePt);
        QVERIFY(qAbs(popup.windowOpacity() - 0.85) < 0.02);
        QVERIFY(popup.minimumWidth() > baseMinW);

        // SettingsDialog 에 글자 크기·투명도·직접 거래 폴백 왕복 확인
        GameDb dbs[2];
        CheckedStore checked;
        cfg.fallbackDirectTrade = false;
        SettingsDialog dlg(cfg, dbs, &checked, {}, QStringLiteral("v0.0.69"));
        const Config out = dlg.result();
        QCOMPARE(out.popupFontScale, 130);
        QCOMPARE(out.popupOpacity, 85);
        QVERIFY(!out.fallbackDirectTrade);

        // 직접 거래 폴백 배너: fellBack=true 면 뚜렷한 안내 표시, stale/busy/idle 시 해제
        auto* notice = popup.findChild<QLabel*>(QStringLiteral("fallbackNotice"));
        QVERIFY(notice != nullptr);
        QVERIFY(!notice->isVisible());
        QVERIFY(!popup.usingFallbackDirectTrade());

        popup.priceDone(QStringLiteral("≈ 50 카오스"), QStringLiteral("5/12 검색 · 직접 거래 포함"), QString(), 50,
                        QStringLiteral("chaos"), true, 12);
        QCoreApplication::processEvents();
        QVERIFY(notice->isVisible());
        QVERIFY(notice->text().contains(QStringLiteral("직접 거래")));
        QVERIFY(popup.usingFallbackDirectTrade());

        // 0건 폴백 문구
        popup.priceDone(QStringLiteral("웹 매물이 없습니다 (직접 거래 포함)"), QStringLiteral("0/0 검색 · 직접 거래 포함"),
                        QString(), 0, QString(), true, 0);
        QCoreApplication::processEvents();
        QVERIFY(notice->isVisible());
        QVERIFY(notice->text().contains(QStringLiteral("매물이 없습니다")));

        // 새 조회 시작(busy) 시 배너 숨김
        popup.priceBusy(QStringLiteral("시세 확인중..."));
        QCoreApplication::processEvents();
        QVERIFY(!notice->isVisible());
        QVERIFY(!popup.usingFallbackDirectTrade());
    }

    void rewardOcrUiAndModels()
    {
        // 1) 비활성 창 툴팁 허용 + 모델 다운로드 중(busy=true) "영역 재지정" / "OCR 비교" 비활성화
        RewardPopup popup;
        QVERIFY(popup.testAttribute(Qt::WA_AlwaysShowToolTips));
        RewardPopup::View view;
        view.title = QStringLiteral("보상 시세");
        view.busy = true;
        popup.showView(view, QRect(100, 100, 200, 200));
        QCoreApplication::processEvents();
        auto findBtn = [&](const QString& text) -> QToolButton* {
            for (QToolButton* b : popup.findChildren<QToolButton*>()) {
                if (b->isVisible() && b->text() == text)
                    return b;
            }
            return nullptr;
        };
        QToolButton* reselect = findBtn(QStringLiteral("영역 재지정"));
        QToolButton* compare = findBtn(QStringLiteral("OCR 비교"));
        QVERIFY(reselect != nullptr && compare != nullptr);
        QVERIFY(!reselect->isEnabled());
        QVERIFY(!compare->isEnabled());

        QSignalSpy reselectSpy(&popup, &RewardPopup::reselectRequested);
        QSignalSpy compareSpy(&popup, &RewardPopup::compareRequested);
        reselect->click();
        compare->click();
        QCOMPARE(reselectSpy.count(), 0);
        QCOMPARE(compareSpy.count(), 0);
        QVERIFY(popup.isVisible());

        // busy=false + 중복 보상 합산 + 낮은 신뢰도 주황색 구분 + 조회 실패 표시
        view.busy = false;
        view.exaltedPerDivine = 200.0;
        RewardHit annul1;
        annul1.id = QStringLiteral("annul");
        annul1.name = QStringLiteral("소멸의 오브");
        annul1.qty = 2;
        annul1.score = 1.0;
        annul1.raw = QStringLiteral("2x 소멸의 오브");
        RewardHit annul2 = annul1;
        annul2.qty = 1;
        annul2.raw = QStringLiteral("1x 소멸의 오브");
        RewardHit fuzzy;
        fuzzy.id = QStringLiteral("verisium");
        fuzzy.name = QStringLiteral("베리시움");
        fuzzy.qty = 1;
        fuzzy.score = 0.76; // 낮은 유사도 -> 주황색
        fuzzy.raw = QStringLiteral("1x 배리시웅");
        view.rows = {{annul1, 0.1, {}}, {annul2, 0.1, {}}, {fuzzy, std::nullopt, {}}};
        view.priceFailed = true;
        popup.updateView(view);
        QCoreApplication::processEvents();

        reselect = findBtn(QStringLiteral("영역 재지정"));
        compare = findBtn(QStringLiteral("OCR 비교"));
        QVERIFY(reselect && reselect->isEnabled());
        QVERIFY(compare && compare->isEnabled());
        reselect->click();
        QCOMPARE(reselectSpy.count(), 1);
        QVERIFY(popup.isVisible());

        QLabel* dupSummary = nullptr;
        bool sawOrangeLowConf = false;
        bool sawPriceFailed = false;
        for (QLabel* l : popup.findChildren<QLabel*>()) {
            if (!l->isVisible())
                continue;
            if (l->objectName() == QStringLiteral("rewardDupSummary"))
                dupSummary = l;
            if (l->objectName() == QStringLiteral("rewardRowName") && l->text().contains(QStringLiteral("베리시움")))
                sawOrangeLowConf = l->styleSheet().contains(QStringLiteral("#e09050"));
            if (l->text() == QStringLiteral("조회 실패"))
                sawPriceFailed = l->styleSheet().contains(QStringLiteral("#e08060"));
        }
        QVERIFY(dupSummary != nullptr);
        QCOMPARE(dupSummary->text(), QStringLiteral("중복 합산: 소멸의 오브 ×3 = 60 ex"));
        QVERIFY(sawOrangeLowConf);
        QVERIFY(sawPriceFailed);

        // 고유 종류 줄: "최대" 가격 + 최고 고유 이름, 최고가라 강조(best)와 중복 합산에서 빠짐
        RewardHit ring;
        ring.id = QStringLiteral("accessory.ring");
        ring.name = QStringLiteral("고유 반지");
        ring.group = QStringLiteral("UniqueAccessories");
        ring.unique = true;
        ring.score = 1.0;
        ring.raw = QStringLiteral("고유 반지");
        view.priceFailed = false;
        view.rows = {{annul1, 0.1, {}}, {ring, 36.4, QStringLiteral("칼란드라의 손길")}, {ring, 36.4, QStringLiteral("칼란드라의 손길")}};
        popup.updateView(view);
        QCoreApplication::processEvents();
        bool sawMax = false;
        bool sawBestName = false;
        bool sawDup = false;
        for (QLabel* l : popup.findChildren<QLabel*>()) {
            if (!l->isVisible())
                continue;
            sawMax = sawMax || l->text() == QStringLiteral("최대 36.4 div");
            sawBestName = sawBestName || (l->objectName() == QStringLiteral("rewardRowBest")
                                          && l->text() == QStringLiteral("최고 칼란드라의 손길"));
            sawDup = sawDup || l->objectName() == QStringLiteral("rewardDupSummary");
        }
        QVERIFY(sawMax);
        QVERIFY(sawBestName);
        QVERIFY(!sawDup);
        for (QFrame* f : popup.findChildren<QFrame*>()) {
            if (f->property("rewardBest").toBool())
                QCOMPARE(f->property("rewardIndex").toInt(), 0); // 소멸의 오브 20 ex 줄
        }
        popup.hide();

        // SettingsDialog: OCR 디버그 저장 체크박스 왕복 확인
        Config cfg = Config::defaults();
        cfg.ocrDebugSave = true;
        GameDb dbs[2];
        CheckedStore checked;
        SettingsDialog sdlg(cfg, dbs, &checked, {}, QStringLiteral("v0.0.80"));
        QVERIFY(sdlg.result().ocrDebugSave);

        // 2) OCR 비교 창: setRunning 호출 시 이전 캡처 행이 즉시 비워짐
        OcrCompareDialog cmp;
        OcrCompareDialog::Entry e;
        e.trial.ok = true;
        e.trial.engine = QStringLiteral("windows");
        e.trial.lang = QStringLiteral("ko");
        e.trial.scale = 2;
        RewardHit hit;
        hit.name = QStringLiteral("신성한 오브");
        hit.qty = 1;
        e.hits.push_back(hit);
        cmp.setEntries({e});
        auto* tbl = cmp.findChild<QTableWidget*>();
        QVERIFY(tbl != nullptr);
        QCOMPARE(tbl->rowCount(), 1);
        cmp.setRunning(QStringLiteral("다시 인식하는 중…"));
        QCOMPARE(tbl->rowCount(), 0);

        // 3) PaddleModels: 파일 크기만 같고 내용이 손상된 모델은 ready()=false
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        auto writeZeros = [&](const QString& name, qint64 bytes) {
            QFile f(tmp.filePath(name));
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QVERIFY(f.resize(bytes));
        };
        writeZeros(QStringLiteral("det.onnx"), 4826518);
        writeZeros(QStringLiteral("rec.onnx"), 13418787);
        PaddleModels models(tmp.path());
        QVERIFY(!models.ready());

#ifndef Q_OS_WIN
        // 4) 게임 창이 비활성이면 캡처 불가
        platform::stub::reset();
        platform::stub::setForeground(false, Game::Poe2);
        QVERIFY(!platform::gameCaptureArea().available);
        platform::stub::setForeground(true, Game::Poe2);
        QVERIFY(platform::gameCaptureArea().available);
        platform::stub::reset();
#endif
    }
};

QTEST_MAIN(TestAppFixes)
#include "test_ui.moc"
