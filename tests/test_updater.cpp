// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/Updater.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>
#include <QUrl>

using namespace pts;

namespace {

Updater::Release makeRelease(const QString& tag)
{
    Updater::Release r;
    r.tag = tag;
    r.version = tag.startsWith(QLatin1Char('v')) ? tag.mid(1) : tag;
    r.page = QStringLiteral("https://example.com/releases/%1").arg(tag);
    r.zipUrl = QStringLiteral("https://example.com/download/%1.zip").arg(tag);
    r.shaUrl = r.zipUrl + QStringLiteral(".sha256");
    return r;
}

QJsonObject releaseJson(const QString& tag, const QStringList& assetNames)
{
    QJsonArray assets;
    for (const QString& name : assetNames)
        assets.append(QJsonObject{{QStringLiteral("name"), name},
                                  {QStringLiteral("browser_download_url"), QStringLiteral("https://dl/") + name}});
    return QJsonObject{{QStringLiteral("tag_name"), tag},
                       {QStringLiteral("html_url"), QStringLiteral("https://example.com/releases/") + tag},
                       {QStringLiteral("assets"), assets}};
}

} // namespace

class TestUpdater : public QObject {
    Q_OBJECT

private slots:
    void newerReleaseClearsOldDownloadedZipAndDedupesSameTag()
    {
        Updater::Release serverRel = makeRelease(QStringLiteral("v1.0.0"));
        int downloadCalls = 0;
        QString lastDownloadedTag;
        QStringList installedZips;
        bool safe = false; // 팝업 열려 있음

        Updater::Hooks hooks;
        hooks.dataDir = QStringLiteral("/tmp/pts-data");
        hooks.applyDeferMs = 200;
        hooks.canSelfInstall = [](QString*) { return true; };
        hooks.isSafeToApply = [&]() { return safe; };
        hooks.check = [&](auto cb) { cb(&serverRel, QString()); };
        hooks.download = [&](const Updater::Release& rel, auto cb) {
            ++downloadCalls;
            lastDownloadedTag = rel.tag;
            cb(QStringLiteral("/tmp/%1.zip").arg(rel.tag), QString());
        };
        hooks.install = [&](const QString& zip, QString*, const QString&) {
            installedZips.push_back(zip);
            return true;
        };

        Updater updater(QStringLiteral("owner/repo"), QStringLiteral("/tmp/pts-upd"), hooks);
        updater.setMode(Updater::Mode::Notify);

        int noticeCount = 0;
        connect(&updater, &Updater::notification, this, [&](const QString&, bool, bool clickable) {
            if (clickable)
                ++noticeCount;
        });

        // 1) v1.0.0 발견 -> 알림 1회
        updater.checkForUpdate(false);
        QCOMPARE(updater.latestRelease().tag, QStringLiteral("v1.0.0"));
        QCOMPARE(noticeCount, 1);
        QVERIFY(updater.noticeShown());
        QCOMPARE(updater.buttonText(), QStringLiteral("v1.0.0 설치"));

        // 2) v1.0.0 다운로드 완료 (안전하지 않아 적용 지연)
        updater.installUpdate();
        QCOMPARE(downloadCalls, 1);
        QCOMPARE(updater.downloadedPath(), QStringLiteral("/tmp/v1.0.0.zip"));
        QVERIFY(updater.applyPending());

        // 3) 같은 태그 v1.0.0 재확인 -> 중복 알림 안 띄우고 받아둔 zip 유지
        updater.checkForUpdate(false);
        QCOMPARE(noticeCount, 1);
        QCOMPARE(updater.downloadedPath(), QStringLiteral("/tmp/v1.0.0.zip"));

        // 4) 더 새 버전 v1.1.0 도착 (v0.0.48 수정) -> 기존 zip 삭제 + 지연 타이머 취소 + 새 알림
        serverRel = makeRelease(QStringLiteral("v1.1.0"));
        updater.checkForUpdate(false);
        QCOMPARE(updater.latestRelease().tag, QStringLiteral("v1.1.0"));
        QVERIFY(updater.downloadedPath().isEmpty());
        QVERIFY(!updater.applyPending());
        QCOMPARE(noticeCount, 2);

        // 5) 설치 시 새 버전 v1.1.0 을 새로 다운로드해서 설치
        safe = true;
        updater.installUpdate();
        QCOMPARE(downloadCalls, 2);
        QCOMPARE(lastDownloadedTag, QStringLiteral("v1.1.0"));
        QCOMPARE(installedZips, QStringList{QStringLiteral("/tmp/v1.1.0.zip")});
    }

    void preventsDoubleInstallAndSchedulesSingleDeferredTimer()
    {
        const Updater::Release rel = makeRelease(QStringLiteral("v1.0.0"));
        bool safe = false;
        int safeChecks = 0;
        int installCalls = 0;
        int quitCalls = 0;

        Updater::Hooks hooks;
        hooks.dataDir = QStringLiteral("/tmp/pts-data");
        hooks.applyDeferMs = 120;
        hooks.canSelfInstall = [](QString*) { return true; };
        hooks.isSafeToApply = [&]() {
            ++safeChecks;
            return safe;
        };
        hooks.check = [&](auto cb) { cb(&rel, QString()); };
        hooks.download = [&](const Updater::Release& r, auto cb) {
            cb(QStringLiteral("/tmp/%1.zip").arg(r.tag), QString());
        };
        hooks.install = [&](const QString&, QString*, const QString&) {
            ++installCalls;
            return true;
        };

        Updater updater(QStringLiteral("owner/repo"), QStringLiteral("/tmp/pts-upd"), hooks);
        connect(&updater, &Updater::quitRequested, this, [&]() { ++quitCalls; });

        updater.checkForUpdate(false);
        updater.installUpdate(); // 다운로드 완료 -> safe==false -> 지연 타이머 1개 예약
        QVERIFY(updater.applyPending());
        QCOMPARE(installCalls, 0);
        const int checksAfterFirst = safeChecks;
        QCOMPARE(checksAfterFirst, 1);

        // 팝업이 열린 상태에서 여러 번 설치 호출해도 추가 타이머를 겹쳐 예약하지 않음 (v0.0.48)
        updater.installUpdate();
        updater.installUpdate();
        updater.installUpdate();
        QCOMPARE(safeChecks, checksAfterFirst + 3);
        QVERIFY(updater.applyPending());

        // 한 번의 지연 주기가 돌 때 타이머는 딱 한 번만 발화해야 함 (Windows 15.6ms 타이머 해상도·CI 지터에도 흔들리지 않게 대기)
        const int checksBeforeTick = safeChecks;
        QTRY_VERIFY_WITH_TIMEOUT(safeChecks > checksBeforeTick, 1500);
        QCOMPARE(safeChecks, checksBeforeTick + 1);
        QCOMPARE(installCalls, 0);

        // 이제 안전해지면 단 한 번만 설치 & 종료 요청
        safe = true;
        QTRY_COMPARE_WITH_TIMEOUT(installCalls, 1, 1500);
        QCOMPARE(quitCalls, 1);
        QVERIFY(updater.applying());
        QVERIFY(!updater.applyPending());

        // 이미 applying 상태에서는 다시 호출해도 이중 설치 금지 (v0.0.48)
        updater.installUpdate();
        updater.checkForUpdate(true);
        QTest::qWait(150);
        QCOMPARE(installCalls, 1);
        QCOMPARE(quitCalls, 1);
    }

    void busyDownloadIgnoresDuplicateInstallWithoutErrorNotice()
    {
        const Updater::Release rel = makeRelease(QStringLiteral("v1.0.0"));
        int downloadCalls = 0;
        int installCalls = 0;
        int warningCount = 0;
        std::function<void(const QString&, const QString&)> pendingDownload;

        Updater::Hooks hooks;
        hooks.canSelfInstall = [](QString*) { return true; };
        hooks.isSafeToApply = []() { return true; };
        hooks.check = [&](auto cb) { cb(&rel, QString()); };
        hooks.download = [&](const Updater::Release&, auto cb) {
            ++downloadCalls;
            pendingDownload = std::move(cb);
        };
        hooks.install = [&](const QString&, QString*, const QString&) {
            ++installCalls;
            return true;
        };

        Updater updater(QStringLiteral("owner/repo"), QStringLiteral("/tmp/pts-upd"), hooks);
        connect(&updater, &Updater::notification, this, [&](const QString&, bool warning, bool) {
            if (warning)
                ++warningCount;
        });

        updater.checkForUpdate(false);
        updater.installUpdate();
        QVERIFY(updater.busy());
        QCOMPARE(downloadCalls, 1);

        // 다운로드 중 중복 설치 호출 -> 두 번째 다운로드나 경고 알림 없이 무시 (v0.0.48)
        updater.installUpdate();
        updater.triggerManual();
        QCOMPARE(downloadCalls, 1);
        QCOMPARE(warningCount, 0);
        QCOMPARE(installCalls, 0);

        // 진행 중이던 다운로드가 끝나면 자연스럽게 1회 설치
        QVERIFY(static_cast<bool>(pendingDownload));
        pendingDownload(QStringLiteral("/tmp/v1.0.0.zip"), QString());
        QVERIFY(!updater.busy());
        QCOMPARE(installCalls, 1);
        QCOMPARE(warningCount, 0);
    }

    // 백그라운드 확인 중에 누른 설치가 버려지지 않고 확인이 끝난 뒤 1회 진행
    void installClickDuringBackgroundCheckRunsAfterCheck()
    {
        const Updater::Release rel = makeRelease(QStringLiteral("v1.0.0"));
        bool holdCheck = false;
        std::function<void(const Updater::Release*, const QString&)> pendingCheck;
        int downloadCalls = 0;
        int installCalls = 0;

        Updater::Hooks hooks;
        hooks.canSelfInstall = [](QString*) { return true; };
        hooks.isSafeToApply = []() { return true; };
        hooks.check = [&](auto cb) {
            if (holdCheck)
                pendingCheck = std::move(cb);
            else
                cb(&rel, QString());
        };
        hooks.download = [&](const Updater::Release&, auto cb) {
            ++downloadCalls;
            cb(QStringLiteral("/tmp/v1.0.0.zip"), QString());
        };
        hooks.install = [&](const QString&, QString*, const QString&) {
            ++installCalls;
            return true;
        };

        Updater updater(QStringLiteral("owner/repo"), QStringLiteral("/tmp/pts-upd"), hooks);
        QCOMPARE(updater.mode(), Updater::Mode::Notify);

        updater.checkForUpdate(false); // 알림 모드: 새 버전만 알고 설치는 안 함
        QVERIFY(updater.hasUpdate());
        QCOMPARE(downloadCalls, 0);

        holdCheck = true;
        updater.checkForUpdate(false);
        QVERIFY(updater.busy());
        updater.installUpdate(); // 확인 중 클릭
        QCOMPARE(downloadCalls, 0);

        QVERIFY(static_cast<bool>(pendingCheck));
        pendingCheck(&rel, QString());
        QCOMPARE(downloadCalls, 1);
        QCOMPARE(installCalls, 1);
        QVERIFY(updater.applying());
    }

    void deferredApplyTriggersWhenSafe()
    {
        const Updater::Release rel = makeRelease(QStringLiteral("v2.0.0"));
        bool safe = false;
        int safeChecks = 0;
        QString installedZip;
        QString installedDataDir;
        int quitCalls = 0;

        Updater::Hooks hooks;
        hooks.dataDir = QStringLiteral("/custom/data");
        hooks.applyDeferMs = 50;
        hooks.canSelfInstall = [](QString*) { return true; };
        hooks.isSafeToApply = [&]() {
            ++safeChecks;
            return safe;
        };
        hooks.check = [&](auto cb) { cb(&rel, QString()); };
        hooks.download = [&](const Updater::Release& r, auto cb) {
            cb(QStringLiteral("/tmp/%1.zip").arg(r.tag), QString());
        };
        hooks.install = [&](const QString& zip, QString*, const QString& dataDir) {
            installedZip = zip;
            installedDataDir = dataDir;
            return true;
        };

        Updater updater(QStringLiteral("owner/repo"), QStringLiteral("/tmp/pts-upd"), hooks);
        updater.setMode(Updater::Mode::Auto);
        connect(&updater, &Updater::quitRequested, this, [&]() { ++quitCalls; });

        updater.checkForUpdate(false);
        QVERIFY(updater.applyPending());
        QCOMPARE(quitCalls, 0);

        // 한 번 이상 지연 확인을 거쳐도 safe==false 면 대기
        QTRY_VERIFY_WITH_TIMEOUT(safeChecks >= 2, 1500);
        QVERIFY(updater.applyPending());
        QCOMPARE(quitCalls, 0);

        // safe==true 전환 직후 설치 & 종료 요청 발생
        safe = true;
        QTRY_COMPARE_WITH_TIMEOUT(quitCalls, 1, 1500);
        QCOMPARE(installedZip, QStringLiteral("/tmp/v2.0.0.zip"));
        QCOMPARE(installedDataDir, QStringLiteral("/custom/data"));
        QVERIFY(updater.applying());
        QVERIFY(!updater.applyPending());
    }

    void nonSelfInstallableOpensReleasePageInsteadOfDownloading()
    {
        const Updater::Release rel = makeRelease(QStringLiteral("v1.2.3"));
        int downloadCalls = 0;
        int installCalls = 0;
        QVector<QUrl> openedUrls;
        QStringList messages;

        Updater::Hooks hooks;
        hooks.canSelfInstall = [](QString* why) {
            if (why)
                *why = QStringLiteral("개발 빌드");
            return false;
        };
        hooks.check = [&](auto cb) { cb(&rel, QString()); };
        hooks.download = [&](const Updater::Release&, auto) { ++downloadCalls; };
        hooks.install = [&](const QString&, QString*, const QString&) {
            ++installCalls;
            return true;
        };

        Updater updater(QStringLiteral("owner/repo"), QStringLiteral("/tmp/pts-upd"), hooks);
        connect(&updater, &Updater::openPageRequested, this, [&](const QUrl& url) { openedUrls.push_back(url); });
        connect(&updater, &Updater::notification, this, [&](const QString& msg, bool, bool) { messages.push_back(msg); });

        // 1) 자동 확인(Notify): 알림만 띄우고 페이지/다운로드 안 함
        updater.checkForUpdate(false);
        QCOMPARE(downloadCalls, 0);
        QCOMPARE(installCalls, 0);
        QVERIFY(openedUrls.isEmpty());
        QVERIFY(updater.noticeShown());
        QCOMPARE(updater.buttonText(), QStringLiteral("v1.2.3 릴리즈 페이지 열기"));
        QCOMPARE(updater.trayActionText(), QStringLiteral("새 버전 v1.2.3 릴리즈 페이지 열기"));

        // 2) 알림 클릭 -> 다운로드 대신 릴리즈 페이지 열기 요청
        updater.onNoticeClicked();
        QCOMPARE(downloadCalls, 0);
        QCOMPARE(installCalls, 0);
        QCOMPARE(openedUrls.size(), 1);
        QCOMPARE(openedUrls.last(), QUrl(rel.page));

        // 3) 다른 알림으로 덮이면 clearNoticeShown() -> 알림 클릭 무시
        updater.clearNoticeShown();
        updater.onNoticeClicked();
        QCOMPARE(openedUrls.size(), 1);

        // 4) 수동 확인 -> 사유 알림 + 즉시 릴리즈 페이지 열기
        Updater updater2(QStringLiteral("owner/repo"), QStringLiteral("/tmp/pts-upd"), hooks);
        QVector<QUrl> opened2;
        connect(&updater2, &Updater::openPageRequested, this, [&](const QUrl& url) { opened2.push_back(url); });
        updater2.checkForUpdate(true);
        QCOMPARE(downloadCalls, 0);
        QCOMPARE(opened2, QVector<QUrl>{QUrl(rel.page)});
    }
    void parseReleasePrefersVersionedAssetNames()
    {
        // 새 릴리즈: 태그 붙은 파일 + v0.0.68 이하 호환용 고정 이름 파일 둘 다 올라감
        const auto rel = Updater::parseRelease(releaseJson(
            QStringLiteral("v0.0.69"),
            {QStringLiteral("PoeTradeSearch-Setup-v0.0.69.exe"), QStringLiteral("PoeTradeSearch-Setup-v0.0.69.exe.sha256"),
             QStringLiteral("PoeTradeSearch-win64-v0.0.69.zip"), QStringLiteral("PoeTradeSearch-win64-v0.0.69.zip.sha256"),
             QStringLiteral("PoeTradeSearch-Setup.exe"), QStringLiteral("PoeTradeSearch-Setup.exe.sha256"),
             QStringLiteral("PoeTradeSearch-win64.zip"), QStringLiteral("PoeTradeSearch-win64.zip.sha256")}));
        QCOMPARE(rel.version, QStringLiteral("0.0.69"));
        QCOMPARE(rel.setupUrl, QStringLiteral("https://dl/PoeTradeSearch-Setup-v0.0.69.exe"));
        QCOMPARE(rel.setupShaUrl, QStringLiteral("https://dl/PoeTradeSearch-Setup-v0.0.69.exe.sha256"));
        QCOMPARE(rel.zipUrl, QStringLiteral("https://dl/PoeTradeSearch-win64-v0.0.69.zip"));
        QCOMPARE(rel.shaUrl, QStringLiteral("https://dl/PoeTradeSearch-win64-v0.0.69.zip.sha256"));
    }

    void parseReleaseFallsBackToLegacyNamesAndNeedsShaPair()
    {
        // 옛 릴리즈(고정 이름만) 도 읽힘. 다른 태그 파일은 무시, .sha256 없는 짝은 안 씀
        const auto rel = Updater::parseRelease(releaseJson(
            QStringLiteral("v0.0.68"),
            {QStringLiteral("PoeTradeSearch-win64-v0.0.67.zip"), QStringLiteral("PoeTradeSearch-win64-v0.0.67.zip.sha256"),
             QStringLiteral("PoeTradeSearch-win64.zip"), QStringLiteral("PoeTradeSearch-win64.zip.sha256"),
             QStringLiteral("PoeTradeSearch-Setup-v0.0.68.exe")}));
        QCOMPARE(rel.zipUrl, QStringLiteral("https://dl/PoeTradeSearch-win64.zip"));
        QCOMPARE(rel.shaUrl, QStringLiteral("https://dl/PoeTradeSearch-win64.zip.sha256"));
        QVERIFY(rel.setupUrl.isEmpty());
        QVERIFY(rel.setupShaUrl.isEmpty());
    }
};

QTEST_MAIN(TestUpdater)
#include "test_updater.moc"
