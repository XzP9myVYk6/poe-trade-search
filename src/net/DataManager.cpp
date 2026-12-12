// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/DataManager.h"

#include "core/JsonUtil.h"
#include "core/Keywords.h"
#include "net/Endpoints.h"
#include "net/TradeClient.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <array>
#include <memory>

namespace pts {

namespace {

QJsonObject readMeta(const QString& dir)
{
    QJsonDocument doc;
    if (!json::readFile(QDir(dir).filePath(QStringLiteral("meta.json")), &doc))
        return {};
    return doc.object();
}

TradeClient::HttpCacheHeaders headersFromMeta(const QJsonObject& meta, const QString& key)
{
    const QJsonObject o = meta.value(key).toObject();
    return {o.value(QStringLiteral("etag")).toString(), o.value(QStringLiteral("last_modified")).toString()};
}

void mergeMetaEntry(QJsonObject& meta, const QString& key, const TradeClient::HttpCacheHeaders& resp, bool replace)
{
    QJsonObject entry = replace ? QJsonObject{} : meta.value(key).toObject();
    if (!resp.etag.isEmpty())
        entry.insert(QStringLiteral("etag"), resp.etag);
    if (!resp.lastModified.isEmpty())
        entry.insert(QStringLiteral("last_modified"), resp.lastModified);
    if (!entry.isEmpty())
        meta.insert(key, entry);
    else if (replace)
        meta.remove(key);
}

const QString kMatchers = QStringLiteral("matchers");
const QString kArt = QStringLiteral("art");
const QString kKoNames = QStringLiteral("names-ko"); // APT/EE2 ko/items.ndjson (한<->영 이름표)

QString fileNameForKind(const QString& kind)
{
    if (kind == kMatchers)
        return QStringLiteral("matchers.ndjson");
    if (kind == kArt)
        return QStringLiteral("unique-art.ndjson");
    if (kind == kKoNames)
        return QStringLiteral("names-ko.ndjson");
    return kind + QStringLiteral(".json");
}

// 없어도 되는 파일 (APT/EE2 데이터). 실패하면 예전 것 유지, 그래도 없으면 .tried 만 남겨 매 시작 재다운로드 방지
bool isOptionalKind(const QString& kind)
{
    return kind == kMatchers || kind == kArt || kind == kKoNames;
}

// 고유 그림은 영문 이름 기준이라 영문 폴더에만 받음.
// 한<->영 이름표도 영문 폴더에: 카카오가 안 돼 한국어 데이터를 교체하지 못해도 GitHub 에서 받은 표는 남게
QStringList optionalKinds(Lang l)
{
    return l == Lang::En ? QStringList{kMatchers, kArt, kKoNames} : QStringList{kMatchers};
}

QString triedFileFor(const QString& kind)
{
    return kind + QStringLiteral(".tried");
}

} // namespace

DataManager::DataManager(const QString& dataDir, TradeClient* client, QObject* parent)
    : QObject(parent), m_dataDir(dataDir), m_client(client)
{
}

QStringList DataManager::kinds()
{
    return {QStringLiteral("leagues"), QStringLiteral("stats"), QStringLiteral("items"), QStringLiteral("static"),
            QStringLiteral("filters")};
}

QString DataManager::cacheDir(Game g, Lang l) const
{
    return QDir(m_dataDir).filePath(QStringLiteral("cache/%1/%2").arg(gameKey(g), langKey(l)));
}

bool DataManager::hasCache(Game g) const
{
    for (Lang l : {Lang::Ko, Lang::En}) {
        if (QFileInfo::exists(QDir(cacheDir(g, l)).filePath(QStringLiteral("stats.json"))))
            return true;
    }
    return false;
}

QDateTime DataManager::updatedAt(Game g) const
{
    QDateTime best;
    for (Lang l : {Lang::Ko, Lang::En}) {
        QFile f(QDir(cacheDir(g, l)).filePath(QStringLiteral("updated.txt")));
        if (f.open(QIODevice::ReadOnly)) {
            const QDateTime t = QDateTime::fromString(QString::fromUtf8(f.readAll()).trimmed(), Qt::ISODate);
            if (t.isValid() && (!best.isValid() || t > best))
                best = t;
        }
    }
    return best;
}

namespace {

// Awakened PoE Trade (PoE1) / Exiled Exchange 2 (PoE2) 데이터, MIT 라이선스
QUrl aptDataUrl(Game g, Lang l, const QString& file)
{
    const QString repo = g == Game::Poe1 ? QStringLiteral("SnosMe/awakened-poe-trade")
                                         : QStringLiteral("Kvan7/Exiled-Exchange-2");
    return QUrl(QStringLiteral("https://raw.githubusercontent.com/%1/master/renderer/public/data/%2/%3")
                    .arg(repo, langKey(l), file));
}

} // namespace

QUrl DataManager::matcherUrl(Game g, Lang l)
{
    return aptDataUrl(g, l, QStringLiteral("stats.ndjson"));
}

QUrl DataManager::uniqueArtUrl(Game g)
{
    return aptDataUrl(g, Lang::En, QStringLiteral("items.ndjson"));
}

QUrl DataManager::koNamesUrl(Game g)
{
    return aptDataUrl(g, Lang::Ko, QStringLiteral("items.ndjson"));
}

bool DataManager::isStale(Game g, int maxAgeDays, const QDateTime& now) const
{
    if (!hasCache(g))
        return true;
    for (Lang l : {Lang::Ko, Lang::En}) {
        const QDir d(cacheDir(g, l));
        if (!QFileInfo::exists(d.filePath(QStringLiteral("stats.json"))))
            continue;
        for (const QString& k : optionalKinds(l)) {
            if (!QFileInfo::exists(d.filePath(fileNameForKind(k))) && !QFileInfo::exists(d.filePath(triedFileFor(k))))
                return true; // 매처·그림 데이터 생기기 전 캐시 (실패 기록이 있으면 매 시작마다 반복하지 않음)
        }
    }
    const QDateTime t = updatedAt(g);
    if (!t.isValid())
        return true;
    const qint64 elapsed = t.secsTo(now);
    // maxAgeDays <= 0: 매 실행 시 조건부 확인 (단, 30분 이내 연속 재실행은 생략)
    if (maxAgeDays <= 0)
        return elapsed >= kEveryRunCooldownSecs;
    return elapsed >= static_cast<qint64>(maxAgeDays) * 86400;
}

void DataManager::update(Game g, std::function<void(bool, bool, const QString&)> done, bool force)
{
    if (m_updating[gi(g)]) {
        if (done)
            done(false, false, QStringLiteral("이미 업데이트 중입니다"));
        return;
    }
    m_updating[gi(g)] = true;
    for (Lang l : {Lang::Ko, Lang::En})
        QDir(cacheDir(g, l) + QStringLiteral(".new")).removeRecursively();

    struct Job {
        Lang lang;
        QString kind;
    };
    QVector<Job> jobs;
    for (Lang l : {Lang::En, Lang::Ko}) {
        for (const QString& k : kinds())
            jobs.push_back({l, k});
        for (const QString& k : optionalKinds(l))
            jobs.push_back({l, k}); // 선택 (실패해도 됨)
    }

    struct State {
        int remaining = 0;
        std::array<int, 2> okLang = {0, 0};
        std::array<bool, 2> changedLang = {false, false};
        std::array<QSet<QString>, 2> reusedKinds;
        std::array<QJsonObject, 2> meta;
        QString lastError;
    };
    auto st = std::make_shared<State>();
    st->remaining = jobs.size();
    for (Lang l : {Lang::Ko, Lang::En})
        st->meta[li(l)] = force ? QJsonObject{} : readMeta(cacheDir(g, l));

    const quint64 token = m_client ? m_client->newToken() : 0;

    emit progress(QStringLiteral("%1 거래소 데이터 확인 중...").arg(g == Game::Poe1 ? QStringLiteral("PoE1") : QStringLiteral("PoE2")));

    for (const Job& j : jobs) {
        const QString dir = cacheDir(g, j.lang);
        const QString tmpDir = dir + QStringLiteral(".new");
        const bool isOptional = isOptionalKind(j.kind);
        const QString fileName = fileNameForKind(j.kind);
        const bool hasLocalFile = QFileInfo::exists(QDir(dir).filePath(fileName));
        TradeClient::HttpCacheHeaders condHeaders;
        if (!force && hasLocalFile)
            condHeaders = headersFromMeta(st->meta[li(j.lang)], j.kind);

        const QUrl url = j.kind == kMatchers ? matcherUrl(g, j.lang)
                         : j.kind == kArt    ? uniqueArtUrl(g)
                         : j.kind == kKoNames ? koNamesUrl(g)
                                             : endpoints::data(g, j.lang, j.kind);
        auto onReply = [this, g, j, dir, tmpDir, isOptional, fileName, hasLocalFile, st, done,
                        total = int(jobs.size())](int status, const QByteArray& body,
                                                  const TradeClient::HttpCacheHeaders& respHeaders,
                                                  const QString& error) {
            const int idx = li(j.lang);
            const bool notModified = error.isEmpty() && status == 304 && hasLocalFile;
            if (isOptional) {
                if (notModified) {
                    st->reusedKinds[idx].insert(j.kind);
                    mergeMetaEntry(st->meta[idx], j.kind, respHeaders, false);
                } else {
                    // 첫 줄이 JSON 객체면 ndjson 으로 봄 (한 줄짜리도)
                    const qsizetype nl = body.indexOf('\n');
                    const bool looks = error.isEmpty() && status == 200 &&
                                       QJsonDocument::fromJson(body.left(nl < 0 ? body.size() : nl)).isObject();
                    if (looks) {
                        if (json::writeRaw(QDir(tmpDir).filePath(fileName), body)) {
                            st->changedLang[idx] = true;
                            mergeMetaEntry(st->meta[idx], j.kind, respHeaders, true);
                        }
                    } else {
                        qWarning() << "optional data download failed" << j.kind << langKey(j.lang) << status << error;
                    }
                }
            } else if (notModified) {
                st->reusedKinds[idx].insert(j.kind);
                mergeMetaEntry(st->meta[idx], j.kind, respHeaders, false);
                st->okLang[idx]++;
            } else {
                bool ok = error.isEmpty() && status == 200 &&
                          QJsonDocument::fromJson(body).object().contains(QStringLiteral("result"));
                if (ok) {
                    QString werr;
                    ok = json::writeRaw(QDir(tmpDir).filePath(fileName), body, &werr);
                    if (!ok) {
                        st->lastError = werr;
                    } else {
                        st->changedLang[idx] = true;
                        mergeMetaEntry(st->meta[idx], j.kind, respHeaders, true);
                        st->okLang[idx]++;
                    }
                } else {
                    st->lastError = QStringLiteral("%1 %2: %3")
                                        .arg(langKey(j.lang), j.kind, error.isEmpty() ? QString::number(status) : error);
                }
            }
            emit progress(QStringLiteral("데이터 확인 중 %1/%2").arg(total - st->remaining + 1).arg(total));

            if (--(st->remaining) > 0)
                return;

            // 한 언어 단위로 전부 성공한 것만 교체 (전부 304 면 디스크 교체·메모리 재로딩 없이 타임스탬프만 갱신)
            bool anyOk = false;
            bool anyChanged = false;
            const QByteArray nowBytes = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toUtf8();
            for (Lang l : {Lang::Ko, Lang::En}) {
                const int liIdx = li(l);
                const QString d = cacheDir(g, l);
                const QString t = d + QStringLiteral(".new");
                if (st->okLang[liIdx] != kinds().size()) {
                    QDir(t).removeRecursively();
                    continue;
                }
                const QByteArray metaBytes = QJsonDocument(st->meta[liIdx]).toJson(QJsonDocument::Compact);
                if (!st->changedLang[liIdx] && QFileInfo::exists(d)) {
                    QDir(t).removeRecursively();
                    // 교체 분기와 같이, 매처·그림을 못 받았으면 시도 표시를 남김 (없으면 isStale 이 매 시작마다 true)
                    for (const QString& k : optionalKinds(l)) {
                        if (!QFileInfo::exists(QDir(d).filePath(fileNameForKind(k))))
                            json::writeRaw(QDir(d).filePath(triedFileFor(k)), QByteArrayLiteral("1"));
                    }
                    json::writeRaw(QDir(d).filePath(QStringLiteral("meta.json")), metaBytes);
                    json::writeRaw(QDir(d).filePath(QStringLiteral("updated.txt")), nowBytes);
                    anyOk = true;
                    continue;
                }
                // 일부 파일만 200 이고 나머지가 304 인 경우 기존 파일을 임시 폴더로 복사해 온전한 스냅샷 완성
                bool copyOk = true;
                for (const QString& k : kinds()) {
                    if (!st->reusedKinds[liIdx].contains(k))
                        continue;
                    const QString fn = fileNameForKind(k);
                    const QString src = QDir(d).filePath(fn);
                    const QString dst = QDir(t).filePath(fn);
                    QFile::remove(dst);
                    if (!QFile::copy(src, dst)) {
                        copyOk = false;
                        st->lastError = QStringLiteral("%1 캐시 파일(%2)을 복사하지 못했습니다").arg(langKey(l), fn);
                        break;
                    }
                }
                if (!copyOk) {
                    QDir(t).removeRecursively();
                    continue;
                }
                // 매처·그림을 새로 받지 않았으면(304 또는 실패) 예전 것 유지, 그래도 없으면 시도 표시만 남겨 무한 재다운로드 방지
                for (const QString& k : optionalKinds(l)) {
                    const QString fn = fileNameForKind(k);
                    const QString oldF = QDir(d).filePath(fn);
                    const QString newF = QDir(t).filePath(fn);
                    if (!QFileInfo::exists(newF) && QFileInfo::exists(oldF))
                        QFile::copy(oldF, newF);
                    if (!QFileInfo::exists(newF))
                        json::writeRaw(QDir(t).filePath(triedFileFor(k)), QByteArrayLiteral("1"));
                }
                json::writeRaw(QDir(t).filePath(QStringLiteral("meta.json")), metaBytes);

                const QString backup = d + QStringLiteral(".old");
                QDir(backup).removeRecursively();
                const bool hadOld = QFileInfo::exists(d);
                bool swapped = true;
                if (hadOld && !QDir().rename(d, backup))
                    swapped = false;
                if (swapped && QDir().rename(t, d)) {
                    QDir(backup).removeRecursively();
                    json::writeRaw(QDir(d).filePath(QStringLiteral("updated.txt")), nowBytes);
                    anyOk = true;
                    anyChanged = true;
                } else {
                    if (hadOld && QFileInfo::exists(backup) && !QFileInfo::exists(d))
                        QDir().rename(backup, d);
                    QDir(t).removeRecursively();
                    st->lastError = QStringLiteral("%1 캐시 폴더를 교체하지 못했습니다").arg(langKey(l));
                }
            }
            m_updating[gi(g)] = false;
            if (done)
                done(anyOk, anyChanged, anyOk ? QString() : st->lastError);
        };

        if (m_fetcher)
            m_fetcher(url, condHeaders, std::move(onReply));
        else if (m_client)
            m_client->getConditional(TradeClient::Policy::Data, url, condHeaders, std::move(onReply), token);
    }
}

bool DataManager::load(Game g, GameDb* out, const Keywords& kw, QString* error) const
{
    bool any = false;
    QString err;
    for (Lang l : {Lang::En, Lang::Ko}) {
        QString e;
        if ((*out)[l].load(cacheDir(g, l), &e))
            any = true;
        else if (!e.isEmpty())
            err = e;
    }
    (*out)[Lang::En].resolveScopes(kw, nullptr);
    (*out)[Lang::Ko].resolveScopes(kw, out->loaded(Lang::En) ? &(*out)[Lang::En] : nullptr);
    for (Lang l : {Lang::En, Lang::Ko}) {
        const QString mf = QDir(cacheDir(g, l)).filePath(fileNameForKind(kMatchers));
        if (QFileInfo::exists(mf) && !out->matchers[li(l)].load(mf))
            qWarning() << "matcher data load failed" << mf;
    }
    const QString af = QDir(cacheDir(g, Lang::En)).filePath(fileNameForKind(kArt));
    if (!QFileInfo::exists(af))
        out->art = UniqueArtDb();
    else if (!out->art.load(af))
        qWarning() << "unique art data load failed" << af;
    const QString nf = QDir(cacheDir(g, Lang::En)).filePath(fileNameForKind(kKoNames));
    if (!QFileInfo::exists(nf))
        out->koNames = ItemNames();
    else if (!out->koNames.load(nf))
        qWarning() << "ko item names load failed" << nf;
    if (!any && error)
        *error = err;
    return any;
}

} // namespace pts
