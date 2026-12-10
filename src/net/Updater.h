// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <functional>

class QJsonObject;
class QNetworkAccessManager;

namespace pts {

// GitHub Release 기반 자동 업데이트
//   1) api.github.com/repos/<repo>/releases/latest 로 최신 태그 확인
//   2) 설치판(설치 폴더에 unins000.exe): PoeTradeSearch-Setup-<태그>.exe + .sha256
//      포터블(zip)판: PoeTradeSearch-win64-<태그>.zip + .sha256  -> 해시 검증
//      (태그 없는 옛 이름은 v0.0.68 이하 호환용 대체)
//   3) PowerShell 스크립트를 띄우고 앱 종료 -> 스크립트가 앱 종료를 기다렸다가
//      설치판: Setup.exe /VERYSILENT (설치 프로그램이 끝나고 앱을 다시 켬)
//      포터블: 압축 풀어 실행 폴더에 덮어쓰고 다시 켬
// 실행 폴더 안의 data/ (설정/캐시) 는 배포 파일에 없으니 그대로 남음.
class Updater : public QObject {
    Q_OBJECT
public:
    struct Release {
        QString tag;     // "v0.2.1"
        QString version; // "0.2.1"
        QString page;    // 릴리즈 웹 페이지
        QString zipUrl;
        QString shaUrl;
        QString setupUrl;
        QString setupShaUrl;
    };

    enum class Mode { Off, Notify, Auto };

    struct Hooks {
        std::function<void(std::function<void(const Release* newer, const QString& error)>)> check;
        std::function<void(const Release& rel, std::function<void(const QString& zipPath, const QString& error)>)> download;
        std::function<bool(QString* why)> canSelfInstall;
        std::function<bool(const QString& zipPath, QString* error, const QString& dataDir)> install;
        std::function<bool()> isSafeToApply;
        QString dataDir;
        int applyDeferMs = 2000;
    };

    // 설치 프로그램으로 깔린 것인지 (설치 폴더에 Inno Setup 제거 프로그램이 있음)
    static bool isInstalled();

    Updater(const QString& repo, const QString& workDir, QObject* parent = nullptr);
    Updater(const QString& repo, const QString& workDir, Hooks hooks, QObject* parent = nullptr);

    bool enabled() const { return !m_repo.isEmpty(); }
    static QString currentVersion();
    static bool isNewer(const QString& current, const QString& candidate);
    // 배포 빌드 + Windows + 실행 폴더 쓰기 가능할 때만 스스로 교체
    static bool canSelfInstall(QString* why = nullptr);
    static Mode parseMode(const QString& mode);
    // releases/latest 응답 -> Release (파일 + .sha256 짝이 다 있는 것만 채움)
    static Release parseRelease(const QJsonObject& release);

    // newer == nullptr 이면 최신
    void check(std::function<void(const Release* newer, const QString& error)> cb);
    void download(const Release& r, std::function<void(const QString& zipPath, const QString& error)> cb);
    // 성공하면 호출한 쪽이 바로 앱을 종료해야 함
    bool install(const QString& zipPath, QString* error, const QString& dataDir = QString());

    // 업데이트 수명주기 상태 기계
    void setMode(Mode mode) { m_mode = mode; }
    Mode mode() const { return m_mode; }
    void checkForUpdate(bool manual);
    void installUpdate();
    void triggerManual(); // 새 버전을 모르면 확인(있으면 바로 설치), 알면 설치
    void onNoticeClicked();
    void clearNoticeShown() { m_noticeShown = false; }

    bool hasUpdate() const { return !m_release.tag.isEmpty(); }
    const Release& latestRelease() const { return m_release; }
    QString downloadedPath() const { return m_downloadedZip; }
    bool applyPending() const { return m_applyPending; }
    bool applying() const { return m_applying; }
    bool noticeShown() const { return m_noticeShown; }

    QString buttonText() const;
    QString trayActionText() const;

    bool busy() const { return m_busy; }
    QString logPath() const;

signals:
    void stateChanged();
    void notification(const QString& message, bool warning, bool clickableNotice);
    void openPageRequested(const QUrl& url);
    void quitRequested();

private:
    QNetworkAccessManager* ensureNam();
    bool canSelfInstallNow(QString* why = nullptr) const;
    void checkOverNetwork(std::function<void(const Release* newer, const QString& error)> cb);
    void downloadOverNetwork(const Release& r, std::function<void(const QString& zipPath, const QString& error)> cb);
    bool installWithPowerShell(const QString& zipPath, QString* error, const QString& dataDir) const;
    void applyDownloadedUpdate();
    void emitNotification(const QString& message, bool warning, bool clickableNotice);

    QNetworkAccessManager* m_nam = nullptr;
    QString m_repo;
    QString m_dir;
    Hooks m_hooks;
    Mode m_mode = Mode::Notify;
    bool m_busy = false;
    bool m_installRequested = false; // 확인 중에 누른 설치
    Release m_release;
    QString m_downloadedZip;
    QTimer m_applyTimer;
    bool m_applyPending = false;
    bool m_applying = false;
    bool m_noticeShown = false;
};

} // namespace pts
