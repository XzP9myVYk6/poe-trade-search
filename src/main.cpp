// SPDX-License-Identifier: GPL-3.0-or-later
//
// Poe Trade Search (C++/Qt 포팅)
// 원본: PoeTradeSearch by phiDelPark (https://github.com/phiDelPark/PoeTradeSearch), GPL-3.0
#include "app/Application.h"
#include "core/Config.h"
#include "platform/Platform.h"

#include <QApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QLockFile>
#include <QMessageBox>
#include <QStandardPaths>
#include <QTextStream>
#include <QPalette>
#include <QStyleHints>
#include <QMutex>
#include <QTimer>
#include <QWidget>
#include <memory>

namespace {

QFile* g_log = nullptr;

void logHandler(QtMsgType type, const QMessageLogContext&, const QString& msg)
{
    // Qt 네트워크 스레드에서도 불림 -> 파일 쓰기는 한 번에 하나만
    static QMutex mutex;
    const QMutexLocker locker(&mutex);
    static const char* names[] = {"DEBUG", "WARN", "CRIT", "FATAL", "INFO"};
    const char* n = type <= QtInfoMsg ? names[type] : "?";
    const QString line = QStringLiteral("%1 [%2] %3\n")
                             .arg(QDateTime::currentDateTime().toString(Qt::ISODate), QLatin1String(n), msg);
    if (g_log && g_log->isOpen()) {
        g_log->write(line.toUtf8());
        g_log->flush();
    }
    fprintf(stderr, "%s", line.toLocal8Bit().constData());
    if (type == QtFatalMsg)
        abort();
}

QString pickDataDir()
{
    const QStringList args = QCoreApplication::arguments();
    const qsizetype restartDir = args.indexOf(QStringLiteral("--restart-data-dir"));
    if (args.contains(QStringLiteral("--wait-shutdown")) && restartDir >= 0 && restartDir + 1 < args.size()) {
        const QString dir = args.at(restartDir + 1);
        if (QDir::isAbsolutePath(dir))
            return dir;
    }
    const QString env = qEnvironmentVariable("PTS_DATA_DIR");
    if (!env.isEmpty())
        return env;
    // 원본처럼 실행 파일 옆 폴더 (포터블). 못 쓰면 AppData
    const QString portable = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("data"));
    if (QDir().mkpath(portable)) {
        QFile probe(QDir(portable).filePath(QStringLiteral(".write_test")));
        if (probe.open(QIODevice::WriteOnly)) {
            probe.close();
            probe.remove();
            return portable;
        }
    }
    const QString app = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(app);
    return app;
}

// 설정에서 "항상 관리자 권한으로 실행"을 켰으면 UAC 거쳐 승격된 새 프로세스를 띄움.
// 띄웠으면 true (이 프로세스는 잠금 풀고 바로 종료). UAC 취소·실패면 false -> 일반 권한으로 계속
bool relaunchElevatedIfConfigured(const QString& dataDir)
{
    if (pts::platform::isAdministrator())
        return false;
    const QString cfgPath = QDir(dataDir).filePath(QStringLiteral("Config.txt"));
    if (!QFileInfo::exists(cfgPath))
        return false;
    pts::Config cfg;
    if (!cfg.load(cfgPath) || !cfg.runAsAdmin)
        return false;
    // --wait-shutdown: 승격 프로세스가 뜰 때 이 프로세스가 아직 잠금을 쥐고 있을 수 있음
    const QString args = QStringLiteral("--wait-shutdown --restart-data-dir \"%1\"").arg(QDir(dataDir).absolutePath());
    QString error;
    if (pts::platform::startElevated(QCoreApplication::applicationFilePath(), args, &error))
        return true;
    if (!error.isEmpty())
        qWarning() << "elevated relaunch failed, Windows error" << error;
    return false;
}

// 게임 글씨 색(파랑/노랑/주황 옵션 등)이 읽히도록 항상 어두운 테마.
// Qt 6.8+ 는 OS 테마와 관계없이 다크 색 구성을 요청하고, 안 되는 플랫폼이면 Fusion 다크 팔레트
void applyDarkTheme(QApplication& app)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Dark);
    if (QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark)
        return;
#endif
    app.setStyle(QStringLiteral("Fusion"));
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

} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("PoeTradeSearch"));
    QApplication::setApplicationVersion(QStringLiteral(PTS_VERSION));
    QApplication::setQuitOnLastWindowClosed(false);
    Q_INIT_RESOURCE(resources);
    applyDarkTheme(app);
    {
        // 앱 전체 글꼴: 맑은 고딕 (Windows 기본 Segoe UI 는 한글이 없어 영문/한글 글꼴이 섞여 보임)
        // 없으면 나눔고딕 -> Noto Sans KR. 크기는 시스템 기본 그대로
        QFont f = QApplication::font();
        f.setFamilies({QStringLiteral("Malgun Gothic"), QStringLiteral("맑은 고딕"), QStringLiteral("NanumGothic"),
                       QStringLiteral("나눔고딕"), QStringLiteral("Noto Sans KR"), QStringLiteral("Noto Sans CJK KR")});
        QApplication::setFont(f);
    }

    const QString dataDir = pickDataDir();
    QDir().mkpath(dataDir); // PTS_DATA_DIR / 재실행 폴더가 아직 없으면 잠금 파일을 못 만들어 "이미 실행 중"으로 오인함

    // 중복 실행 방지. --wait-shutdown 이면 이전 프로세스 종료를 10초까지 기다림
    const bool waitShutdown = QCoreApplication::arguments().contains(QStringLiteral("--wait-shutdown"));
    QLockFile lock(QDir(dataDir).filePath(QStringLiteral("PoeTradeSearch.lock")));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(waitShutdown ? 10000 : 200)) {
        QMessageBox::information(nullptr, QStringLiteral("중복 실행"),
                                 waitShutdown ? QStringLiteral("이전 프로그램이 아직 종료되지 않았습니다.")
                                              : QStringLiteral("프로그램이 이미 실행 중입니다. 트레이 아이콘을 확인해 주세요."));
        return 1;
    }
    // 잠금을 잡은 뒤에 승격: 이미 실행 중이면 UAC 창 없이 위에서 끝남.
    // 승격 프로세스는 --wait-shutdown 으로 이 프로세스가 잠금을 놓을 때까지 기다림
    if (relaunchElevatedIfConfigured(dataDir)) {
        lock.unlock();
        return 0;
    }

    // 재실행 시 이전 인스턴스가 종료된 뒤 로그 열기
    g_log = new QFile(QDir(dataDir).filePath(QStringLiteral("PoeTradeSearch.log")));
    g_log->open(QIODevice::WriteOnly | QIODevice::Truncate);
    qInstallMessageHandler(logHandler);

    pts::platform::createInstanceMutex();

    pts::Application a(dataDir);
    QString err;
    if (!a.start(&err)) {
        QMessageBox::critical(nullptr, QStringLiteral("시작 실패"), err);
        return 2;
    }
    // 개발용: PTS_DEV_ITEM=<아이템 텍스트 파일> [PTS_DEV_SHOT=<png>] 로 팝업 확인
    // PTS_DEV_ITEM 에 ';' 로 여러 파일 주면 PTS_DEV_STEP(ms) 간격으로 차례로 띄움
    const QStringList devItems = qEnvironmentVariable("PTS_DEV_ITEM").split(QLatin1Char(';'), Qt::SkipEmptyParts);
    if (!devItems.isEmpty()) {
        const int step = qEnvironmentVariableIsSet("PTS_DEV_STEP") ? qEnvironmentVariableIntValue("PTS_DEV_STEP") : 300;
        int at = 300;
        for (const QString& path : devItems) {
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly))
                continue;
            const QString text = QString::fromUtf8(f.readAll());
            QTimer::singleShot(at, &a, [&a, text]() { a.devShowItem(text); });
            at += step;
        }
        {
            const QString shot = qEnvironmentVariable("PTS_DEV_SHOT");
            if (!shot.isEmpty()) {
                const int delay = qEnvironmentVariableIsSet("PTS_DEV_SHOT_DELAY") ? qEnvironmentVariableIntValue("PTS_DEV_SHOT_DELAY") : 1500;
                QTimer::singleShot(at + delay, &a, [&a, shot]() {
                    if (QWidget* w = a.popupWidget()) {
                        w->grab().save(shot);
                    }
                    QCoreApplication::quit();
                });
            }
        }
    }
    const int rc = app.exec();
    qInstallMessageHandler(nullptr);
    g_log->close();
    return rc;
}
