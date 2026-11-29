// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/CheckedStore.h"
#include "core/ItemParser.h"
#include "core/Keywords.h"
#include "net/DataManager.h"
#include "net/Endpoints.h"
#include "net/IconCache.h"

#include <QFile>
#include <QUrl>
#include <QtTest>

using namespace pts;

namespace {

QString fixture(const QString& name)
{
    QFile f(QStringLiteral(PTS_FIXTURE_DIR "/") + name);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll()).remove(QLatin1Char('\r'));
}

} // namespace

class TestBadgeAssets : public QObject {
    Q_OBJECT

private:
    Keywords kw;
    GameDb dbs[2];
    CheckedStore checked;
    bool haveData = false;

private slots:
    void initTestCase()
    {
        Q_INIT_RESOURCE(resources);
        QString err;
        QVERIFY2(kw.load(QStringLiteral(":/data/parser.json"), &err), qPrintable(err));
        const QString dir = qEnvironmentVariable("PTS_TEST_DATA");
        if (!dir.isEmpty()) {
            DataManager dm(dir, nullptr);
            haveData = dm.load(Game::Poe1, &dbs[0], kw, &err);
        }
    }

    void itemSymbolEndpoints()
    {
        const QStringList keys = {
            QStringLiteral("fractured"),
            QStringLiteral("synthesised"),
            QStringLiteral("shaper"),
            QStringLiteral("elder"),
            QStringLiteral("crusader"),
            QStringLiteral("redeemer"),
            QStringLiteral("hunter"),
            QStringLiteral("warlord"),
            QStringLiteral("searing"),
            QStringLiteral("tangled"),
        };

        for (const QString& key : keys) {
            const QString u = endpoints::itemSymbol(key);
            QVERIFY2(!u.isEmpty(), qPrintable(key));
            QVERIFY2(u.startsWith(QStringLiteral("https://")), qPrintable(u));
            const QUrl parsed(u);
            QVERIFY2(parsed.isValid() && !parsed.host().isEmpty(), qPrintable(u));
            if (key == QStringLiteral("synthesised")) {
                QCOMPARE(u, QStringLiteral("https://www.poewiki.net/images/4/4c/Synthesised-item-symbol.png"));
            } else {
                QVERIFY2(u.startsWith(QStringLiteral("https://web.poecdn.com/protected/image/item/popup/")),
                         qPrintable(u));
            }
        }

        QVERIFY(endpoints::itemSymbol(QStringLiteral("unknown")).isEmpty());
        QVERIFY(endpoints::itemSymbol(QString()).isEmpty());
    }

    void iconCacheAbsoluteUrl()
    {
        const QString synthUrl = endpoints::itemSymbol(QStringLiteral("synthesised"));
        QCOMPARE(IconCache::absoluteUrl(synthUrl), synthUrl);
        QCOMPARE(IconCache::absoluteUrl(QStringLiteral("http://example.com/icon.png")),
                 QStringLiteral("http://example.com/icon.png"));
        QCOMPARE(IconCache::absoluteUrl(QStringLiteral("/gen/image/WzI1LDE0XQ/test.png")),
                 QStringLiteral("https://web.poecdn.com/gen/image/WzI1LDE0XQ/test.png"));
        QVERIFY(IconCache::absoluteUrl(QStringLiteral("gen/image/test.png")).isEmpty());
        QVERIFY(IconCache::absoluteUrl(QString()).isEmpty());
    }

    void parseKoRareGlovesEldritchFractured()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA not set");

        const QString text = fixture(QStringLiteral("poe1_ko_rare_gloves_eldritch_fractured.txt"));
        QVERIFY(!text.isEmpty());

        ItemParser parser(kw, dbs, &checked);
        QString err;
        const auto parsed = parser.parse(text, Game::Poe1, ParseOptions{}, &err);
        QVERIFY2(parsed.has_value(), qPrintable(err));

        QVERIFY(parsed->searing);
        QVERIFY(parsed->tangled);
        QVERIFY(parsed->fractured);
        QVERIFY(!parsed->synthesised);
        QCOMPARE(parsed->itemLevel, 84);
        QCOMPARE(parsed->type, QStringLiteral("암살자의 미트"));
    }

    void parseKoRareWandSynthesisedMirrored()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA not set");

        const QString text = fixture(QStringLiteral("poe1_ko_rare_wand_synthesised_mirrored.txt"));
        QVERIFY(!text.isEmpty());

        ItemParser parser(kw, dbs, &checked);
        QString err;
        const auto parsed = parser.parse(text, Game::Poe1, ParseOptions{}, &err);
        QVERIFY2(parsed.has_value(), qPrintable(err));

        QVERIFY(parsed->synthesised);
        QVERIFY(parsed->mirrored);
        QVERIFY(!parsed->fractured);
        QVERIFY(!parsed->searing);
        QVERIFY(!parsed->tangled);
        QCOMPARE(parsed->itemLevel, 87);
        QCOMPARE(parsed->type, QStringLiteral("부여된 마법봉"));
    }

    void parseKoRareBodyArmour6lTriDef()
    {
        if (!haveData)
            QSKIP("PTS_TEST_DATA not set");

        const QString text = fixture(QStringLiteral("poe1_ko_rare_body_armour_6l_tridef.txt"));
        QVERIFY(!text.isEmpty());

        ItemParser parser(kw, dbs, &checked);
        QString err;
        const auto parsed = parser.parse(text, Game::Poe1, ParseOptions{}, &err);
        QVERIFY2(parsed.has_value(), qPrintable(err));

        QCOMPARE(parsed->rarityId, QStringLiteral("rare"));
        QCOMPARE(parsed->category, QStringLiteral("armour.chest"));
        QCOMPARE(parsed->type, QStringLiteral("탐욕스러운 사슬옷"));
        QCOMPARE(parsed->itemLevel, 86);
        QCOMPARE(parsed->quality, 20);
        QCOMPARE(parsed->sockets, 6);
        QCOMPARE(parsed->links, 6);
        QVERIFY(parsed->checkSockets);
        QVERIFY(!parsed->fractured);
        QVERIFY(!parsed->synthesised);
        QVERIFY(!parsed->searing);
        QVERIFY(!parsed->tangled);

        auto findProp = [&](const QString& key) -> const ItemProp* {
            for (const ItemProp& p : parsed->props) {
                if (p.key == key)
                    return &p;
            }
            return nullptr;
        };
        const ItemProp* ar = findProp(QStringLiteral("ar"));
        const ItemProp* ev = findProp(QStringLiteral("ev"));
        const ItemProp* es = findProp(QStringLiteral("es"));
        QVERIFY(ar != nullptr);
        QVERIFY(ev != nullptr);
        QVERIFY(es != nullptr);
        QCOMPARE(ar->value, 427.0);
        QCOMPARE(ev->value, 427.0);
        QCOMPARE(es->value, 86.0);

        QStringList inflFlags;
        for (int idx : parsed->influences) {
            QVERIFY(idx >= 0 && idx < kw.influences().size());
            inflFlags << kw.influences()[idx].flag;
        }
        QCOMPARE(inflFlags.size(), 2);
        QVERIFY(inflFlags.contains(QStringLiteral("shaper_item")));
        QVERIFY(inflFlags.contains(QStringLiteral("elder_item")));

        QCOMPARE(parsed->mods.size(), 6);
        QVERIFY(parsed->unmatched.isEmpty());
        int craftedCount = 0;
        for (const ParsedMod& m : parsed->mods) {
            QVERIFY2(!m.unmatched, qPrintable(m.raw));
            if (m.modType == QStringLiteral("crafted"))
                ++craftedCount;
        }
        QCOMPARE(craftedCount, 1);
        QCOMPARE(parsed->emptyPrefixes, 0);
        QCOMPARE(parsed->emptySuffixes, 0);
    }
};

QTEST_MAIN(TestBadgeAssets)
#include "test_badge_assets.moc"
