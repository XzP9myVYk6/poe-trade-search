// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/CheckedStore.h"
#include "core/Config.h"
#include "core/JsonUtil.h"
#include "core/Keywords.h"
#include "core/TradeDb.h"
#include "net/DataManager.h"
#include "net/RateLimiter.h"
#include "ui/FilterRow.h"
#include "ui/MainPopup.h"
#include "ui/SettingsDialog.h"
#include "ui/UiChoices.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QLabel>
#include <QLayout>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
#include <QToolButton>
#include <QTemporaryDir>
#include <QLineEdit>
#include <QTableWidget>
#include <QWheelEvent>
#include <QtTest>

using namespace pts;

class TestAppFixes : public QObject {
    Q_OBJECT

private:
    Keywords m_kw;

private slots:
    void initTestCase()
    {
        Q_INIT_RESOURCE(resources);
        QString err;
        QVERIFY2(m_kw.load(QStringLiteral(":/data/parser.json"), &err), qPrintable(err));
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

    // #3, #12, #16: SettingsDialog 스크롤 영역, onlineleague 포함, 타락 콤보, 버튼 재활성화
    void settingsDialogFixes()
    {
        Config cfg = Config::defaults();
        cfg.tradeStatus = QStringLiteral("onlineleague");
        cfg.autoSelectCorrupt = QStringLiteral("no");
        GameDb dbs[2];
        CheckedStore chk;
        SettingsDialog dlg(cfg, dbs, &chk, {}, QStringLiteral("vtest"), QStringLiteral("지금 확인"));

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
            QVERIFY(st.searing);
            QVERIFY(st.tangled);
            QVERIFY(!st.fractured);

            QSignalSpy spy(&popup, &MainPopup::priceFiltersChanged);
            buttons(popup, QStringLiteral("badgeBtn_searing")).first()->click();
            st = popup.searchSnapshot().state;
            QVERIFY(!st.searing);
            QVERIFY(st.tangled);
            QCOMPARE(spy.count(), 1);
            QVERIFY(!buttons(popup, QStringLiteral("badgeBtn_searing")).first()->isChecked());

            buttons(popup, QStringLiteral("badgeBtn_tangled")).first()->click();
            st = popup.searchSnapshot().state;
            QVERIFY(!st.tangled);
            QVERIFY(!st.searing);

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

        // 2) 결합만: 양쪽에 결합. 결합 체크는 없고 헤더 배지로만 켜고 끔 (기본값이 켜짐이든 꺼짐이든)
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
            const bool initial = popup.searchSnapshot().state.synthesised;
            QCOMPARE(syn[0]->isChecked(), initial);
            QCOMPARE(syn[1]->isChecked(), initial);

            syn[1]->click();
            QCOMPARE(popup.searchSnapshot().state.synthesised, !initial);
            QCOMPARE(syn[0]->isChecked(), !initial);
            QCOMPARE(syn[1]->isChecked(), !initial);
            syn[0]->click();
            QCOMPARE(popup.searchSnapshot().state.synthesised, initial);
            QCOMPARE(syn[0]->isChecked(), initial);
            QCOMPARE(syn[1]->isChecked(), initial);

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

        // 4) 영향 둘: 왼쪽 첫째 / 오른쪽 둘째. 배지 <-> 영향 콤보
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
            a[0]->click();
            QCOMPARE(popup.searchSnapshot().state.influences, (QVector<int>{1}));
            QVERIFY(!a[0]->isChecked());
            QVERIFY(b[0]->isChecked());
            a[0]->click();
            QCOMPARE(popup.searchSnapshot().state.influences.size(), 2);
            QVERIFY(a[0]->isChecked());
        }
    }

    // 영향 콤보 항목 앞에 배지와 같은 문양 아이콘이 붙어야 함
    void influenceComboIcons()
    {
        MainPopup popup(m_kw);
        const auto sources = popup.influenceIconSources();
        QCOMPARE(sources.size(), 6);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString png = dir.filePath(QStringLiteral("s.png"));
        QPixmap pm(27, 27);
        pm.fill(Qt::red);
        QVERIFY(pm.save(png));
        popup.setBadgeIcon(QStringLiteral("symbol:") + sources[0].first, png);
        int combos = 0;
        for (QComboBox* c : popup.findChildren<QComboBox*>()) {
            if (c->count() < 2 || c->itemData(0).toInt() != -1 || c->itemText(0) != QStringLiteral("영향 없음"))
                continue;
            ++combos;
            QVERIFY(c->itemIcon(0).isNull());
            QVERIFY(!c->itemIcon(1).isNull());
            QVERIFY(c->itemIcon(2).isNull());
        }
        QCOMPARE(combos, 2);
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
};

QTEST_MAIN(TestAppFixes)
#include "test_ui.moc"
