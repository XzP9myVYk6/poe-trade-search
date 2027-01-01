// SPDX-License-Identifier: GPL-3.0-or-later
// OCR 엔진 비교 (보상 목록 {OCR} 용). 이미지마다 엔진 x 언어 x 배율 x 전처리로 읽고, 정답 아이템을 몇 개 맞췄는지와 시간을 냄.
//
//   ocr_bench [--data <데이터 폴더>] [--paddle <onnxruntime 라이브러리> <모델 폴더>] [--windows]
//             [--winlangs ko,en] [--scales 1,2,3] [--preps 0,1,2] [--verbose] [--dump <out.json>] <image.png>...
//   ocr_bench --data <데이터 폴더> --replay <dump.json> [--verbose] <image.png>...
//   ocr_bench --fetch-paddle <모델 폴더>   (앱과 같은 방식으로 PaddleOCR 모델 받기)
//
// 이미지 옆 <image.png>.txt: 첫 줄 "region x y w h" (선택, 없으면 전체), 나머지 줄 = 정답 static id (한 줄에 하나, "id x2" 처럼 수량 가능)
// --dump: 읽은 글자를 JSON 으로 저장 (거래소 데이터 없이 돌릴 때, 예: Windows CI 러너). --replay: 그 JSON 을 다시 채점
#include "core/Keywords.h"
#include "core/RewardOcr.h"
#include "core/TradeDb.h"
#include "net/DataManager.h"
#include "ocr/OcrPrep.h"
#include "ocr/PaddleModels.h"
#ifdef PTS_PADDLE
#include "ocr/PaddleOcr.h"
#endif
#ifdef PTS_WINOCR
#include "platform/win/WinOcr.h"
#endif

#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QTextStream>

#include <cstdio>
#include <functional>

using namespace pts;

namespace {

struct Sample {
    QString path;
    QImage image;
    QMap<QString, int> expected; // id -> 수량
};

struct Result {
    int correct = 0;   // 정답 id 를 맞춤 (수량까지 같으면 qtyOk)
    int qtyOk = 0;
    int wrong = 0;     // 정답에 없는 id
    int expected = 0;
    double ms = 0;
    int runs = 0;
    int failed = 0;
};

QTextStream& out()
{
    static QTextStream s(stdout);
    return s;
}

bool loadSample(const QString& path, Sample* s)
{
    s->path = path;
    s->image = QImage(path);
    if (s->image.isNull())
        return false;
    QFile f(path + QStringLiteral(".txt"));
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
        for (QString line : lines) {
            line = line.trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
                continue;
            const QStringList parts = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
            if (parts[0] == QStringLiteral("region") && parts.size() == 5) {
                s->image = s->image.copy(parts[1].toInt(), parts[2].toInt(), parts[3].toInt(), parts[4].toInt());
                continue;
            }
            int qty = 1;
            if (parts.size() > 1 && parts[1].startsWith(QLatin1Char('x')))
                qty = parts[1].mid(1).toInt();
            s->expected[parts[0]] += qty;
        }
    }
    return true;
}

void score(const Sample& s, const OcrOutput& o, const GameDb& db, bool verbose, const QString& label, Result* r)
{
    ++r->runs;
    r->expected += s.expected.size();
    if (!o.ok) {
        ++r->failed;
        if (verbose)
            out() << "  " << label << " FAILED " << o.error << "\n";
        return;
    }
    r->ms += o.ms;
    QStringList unmatched;
    const QVector<RewardHit> hits = reward::match(o.lines, db, &unmatched);
    QMap<QString, int> got;
    for (const RewardHit& h : hits) {
        if (h.gem == RewardGem::None)
            got[h.id] += h.qty;
    }
    for (auto it = got.cbegin(); it != got.cend(); ++it) {
        if (s.expected.contains(it.key())) {
            ++r->correct;
            r->qtyOk += s.expected.value(it.key()) == it.value() ? 1 : 0;
        } else {
            ++r->wrong;
        }
    }
    if (verbose) {
        out() << "  " << label << QStringLiteral(" %1ms").arg(qRound(o.ms)) << " hits " << got.size() << "/" << s.expected.size()
              << "\n";
        for (const OcrLine& l : o.lines)
            out() << "      | " << l.text << "\n";
        for (auto it = got.cbegin(); it != got.cend(); ++it)
            out() << "      = " << it.key() << " x" << it.value() << (s.expected.contains(it.key()) ? "" : "  (WRONG)") << "\n";
        for (const RewardHit& h : hits) {
            if (h.gem != RewardGem::None)
                out() << "      = " << h.name << (h.gemLevel > 0 ? QStringLiteral(" (레벨 %1)").arg(h.gemLevel) : QString())
                      << " (거래소 조회)\n";
        }
    }
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    out().setEncoding(QStringConverter::Utf8);
    QString dataDir, dumpPath, replayPath;
    QString ortLib, modelDir;
    bool useWindows = false, verbose = false;
    QList<int> scales{1, 2, 3}, preps{0, 1, 2};
    QStringList winLangs{QStringLiteral("ko"), QStringLiteral("en")};
    QStringList images;
    const QStringList args = app.arguments();
    auto ints = [](const QString& s) {
        QList<int> v;
        for (const QString& p : s.split(QLatin1Char(',')))
            v << p.toInt();
        return v;
    };
    for (int i = 1; i < args.size(); ++i) {
        const QString a = args[i];
        if (a == QStringLiteral("--data") && i + 1 < args.size())
            dataDir = args[++i];
        else if (a == QStringLiteral("--paddle") && i + 2 < args.size()) {
            ortLib = args[++i];
            modelDir = args[++i];
        } else if (a == QStringLiteral("--windows"))
            useWindows = true;
        else if (a == QStringLiteral("--winlangs") && i + 1 < args.size())
            winLangs = args[++i].split(QLatin1Char(','), Qt::SkipEmptyParts);
        else if (a == QStringLiteral("--scales") && i + 1 < args.size())
            scales = ints(args[++i]);
        else if (a == QStringLiteral("--preps") && i + 1 < args.size())
            preps = ints(args[++i]);
        else if (a == QStringLiteral("--verbose"))
            verbose = true;
        else if (a == QStringLiteral("--dump") && i + 1 < args.size())
            dumpPath = args[++i];
        else if (a == QStringLiteral("--replay") && i + 1 < args.size())
            replayPath = args[++i];
        else if (a == QStringLiteral("--fetch-paddle") && i + 1 < args.size()) {
            PaddleModels models(args[++i]);
            QEventLoop loop;
            int rc = 1;
            QObject::connect(&models, &PaddleModels::progress, [](qint64 got, qint64 total) {
                static qint64 last = -1;
                if (got / 2000000 != last) {
                    last = got / 2000000;
                    out() << got << " / " << total << Qt::endl;
                }
            });
            QObject::connect(&models, &PaddleModels::finished, [&](bool ok, const QString& error) {
                out() << (ok ? QStringLiteral("ok") : error) << Qt::endl;
                rc = ok ? 0 : 1;
                loop.quit();
            });
            models.download();
            if (models.isDownloading())
                loop.exec();
            out() << "ready " << models.ready() << Qt::endl;
            return rc;
        }
        else
            images << a;
    }
    Q_INIT_RESOURCE(resources);
    Keywords kw;
    QString err;
    if (!kw.load(QStringLiteral(":/data/parser.json"), &err)) {
        out() << "parser.json: " << err << "\n";
        return 1;
    }
    GameDb db;
    const bool scoring = !dataDir.isEmpty();
    if (scoring) {
        DataManager dm(dataDir, nullptr);
        if (!dm.load(Game::Poe2, &db, kw, &err)) {
            out() << "data load failed: " << err << "\n";
            return 1;
        }
    } else if (dumpPath.isEmpty()) {
        out() << "--data 나 --dump 중 하나는 필요\n";
        return 1;
    }
    QVector<Sample> samples;
    for (const QString& p : images) {
        Sample s;
        if (loadSample(p, &s))
            samples.push_back(s);
        else
            out() << "skip (unreadable): " << p << "\n";
    }

    QMap<QString, Result> results; // "engine x2 원본"
    QStringList order;
    auto record = [&](const Sample& s, const QString& label, const OcrOutput& o) {
        if (!order.contains(label))
            order << label;
        if (scoring)
            score(s, o, db, verbose, label, &results[label]);
    };

    if (!replayPath.isEmpty()) {
        QFile f(replayPath);
        if (!f.open(QIODevice::ReadOnly)) {
            out() << "replay: " << f.errorString() << "\n";
            return 1;
        }
        const QJsonArray runs = QJsonDocument::fromJson(f.readAll()).array();
        for (const Sample& s : samples) {
            const QString name = QFileInfo(s.path).fileName();
            if (verbose)
                out() << "== " << s.path << "\n";
            for (const QJsonValue& v : runs) {
                const QJsonObject r = v.toObject();
                if (r.value(QStringLiteral("image")).toString() != name)
                    continue;
                OcrOutput o;
                o.ok = r.value(QStringLiteral("ok")).toBool();
                o.error = r.value(QStringLiteral("error")).toString();
                o.lang = r.value(QStringLiteral("lang")).toString();
                o.ms = r.value(QStringLiteral("ms")).toDouble();
                for (const QJsonValue& lv : r.value(QStringLiteral("lines")).toArray()) {
                    const QJsonObject l = lv.toObject();
                    o.lines.push_back({l.value(QStringLiteral("text")).toString(),
                                       QRectF(l.value(QStringLiteral("x")).toDouble(), l.value(QStringLiteral("y")).toDouble(),
                                              l.value(QStringLiteral("w")).toDouble(), l.value(QStringLiteral("h")).toDouble())});
                }
                record(s, r.value(QStringLiteral("label")).toString(), o);
            }
        }
    } else {
        // 엔진 목록: 이름 -> 실행 함수
        struct Engine {
            QString name;
            std::function<OcrOutput(const QImage&)> run;
        };
        QVector<Engine> engines;
#ifdef PTS_PADDLE
        static PaddleOcr paddle;
        if (!ortLib.isEmpty()) {
            out() << "paddle loading" << Qt::endl;
            if (paddle.load(ortLib, modelDir, &err)) {
                out() << "paddle loaded" << Qt::endl;
                engines.push_back({QStringLiteral("paddle"), [](const QImage& img) { return paddle.recognize(img); }});
                paddle.recognize(QImage(64, 64, QImage::Format_RGB888)); // 첫 실행 준비 시간은 빼고 잼
            } else {
                out() << "paddle load failed: " << err << Qt::endl;
            }
        }
#endif
#ifdef PTS_WINOCR
        if (useWindows) {
            QStringList langs;
            for (const std::wstring& l : winocr::languages())
                langs << QString::fromStdWString(l);
            out() << "windows ocr languages: " << langs.join(QStringLiteral(", ")) << Qt::endl;
            for (const QString& want : winLangs) {
                QString tag;
                for (const QString& l : langs)
                    if (l.toLower() == want || l.toLower().startsWith(want + QLatin1Char('-')))
                        tag = l;
                if (tag.isEmpty())
                    continue;
                engines.push_back({QStringLiteral("windows-") + want, [tag](const QImage& img) {
                                       const QImage a = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                                       const winocr::Result r = winocr::recognize(a.constBits(), a.width(), a.height(), tag.toStdWString());
                                       OcrOutput o;
                                       o.ok = r.ok;
                                       o.error = QString::fromStdWString(r.error);
                                       o.lang = QString::fromStdWString(r.lang);
                                       o.ms = r.ms;
                                       for (const winocr::Line& l : r.lines)
                                           o.lines.push_back({QString::fromStdWString(l.text), QRectF(l.x, l.y, l.w, l.h)});
                                       return o;
                                   }});
            }
        }
#endif
        Q_UNUSED(useWindows);
    Q_UNUSED(winLangs);
        if (engines.isEmpty()) {
            out() << "no engine (빌드에 PTS_PADDLE / PTS_WINOCR 가 없거나 불러오기 실패)\n";
            return 1;
        }

        QJsonArray dump;
        for (const Sample& s : samples) {
            if (verbose)
                out() << "== " << s.path << " (" << s.image.width() << "x" << s.image.height() << ")\n";
            for (const Engine& e : engines) {
                for (int scale : scales) {
                    for (int prep : preps) {
                        const QString label = QStringLiteral("%1 x%2 %3").arg(e.name).arg(scale).arg(reward::preprocessName(prep));
                        const QImage img = ocr::prepare(s.image, scale, prep);
                        OcrOutput o = e.run(img);
                        for (OcrLine& l : o.lines)
                            l.box = QRectF(l.box.x() / scale, l.box.y() / scale, l.box.width() / scale, l.box.height() / scale);
                        record(s, label, o);
                        if (!dumpPath.isEmpty()) {
                            QJsonArray lines;
                            for (const OcrLine& l : o.lines)
                                lines.append(QJsonObject{{QStringLiteral("text"), l.text},
                                                         {QStringLiteral("x"), l.box.x()},
                                                         {QStringLiteral("y"), l.box.y()},
                                                         {QStringLiteral("w"), l.box.width()},
                                                         {QStringLiteral("h"), l.box.height()}});
                            dump.append(QJsonObject{{QStringLiteral("image"), QFileInfo(s.path).fileName()},
                                                    {QStringLiteral("label"), label},
                                                    {QStringLiteral("ok"), o.ok},
                                                    {QStringLiteral("error"), o.error},
                                                    {QStringLiteral("lang"), o.lang},
                                                    {QStringLiteral("ms"), o.ms},
                                                    {QStringLiteral("lines"), lines}});
                        }
                        if (!scoring)
                            out() << QFileInfo(s.path).fileName() << "\t" << label << "\t" << (o.ok ? QStringLiteral("ok") : o.error) << "\t"
                                  << qRound(o.ms) << "ms\t" << o.lines.size() << " lines" << Qt::endl;
                    }
                }
            }
            out().flush();
        }
        if (!dumpPath.isEmpty()) {
            QFile f(dumpPath);
            if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(dump).toJson()) < 0) {
                out() << "dump: " << f.errorString() << "\n";
                return 1;
            }
        }
    }
    if (!scoring)
        return 0;
    out() << "\n설정\t맞춤\t수량까지\t오답\t정답수\t평균ms\t실패\n";
    for (const QString& label : order) {
        const Result& r = results[label];
        const int ok = r.runs - r.failed;
        out() << label << "\t" << r.correct << "\t" << r.qtyOk << "\t" << r.wrong << "\t" << r.expected << "\t"
              << (ok ? qRound(r.ms / ok) : 0) << "\t" << r.failed << "\n";
    }
    return 0;
}
