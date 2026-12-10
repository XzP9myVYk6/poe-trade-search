// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/Updater.h"

#include "core/JsonUtil.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QVersionNumber>
#include <utility>

namespace pts {

namespace {

const QString kZipName = QStringLiteral("PoeTradeSearch-win64.zip");
const QString kSetupName = QStringLiteral("PoeTradeSearch-Setup.exe");

QNetworkRequest request(const QUrl& url, int timeoutMs)
{
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("PoeTradeSearchQt/%1").arg(QStringLiteral(PTS_VERSION)));
    req.setRawHeader("Accept", "application/vnd.github+json, application/octet-stream;q=0.9, */*;q=0.8");
    req.setTransferTimeout(timeoutMs);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    return req;
}

// 압축을 풀어 실행 폴더에 덮어쓰고 재실행. 실패해도 기존 버전으로 다시 켬
const char* kScript = R"PS1(param([int]$ProcId, [string]$Zip, [string]$Dest, [string]$Exe, [string]$Log, [string]$DataDir)
function Log($m) { Add-Content -LiteralPath $Log -Value ("{0} {1}" -f (Get-Date -Format s), $m) }
function Relaunch([string]$Flag) {
    $a = @($Flag, '--wait-shutdown')
    if ($DataDir) { $a += @('--restart-data-dir', ('"{0}"' -f $DataDir)) }
    Start-Process -FilePath $Exe -ArgumentList $a
}
$tmp = $null
try {
    Log "waiting for process $ProcId"
    try { Wait-Process -Id $ProcId -Timeout 30 -ErrorAction Stop } catch {}
    Start-Sleep -Milliseconds 500
    $tmp = Join-Path ([System.IO.Path]::GetTempPath()) ("pts_update_" + [guid]::NewGuid().ToString("N"))
    Expand-Archive -LiteralPath $Zip -DestinationPath $tmp -Force
    $src = $tmp
    $items = @(Get-ChildItem -LiteralPath $tmp)
    if ($items.Count -eq 1 -and $items[0].PSIsContainer) { $src = $items[0].FullName }
    Get-ChildItem -LiteralPath $src -Force | ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination $Dest -Recurse -Force }
    Remove-Item -LiteralPath $tmp -Recurse -Force
    Remove-Item -LiteralPath $Zip -Force
    Log "updated"
    Relaunch '--updated'
} catch {
    Log ("failed: " + $_)
    if ($tmp) { Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue }
    Relaunch '--update-failed'
}
)PS1";

// 설치판: 새 설치 프로그램을 조용히 실행. 성공하면 설치 프로그램이 앱을 다시 켬 (installer.iss [Run])
const char* kSetupScript = R"PS1(param([int]$ProcId, [string]$Setup, [string]$Exe, [string]$Log, [string]$DataDir)
function Log($m) { Add-Content -LiteralPath $Log -Value ("{0} {1}" -f (Get-Date -Format s), $m) }
function RelaunchFailed() {
    $a = @('--update-failed', '--wait-shutdown')
    if ($DataDir) { $a += @('--restart-data-dir', ('"{0}"' -f $DataDir)) }
    Start-Process -FilePath $Exe -ArgumentList $a
}
try {
    Log "waiting for process $ProcId"
    try { Wait-Process -Id $ProcId -Timeout 30 -ErrorAction Stop } catch {}
    Start-Sleep -Milliseconds 500
    $sArgs = @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART','/SP-')
    if ($DataDir) { $sArgs += ('/PTSDATADIR="{0}"' -f $DataDir) }
    $p = Start-Process -FilePath $Setup -ArgumentList $sArgs -Wait -PassThru
    Log ("setup exit " + $p.ExitCode)
    Remove-Item -LiteralPath $Setup -Force -ErrorAction SilentlyContinue
    if ($p.ExitCode -ne 0) { RelaunchFailed }
} catch {
    Log ("failed: " + $_)
    RelaunchFailed
}
)PS1";

} // namespace

bool Updater::isInstalled()
{
    return QFileInfo::exists(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("unins000.exe")));
}

Updater::Updater(const QString& repo, const QString& workDir, QObject* parent)
    : Updater(repo, workDir, Hooks{}, parent)
{
}

Updater::Updater(const QString& repo, const QString& workDir, Hooks hooks, QObject* parent)
    : QObject(parent), m_repo(repo), m_dir(workDir), m_hooks(std::move(hooks))
{
    m_applyTimer.setSingleShot(true);
    connect(&m_applyTimer, &QTimer::timeout, this, [this]() {
        m_applyPending = false;
        applyDownloadedUpdate();
    });
}

QNetworkAccessManager* Updater::ensureNam()
{
    if (!m_nam)
        m_nam = new QNetworkAccessManager(this);
    return m_nam;
}

QString Updater::currentVersion()
{
    return QStringLiteral(PTS_VERSION);
}

bool Updater::isNewer(const QString& current, const QString& candidate)
{
    auto strip = [](QString v) {
        if (v.startsWith(QLatin1Char('v')) || v.startsWith(QLatin1Char('V')))
            v.remove(0, 1);
        return QVersionNumber::fromString(v); // "0.2.0-ci.5" -> 0.2.0
    };
    const QVersionNumber a = strip(current);
    const QVersionNumber b = strip(candidate);
    if (b.isNull())
        return false;
    return QVersionNumber::compare(b, a) > 0;
}

bool Updater::canSelfInstall(QString* why)
{
#if defined(Q_OS_WIN) && defined(PTS_RELEASE_BUILD)
    if (isInstalled())
        return true; // 설치 프로그램이 알아서 덮어씀 (모든 사용자 설치면 UAC 창 뜸)
    const QString dir = QCoreApplication::applicationDirPath();
    QFile probe(QDir(dir).filePath(QStringLiteral(".update_write_test")));
    if (!probe.open(QIODevice::WriteOnly)) {
        if (why)
            *why = QStringLiteral("실행 폴더에 쓸 수 없습니다 (Program Files 등)");
        return false;
    }
    probe.close();
    probe.remove();
    return true;
#else
    if (why)
        *why = QStringLiteral("직접 빌드한 개발 버전은 자동 설치를 지원하지 않습니다");
    return false;
#endif
}

Updater::Mode Updater::parseMode(const QString& mode)
{
    if (mode == QStringLiteral("off"))
        return Mode::Off;
    if (mode == QStringLiteral("auto"))
        return Mode::Auto;
    return Mode::Notify;
}

bool Updater::canSelfInstallNow(QString* why) const
{
    if (m_hooks.canSelfInstall)
        return m_hooks.canSelfInstall(why);
    return canSelfInstall(why);
}

QString Updater::logPath() const
{
    return QDir(m_dir).filePath(QStringLiteral("update.log"));
}

QString Updater::buttonText() const
{
    if (!hasUpdate())
        return QStringLiteral("지금 확인");
    return canSelfInstallNow() ? QStringLiteral("%1 설치").arg(m_release.tag)
                               : QStringLiteral("%1 릴리즈 페이지 열기").arg(m_release.tag);
}

QString Updater::trayActionText() const
{
    if (!hasUpdate())
        return QStringLiteral("업데이트 확인 (현재 %1)").arg(currentVersion());
    return canSelfInstallNow() ? QStringLiteral("업데이트 설치 (%1 → %2)").arg(currentVersion(), m_release.tag)
                               : QStringLiteral("새 버전 %1 릴리즈 페이지 열기").arg(m_release.tag);
}

void Updater::check(std::function<void(const Release*, const QString&)> cb)
{
    if (!enabled()) {
        cb(nullptr, QStringLiteral("업데이트 저장소가 설정되지 않았습니다"));
        return;
    }
    if (m_busy) {
        cb(nullptr, QStringLiteral("이미 업데이트 작업이 진행 중입니다"));
        return;
    }
    m_busy = true;
    auto finish = [this, cb = std::move(cb)](const Release* rel, const QString& error) {
        m_busy = false;
        cb(rel, error);
        // 확인 중에 누른 설치는 확인이 끝나면 이어서 처리 (cb 가 이미 받기 시작했으면 그쪽이 설치함)
        if (std::exchange(m_installRequested, false) && !m_busy)
            installUpdate();
    };
    if (m_hooks.check) {
        m_hooks.check(std::move(finish));
        return;
    }
    checkOverNetwork(std::move(finish));
}

Updater::Release Updater::parseRelease(const QJsonObject& o)
{
    Release rel;
    rel.tag = o.value(QStringLiteral("tag_name")).toString();
    rel.version = rel.tag.startsWith(QLatin1Char('v')) ? rel.tag.mid(1) : rel.tag;
    rel.page = o.value(QStringLiteral("html_url")).toString();

    // 릴리즈 파일 이름엔 태그가 붙음 (PoeTradeSearch-Setup-v0.0.69.exe).
    // v0.0.68 이하 업데이터용으로 같이 올리는 고정 이름 파일은 태그 붙은 게 없을 때만 씀
    const QString zipVersioned = QStringLiteral("PoeTradeSearch-win64-%1.zip").arg(rel.tag);
    const QString setupVersioned = QStringLiteral("PoeTradeSearch-Setup-%1.exe").arg(rel.tag);
    const QString sha = QStringLiteral(".sha256");
    QHash<QString, QString> urls;
    for (const auto& av : o.value(QStringLiteral("assets")).toArray()) {
        const QJsonObject a = av.toObject();
        urls.insert(a.value(QStringLiteral("name")).toString(), a.value(QStringLiteral("browser_download_url")).toString());
    }
    const auto pick = [&urls, &sha](const QString& preferred, const QString& legacy, QString* file, QString* hash) {
        for (const QString& name : {preferred, legacy}) {
            if (urls.contains(name) && urls.contains(name + sha)) {
                *file = urls.value(name);
                *hash = urls.value(name + sha);
                return;
            }
        }
    };
    pick(zipVersioned, kZipName, &rel.zipUrl, &rel.shaUrl);
    pick(setupVersioned, kSetupName, &rel.setupUrl, &rel.setupShaUrl);
    return rel;
}

void Updater::checkOverNetwork(std::function<void(const Release*, const QString&)> cb)
{
    const QUrl url(QStringLiteral("https://api.github.com/repos/%1/releases/latest").arg(m_repo));
    QNetworkReply* r = ensureNam()->get(request(url, 15000));
    connect(r, &QNetworkReply::finished, this, [r, cb = std::move(cb)]() {
        r->deleteLater();
        const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 404) {
            cb(nullptr, QString()); // 릴리즈 아직 없음
            return;
        }
        if (r->error() != QNetworkReply::NoError) {
            cb(nullptr, r->errorString());
            return;
        }
        const QJsonObject o = QJsonDocument::fromJson(r->readAll()).object();
        Release rel = parseRelease(o);
        if (o.value(QStringLiteral("draft")).toBool() || o.value(QStringLiteral("prerelease")).toBool() ||
            !isNewer(currentVersion(), rel.tag)) {
            cb(nullptr, QString());
            return;
        }
        cb(&rel, QString());
    });
}

void Updater::download(const Release& rel, std::function<void(const QString&, const QString&)> cb)
{
    if (m_busy) {
        cb(QString(), QStringLiteral("이미 받는 중입니다"));
        return;
    }
    m_busy = true;
    auto finish = [this, cb = std::move(cb)](const QString& zipPath, const QString& error) {
        m_busy = false;
        m_installRequested = false; // 받기가 끝나면 cb 쪽이 설치함
        cb(zipPath, error);
    };
    if (m_hooks.download) {
        m_hooks.download(rel, std::move(finish));
        return;
    }
    downloadOverNetwork(rel, std::move(finish));
}

void Updater::downloadOverNetwork(const Release& rel, std::function<void(const QString&, const QString&)> cb)
{
    // 설치판은 설치 프로그램, 포터블은 zip
    const bool setup = isInstalled() && !rel.setupUrl.isEmpty() && !rel.setupShaUrl.isEmpty();
    const QString fileName = setup ? kSetupName : kZipName;
    const QString fileUrl = setup ? rel.setupUrl : rel.zipUrl;
    const QString shaUrl = setup ? rel.setupShaUrl : rel.shaUrl;
    if (fileUrl.isEmpty() || shaUrl.isEmpty()) {
        cb(QString(), QStringLiteral("릴리즈에 %1 / .sha256 파일이 없습니다").arg(fileName));
        return;
    }
    QDir().mkpath(m_dir);
    const QString zipPath = QDir(m_dir).filePath(fileName);

    QNetworkReply* shaReply = ensureNam()->get(request(QUrl(shaUrl), 30000));
    connect(shaReply, &QNetworkReply::finished, this, [this, shaReply, fileUrl, zipPath, cb = std::move(cb)]() {
        shaReply->deleteLater();
        const QByteArray expected = shaReply->readAll().trimmed().split(' ').value(0).toLower();
        if (shaReply->error() != QNetworkReply::NoError || expected.size() != 64) {
            cb(QString(), QStringLiteral("체크섬 파일을 받지 못했습니다: %1").arg(shaReply->errorString()));
            return;
        }
        QNetworkReply* zr = ensureNam()->get(request(QUrl(fileUrl), 300000));
        connect(zr, &QNetworkReply::finished, this, [zr, expected, zipPath, cb]() {
            zr->deleteLater();
            const QByteArray data = zr->readAll();
            if (zr->error() != QNetworkReply::NoError || data.isEmpty()) {
                cb(QString(), QStringLiteral("업데이트 파일을 받지 못했습니다: %1").arg(zr->errorString()));
                return;
            }
            const QByteArray got = QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
            if (got != expected) {
                cb(QString(), QStringLiteral("체크섬이 일치하지 않습니다 (다운로드 중 손상되었거나 파일이 변경되었습니다)"));
                return;
            }
            QString err;
            if (!json::writeRaw(zipPath, data, &err)) {
                cb(QString(), err);
                return;
            }
            cb(zipPath, QString());
        });
    });
}

bool Updater::install(const QString& zipPath, QString* error, const QString& dataDir)
{
    if (m_hooks.install)
        return m_hooks.install(zipPath, error, dataDir);
    return installWithPowerShell(zipPath, error, dataDir);
}

bool Updater::installWithPowerShell(const QString& zipPath, QString* error, const QString& dataDir) const
{
    QString why;
    if (!canSelfInstall(&why)) {
        if (error)
            *error = why;
        return false;
    }
    const bool setup = zipPath.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive);
    const QString script = QDir(m_dir).filePath(setup ? QStringLiteral("run-setup.ps1") : QStringLiteral("apply-update.ps1"));
    QString err;
    if (!json::writeRaw(script, QByteArray(setup ? kSetupScript : kScript), &err)) {
        if (error)
            *error = err;
        return false;
    }
    QStringList args = {QStringLiteral("-NoProfile"),
                        QStringLiteral("-ExecutionPolicy"),
                        QStringLiteral("Bypass"),
                        QStringLiteral("-WindowStyle"),
                        QStringLiteral("Hidden"),
                        QStringLiteral("-File"),
                        QDir::toNativeSeparators(script),
                        QStringLiteral("-ProcId"),
                        QString::number(QCoreApplication::applicationPid())};
    if (setup) {
        args << QStringLiteral("-Setup") << QDir::toNativeSeparators(zipPath);
    } else {
        args << QStringLiteral("-Zip") << QDir::toNativeSeparators(zipPath) << QStringLiteral("-Dest")
             << QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
    }
    args << QStringLiteral("-Exe") << QDir::toNativeSeparators(QCoreApplication::applicationFilePath())
         << QStringLiteral("-Log") << QDir::toNativeSeparators(logPath());
    if (!dataDir.isEmpty())
        args << QStringLiteral("-DataDir") << QDir::toNativeSeparators(dataDir);
    if (!QProcess::startDetached(QStringLiteral("powershell.exe"), args)) {
        if (error)
            *error = QStringLiteral("PowerShell을 실행하지 못했습니다");
        return false;
    }
    return true;
}

void Updater::emitNotification(const QString& message, bool warning, bool clickableNotice)
{
    m_noticeShown = clickableNotice;
    emit notification(message, warning, clickableNotice);
}

void Updater::triggerManual()
{
    if (!hasUpdate())
        checkForUpdate(true);
    else
        installUpdate();
}

void Updater::onNoticeClicked()
{
    if (m_noticeShown && hasUpdate())
        installUpdate();
}

void Updater::checkForUpdate(bool manual)
{
    if (m_applying)
        return;
    if (!manual && m_mode == Mode::Off)
        return;
    if (!enabled() || m_busy) {
        if (manual && !m_busy)
            emit stateChanged();
        return;
    }
    check([this, manual](const Release* rel, const QString& error) {
        if (!error.isEmpty()) {
            qWarning() << "update check failed" << error;
            if (manual)
                emitNotification(QStringLiteral("업데이트를 확인하지 못했습니다: %1").arg(error), true, false);
            emit stateChanged();
            return;
        }
        if (!rel) {
            if (manual)
                emitNotification(QStringLiteral("최신 버전입니다 (%1).").arg(currentVersion()), false, false);
            emit stateChanged();
            return;
        }
        const bool firstSeen = m_release.tag != rel->tag;
        if (firstSeen) {
            m_downloadedZip.clear(); // 받아 둔 건 이전 버전 -> 새 버전으로 다시 받음
            m_applyTimer.stop();
            m_applyPending = false;
        }
        m_release = *rel;
        QString why;
        const bool canInstall = canSelfInstallNow(&why);
        if (canInstall && (manual || m_mode == Mode::Auto)) {
            if (manual)
                emitNotification(QStringLiteral("새 버전(%1)을 받아서 설치합니다.").arg(rel->tag), false, false);
            installUpdate();
            emit stateChanged();
            return;
        }
        if (manual) {
            emitNotification(QStringLiteral("새 버전(%1)이 있습니다 (%2). 릴리즈 페이지를 엽니다.").arg(rel->tag, why), false, false);
            installUpdate();
            return;
        }
        if (firstSeen) {
            emitNotification(
                canInstall
                    ? QStringLiteral("새 버전(%1)이 있습니다. 이 알림을 누르거나 트레이 메뉴 / 설정 > 프로그램 업데이트에서 설치하세요.")
                          .arg(rel->tag)
                    : QStringLiteral("새 버전(%1)이 있습니다 (%2). 이 알림을 누르면 릴리즈 페이지를 엽니다.").arg(rel->tag, why),
                false, true);
        }
        emit stateChanged();
    });
}

void Updater::installUpdate()
{
    if (m_applying)
        return;
    if (!hasUpdate()) {
        emit stateChanged();
        return;
    }
    QString why;
    if (!canSelfInstallNow(&why)) {
        emit openPageRequested(QUrl(m_release.page));
        emit stateChanged();
        return;
    }
    if (!m_downloadedZip.isEmpty()) {
        applyDownloadedUpdate();
        emit stateChanged();
        return;
    }
    if (m_busy) { // 이미 받는 중이면 끝나고 알아서 설치함, 확인 중이면 확인이 끝난 뒤 설치
        m_installRequested = true;
        return;
    }
    const Release rel = m_release;
    download(rel, [this, tag = rel.tag](const QString& zip, const QString& error) {
        if (!error.isEmpty()) {
            emitNotification(QStringLiteral("업데이트를 받지 못했습니다: %1").arg(error), true, false);
            emit stateChanged();
            return;
        }
        if (m_release.tag != tag) {
            emit stateChanged();
            return;
        }
        m_downloadedZip = zip;
        emit stateChanged();
        applyDownloadedUpdate();
    });
}

void Updater::applyDownloadedUpdate()
{
    // 팝업이나 설정 같은 모달 대화상자가 열려 있으면 닫힐 때까지 기다렸다가 교체
    // 기다리는 타이머는 하나만 (설치를 여러 번 눌러도 설치 프로그램이 두 번 뜨지 않게)
    if (m_applying || m_downloadedZip.isEmpty())
        return;
    const bool safe = !m_hooks.isSafeToApply || m_hooks.isSafeToApply();
    if (!safe) {
        if (!m_applyPending) {
            m_applyPending = true;
            const int delayMs = m_hooks.applyDeferMs >= 0 ? m_hooks.applyDeferMs : 2000;
            m_applyTimer.start(delayMs);
        }
        return;
    }
    // 받고 나면 알림 없이 바로 설치 후 재실행 (실패할 때만 알림)
    QString err;
    if (!install(m_downloadedZip, &err, m_hooks.dataDir)) {
        emitNotification(QStringLiteral("업데이트를 설치하지 못했습니다: %1").arg(err), true, false);
        emit stateChanged();
        return;
    }
    m_applying = true;
    emit stateChanged();
    emit quitRequested();
}

} // namespace pts
