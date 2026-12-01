// SPDX-License-Identifier: GPL-3.0-or-later
// README 스크린샷 생성기 (오프스크린 렌더링)
//   QT_QPA_PLATFORM=offscreen readme_shots --data <PTS_TEST_DATA> --item <아이템 텍스트> --out docs/images
//                                          [--item-icon <이미지 URL 또는 파일>]
// 시세 팝업(search-popup.png)과 설정 창 기본/단축키 탭(settings-basic.png, settings-shortcuts.png)을 만든다.
// 매물은 가짜이고, 판매자 계정 번호는 실제 계정(#4자리)에 있을 수 없는 5자리로 넣는다.
// 화폐·이름띠 문양·아이템 그림은 poecdn 에서 받는다 (실패하면 그림 없이 글자로).
// README 의 장갑(암살자의 미트) 그림 URL 은 docs/DEVELOPMENT.md 의 재생성 명령에 있음.
#include "core/CheckedStore.h"
#include "core/Config.h"
#include "core/ItemParser.h"
#include "core/Keywords.h"
#include "core/PriceEstimate.h"
#include "core/PriceSummary.h"
#include "net/DataManager.h"
#include "net/Endpoints.h"
#include "net/IconCache.h"
#include "net/PriceSession.h"
#include "net/RateLimiter.h"
#include "ui/MainPopup.h"
#include "ui/SettingsDialog.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QPalette>
#include <QStyleFactory>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>

using namespace pts;

namespace {

// main.cpp 의 다크 팔레트와 같게 (오프스크린은 OS 다크 모드가 없음)
void applyDarkPalette(QApplication& app)
{
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QPalette p;
    const QColor win(0x20, 0x20, 0x20), base(0x16, 0x16, 0x16), text(0xe6, 0xe6, 0xe6);
    p.setColor(QPalette::Window, win);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, QColor(0x24, 0x24, 0x24));
    p.setColor(QPalette::ToolTipBase, QColor(0x2b, 0x2b, 0x2b));
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, QColor(0x2d, 0x2d, 0x2d));
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, Qt::red);
    p.setColor(QPalette::Highlight, QColor(0x3d, 0x6f, 0xb4));
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::PlaceholderText, QColor(0x80, 0x80, 0x80));
    p.setColor(QPalette::Mid, QColor(0x55, 0x55, 0x55));
    p.setColor(QPalette::Disabled, QPalette::Text, QColor(0x70, 0x70, 0x70));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(0x70, 0x70, 0x70));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x70, 0x70, 0x70));
    app.setPalette(p);
}

void settle()
{
    for (int i = 0; i < 6; ++i) {
        QCoreApplication::sendPostedEvents();
        QCoreApplication::processEvents();
    }
}

// 받은 그림 경로 (실패하면 빈 문자열). 받는 동안 이벤트 루프를 돌림
QString fetchIcon(IconCache& cache, const QString& url)
{
    if (url.isEmpty())
        return {};
    if (QFileInfo::exists(url))
        return url;
    QString result;
    bool done = false;
    QEventLoop loop;
    cache.get(url, [&](const QString& path) {
        result = path;
        done = true;
        loop.quit();
    });
    if (!done) {
        QTimer::singleShot(15000, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return result;
}

// 가짜 매물: 계정 번호 5자리 (실제 계정은 #4자리라 겹칠 수 없음)
QVector<Listing> fakeListings(const QDateTime& now)
{
    struct Row {
        double amount;
        int ilvl;
        int minutesAgo;
        const char* account;
        int online;
    };
    const Row rows[] = {
        {12, 84, 18, "ExileAlpha#10248", 1},    {14, 85, 42, "WraeclastCraft#33190", 1},
        {15, 84, 65, "OriathTrader#77421", 1},  {15, 84, 130, "KalguurForge#55013", 2},
        {16, 86, 190, "AtlasRunner#88206", 1},  {18, 85, 300, "DelveMaster#41907", 1},
        {20, 84, 540, "SearingBlade#20946", 0},
    };
    QVector<Listing> out;
    for (const Row& r : rows) {
        Listing l;
        l.amount = r.amount;
        l.currency = QStringLiteral("chaos");
        l.account = QString::fromLatin1(r.account);
        l.indexed = now.addSecs(-60LL * r.minutesAgo);
        l.ilvl = r.ilvl;
        l.online = r.online;
        out.push_back(l);
    }
    return out;
}

} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    Q_INIT_RESOURCE(resources);
    applyDarkPalette(app);

    QCommandLineParser cli;
    cli.addHelpOption();
    cli.addOption({QStringLiteral("data"), QStringLiteral("cache/poe1/... 가 있는 데이터 폴더"), QStringLiteral("dir")});
    cli.addOption({QStringLiteral("item"), QStringLiteral("아이템 텍스트 파일 (PoE1)"), QStringLiteral("file")});
    cli.addOption({QStringLiteral("out"), QStringLiteral("PNG 저장 폴더"), QStringLiteral("dir")});
    cli.addOption({QStringLiteral("item-icon"), QStringLiteral("이름 띠 아이템 그림 (URL 또는 파일)"), QStringLiteral("src")});
    cli.process(app);
    const QString dataDir = cli.value(QStringLiteral("data")), itemFile = cli.value(QStringLiteral("item")),
                  outDir = cli.value(QStringLiteral("out"));
    if (dataDir.isEmpty() || itemFile.isEmpty() || outDir.isEmpty())
        cli.showHelp(2);
    QDir().mkpath(outDir);

    Keywords kw;
    QString err;
    if (!kw.load(QStringLiteral(":/data/parser.json"), &err)) {
        qCritical() << "parser.json" << err;
        return 1;
    }
    GameDb dbs[2];
    DataManager dm(dataDir, nullptr);
    if (!dm.load(Game::Poe1, &dbs[0], kw, &err)) {
        qCritical() << "data" << err;
        return 1;
    }
    dm.load(Game::Poe2, &dbs[1], kw, &err); // 설정 창 PoE2 리그 목록용 (없어도 됨)
    QFile f(itemFile);
    if (!f.open(QIODevice::ReadOnly)) {
        qCritical() << "item" << itemFile;
        return 1;
    }
    CheckedStore checked;
    ItemParser parser(kw, dbs, &checked);
    const auto item = parser.parse(QString::fromUtf8(f.readAll()), Game::Poe1, {}, &err);
    if (!item) {
        qCritical() << "parse" << err;
        return 1;
    }

    Config cfg = Config::defaults();
    for (const Game g : {Game::Poe1, Game::Poe2}) {
        for (const auto& l : dbs[gi(g)][Lang::En].leagues()) {
            if (!l.id.contains(QStringLiteral("Standard")) && !l.id.contains(QStringLiteral("Hardcore"))) {
                cfg.setLeague(g, l.id); // 지금 리그
                break;
            }
        }
    }

    // 그림: 화폐(가격 칸·추정가)와 이름 띠 아이템
    QTemporaryDir iconDir;
    IconCache icons(iconDir.path());
    MainPopup popup(kw);
    for (const char* id : {"chaos", "divine"}) {
        const StaticEntry* s = dbs[0][item->lang].staticById(QString::fromLatin1(id));
        const QString path = s ? fetchIcon(icons, s->image) : QString();
        if (path.isEmpty())
            continue;
        popup.setUnitIcon(shortCurrencyName(QString::fromLatin1(id)), path);
        popup.setUnitIcon(s->text, path);
    }
    popup.showItem(*item, &dbs[0], cfg, item->lang);
    popup.setLeagueTitle(cfg.league);
    // 이름띠 양쪽 문양 (영향·작열의 총주교·세계 포식자·분열·결합): 앱(Application::showParsedItem)과 같은 순서로
    // 게임 이름판 문양을 먼저, 못 받으면 해당 오브 그림
    for (const auto& src : popup.badgeIconSources()) {
        const QString symbol = src.first, id = src.second;
        const QString symbolPath = fetchIcon(icons, endpoints::itemSymbol(symbol));
        if (!symbolPath.isEmpty()) {
            popup.setBadgeSymbol(symbol, symbolPath);
            continue;
        }
        if (const StaticEntry* s = dbs[0][item->lang].staticById(id)) {
            const QString orbPath = fetchIcon(icons, s->image);
            if (!orbPath.isEmpty())
                popup.setBadgeIcon(id, orbPath);
        }
    }
    const QString itemIcon = fetchIcon(icons, cli.value(QStringLiteral("item-icon")));
    if (!itemIcon.isEmpty())
        popup.setIcon(itemIcon);
    popup.fitToAvailableHeight(1040);
    popup.show();
    settle();

    // 가짜 매물로 실제 앱과 같은 계산(환산·추정가·경과 시간)
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const QVector<Listing> listings = fakeListings(now);
    Rates rates;
    rates.base = QStringLiteral("chaos");
    rates.toBase = {{QStringLiteral("chaos"), 1.0}, {QStringLiteral("divine"), 160.0}};
    rates.at = now;
    constexpr int kTotal = 24;
    popup.priceBusy(QStringLiteral("조회 중..."));
    PriceColumns cols;
    cols.dps = item->hasDps;
    cols.kind = false;
    popup.priceColumns(cols);
    for (const Listing& l : listings) {
        PriceRow pr;
        pr.priceText = PriceSummary::formatAmount(l.amount) + QLatin1Char(' ') + shortCurrencyName(l.currency);
        pr.conversionText = formatConversion(l.amount, l.currency, rates);
        pr.ilvlText = QString::number(l.ilvl);
        pr.kindText = QStringLiteral("일반");
        pr.agoText = PriceSummary::ago(l.indexed, now);
        pr.account = l.account;
        pr.amount = l.amount;
        pr.currency = l.currency;
        pr.online = l.online;
        popup.priceAddRow(pr);
    }
    const Estimate e = estimatePrice(listings, rates);
    const PriceTag note = displayPrice(e.value, rates);
    popup.priceDone(formatEstimate(e, rates, kTotal),
                    QStringLiteral("%1/%2 검색").arg(listings.size()).arg(kTotal), QString(), note.amount, note.currency);
    popup.pricePageStatus(true, static_cast<int>(listings.size()), kTotal);
    RateLimiter limiter;
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    limiter.record(RateLimiter::Policy::Search, nowMs - 2000);
    popup.setRateLimitStatus(limiter.status(RateLimiter::Policy::Search, nowMs));
    settle();
    popup.grab().save(QDir(outDir).filePath(QStringLiteral("search-popup.png")));

    // 설정 창: 기본 탭 / 단축키 탭
    SettingsDialog dlg(cfg, dbs, &checked, {}, QStringLiteral("v" PTS_VERSION), QStringLiteral("지금 확인"));
    dlg.resize(600, 660);
    dlg.show();
    settle();
    dlg.grab().save(QDir(outDir).filePath(QStringLiteral("settings-basic.png")));
    if (auto* tabs = dlg.findChild<QTabWidget*>()) {
        tabs->setCurrentIndex(1);
        dlg.resize(600, 480);
        settle();
        dlg.grab().save(QDir(outDir).filePath(QStringLiteral("settings-shortcuts.png")));
    }
    return 0;
}
