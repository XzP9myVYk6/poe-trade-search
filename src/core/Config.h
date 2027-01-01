// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Types.h"

#include <QPoint>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QRectF>
#include <optional>

namespace pts {

struct Shortcut {
    int keycode = 0;   // Windows VK 코드 (원본 Config.txt 와 같음)
    int modifiers = 0; // 1=Alt 2=Ctrl 4=Shift 8=Win (RegisterHotKey MOD_* 와 같음)
    QString value;     // "{Run}", "{Last}", "{Pause}", "{Restart}", "{Link}URL{Link}", "{Enter}/hideout{Enter}" ...
    QString game;      // "" = 공통 / "poe1" / "poe2"

    bool matchesGame(Game g) const { return game.isEmpty() || game == gameKey(g); }
};

// 원본 Config.txt 포맷 호환 + 확장 키
struct Config {
    // ---- 원본 키
    QString league = QStringLiteral("Standard"); // PoE1
    int serverType = 0;                          // 0 자동(아이템 언어) / 1 한국 / 2 영국
    int serverTimeout = 5;
    bool serverRedirect = false;
    int searchAutoDelay = 0;
    int searchListCount = 20;
    int searchPriceMinimum = 0;
    int searchBeforeDay = -1; // 등록일 제한(일). -1 = 자동: 즉시 구입만이면 언제든, 직접 거래 포함이면 3일
    bool autoCheckUnique = true;
    bool autoCheckTotalres = true;
    bool autoSelectPseudo = true;
    QString autoSelectCorrupt;
    QString autoSelectByType;
    bool checkUpdates = true;
    bool useCtrlWheel = false; // 1차 미지원, 값만 보존

    // ---- 추가 키
    QString leaguePoe2 = QStringLiteral("Standard");
    QString game = QStringLiteral("auto"); // auto / poe1 / poe2
    QString tradeStatus = QStringLiteral("securable"); // 기본: 즉시 구입만
    bool fallbackDirectTrade = true;                   // 즉시 구입 0건이면 직접 거래 포함으로 1회 자동 재조회
    // 가격 화폐 필터 (거래소 "즉시 구입 가격" 옵션). "" = 등가물(모든 화폐)
    // 기본은 거래에 주로 쓰는 화폐만 -> 색채/쥬얼러 같은 잡화폐로 올린 매물 거름
    QString priceCurrency = QStringLiteral("chaos_divine");             // PoE1
    QString priceCurrencyPoe2 = QStringLiteral("exalted_chaos_divine"); // PoE2
    int dataMaxAgeDays = 0; // 0 = 매 실행 시 304 조건부 확인 (30분 쿨다운), 1+ = N일마다 확인
    bool autoPriceCheck = true;  // 창 뜰 때 바로 시세 조회 (원본: search_auto_delay > 0)
    bool autoPriceRefresh = true; // 조건을 바꾸면 시세 재조회
    bool exchangeSearch = true; // 화폐거래소 체결 기준가와 웹 일괄 교환 매물
    QString popupPosition = QStringLiteral("center"); // 창 위치: center(화면 가운데) / cursor(커서 근처) / last(마지막 위치)
    int popupFontScale = 100;                         // 팝업 글자 크기 비율 (80~150%)
    int popupOpacity = 100;                           // 팝업 불투명도 (50~100%)
    std::optional<QPoint> popupPos;                   // 사용자가 끌어다 놓은 팝업 위치 (재시작 후에도 기억)
    bool closeOnOutsideClick = true; // 팝업 바깥(게임 화면)을 누르면 닫음
    bool clipboardWatch = true;      // 게임에서 Ctrl+C 로 복사해도 창 띄움 ({Run} 단축키와 별개)
    QString appUpdate = QStringLiteral("notify"); // 앱 업데이트: notify(알림만) / auto(자동 설치) / off
    int searchStatRange = 0;     // 옵션 최소값을 값의 N% 낮춰서 채움 (0 = 일치)
    bool collapseListings = true; // 시세 조회 시 계정별 묶기
    bool runAsAdmin = false;      // 시작할 때 관리자 권한으로 다시 실행 (Windows, 매번 UAC 확인)
    // 복사 안 되는 보상 목록 글자 인식 ({OCR} 단축키, PoE2 탐험 룬 조합 보상)
    // auto(Windows 먼저, 못 맞춘 게 있으면 PaddleOCR 로 한 번 더) / windows(Windows 내장만) / paddle(PaddleOCR 만).
    // PaddleOCR 모델은 처음 필요할 때 받음 (약 18MB)
    QString ocrEngine = QStringLiteral("auto");
    QString ocrLang = QStringLiteral("auto"); // auto(한국어, 못 맞추면 영어) / ko / en
    int ocrScale = 2;                         // 인식 전에 확대 (1~3배)
    int ocrPreprocess = 0;                    // 0 원본 / 1 흑백 대비 / 2 흑백 반전
    bool ocrDebugSave = false;                // 디버깅용 마지막 캡처(data/ocr/last.png) 및 OCR 원문 로그 저장
    // 마지막으로 지정한 영역. 게임 창(클라이언트) 왼쪽 위 기준, 창 높이를 1 로 한 단위
    // (창 모드로 위치가 바뀌어도 따라가고, 왼쪽 패널이라 크기는 높이에 맞춰 변함)
    std::optional<QRectF> ocrRegion;

    QVector<Shortcut> shortcuts;

    static constexpr int kConfigVersion = 15;
    int configVersion = kConfigVersion;
    bool migrated = false; // load 때 마이그레이션 했으면 true -> 저장 필요

    bool load(const QString& path, QString* error = nullptr);
    void migrate(); // 예전 설정 고치기 (load 에서 자동 호출)
    bool save(const QString& path, QString* error = nullptr) const;
    static Config defaults();

    QString leagueFor(Game g) const { return g == Game::Poe1 ? league : leaguePoe2; }
    void setLeague(Game g, const QString& l) { (g == Game::Poe1 ? league : leaguePoe2) = l; }
    QString priceCurrencyFor(Game g) const { return g == Game::Poe1 ? priceCurrency : priceCurrencyPoe2; }
    QStringList byTypeList() const;
    // 현재 설정된 아이템 검색 단축키 안내 문구 (트레이 시작 알림 / 데이터 대기 알림용)
    QString runShortcutHint() const;
};

} // namespace pts
