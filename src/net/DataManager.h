// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/TradeDb.h"
#include "core/Types.h"
#include "net/TradeClient.h"

#include <QDateTime>
#include <QObject>
#include <QString>
#include <QUrl>
#include <functional>

namespace pts {

class Keywords;

// 거래소 데이터(stats/items/static/filters/leagues)를 게임 x 언어별로 받아서 캐시
//   <dataDir>/cache/<poe1|poe2>/<ko|en>/<what>.json
// ETag / Last-Modified (meta.json) 기반 304 Not Modified 조건부 요청으로 바뀐 파일만 내려받음.
class DataManager : public QObject {
    Q_OBJECT
public:
    // 매 실행(0일) 설정일 때 연속 재시작 스팸 방지용 최소 확인 간격 (30분)
    static constexpr qint64 kEveryRunCooldownSecs = 30 * 60;
    using Fetcher = std::function<void(const QUrl& url, const TradeClient::HttpCacheHeaders& cache,
                                       TradeClient::ConditionalCallback cb)>;

    DataManager(const QString& dataDir, TradeClient* client, QObject* parent = nullptr);

    static QStringList kinds();
    static QUrl matcherUrl(Game g, Lang l);
    static QUrl uniqueArtUrl(Game g); // 고유 그림 (APT/EE2 en/items.ndjson)
    static QUrl koNamesUrl(Game g);   // 한<->영 이름표 (APT/EE2 ko/items.ndjson)
    QString cacheDir(Game g, Lang l) const;
    bool hasCache(Game g) const;
    QDateTime updatedAt(Game g) const;
    bool isStale(Game g, int maxAgeDays, const QDateTime& now = QDateTime::currentDateTimeUtc()) const;

    // 한/영 둘 다 받음. 한쪽만 성공해도 ok=true (카카오가 죽어 있을 수 있음).
    // force=false 면 ETag/Last-Modified 로 304 Not Modified 를 확인해 바뀐 파일만 교체.
    // changed=false 면 모든 파일이 304 로 최신 상태라 메모리 재로딩 생략 가능.
    void update(Game g, std::function<void(bool ok, bool changed, const QString& error)> done, bool force = false);
    void setFetcherForTest(Fetcher fn) { m_fetcher = std::move(fn); }
    bool isUpdating(Game g) const { return m_updating[gi(g)]; }

    bool load(Game g, GameDb* out, const Keywords& kw, QString* error = nullptr) const;

signals:
    void progress(const QString& message);

private:
    QString m_dataDir;
    TradeClient* m_client;
    Fetcher m_fetcher;
    bool m_updating[2] = {false, false};
};

} // namespace pts
