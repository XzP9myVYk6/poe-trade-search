// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Types.h"

#include <QRect>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

namespace pts {

struct GameDb;

// OCR 로 읽은 한 줄 (캡처 이미지 기준 픽셀 좌표)
struct OcrLine {
    QString text;
    QRectF box;
};

// OCR 엔진 한 번 돌린 결과 (Windows OCR / PaddleOCR 공통)
struct OcrOutput {
    bool ok = false;
    QString error;
    QString lang;  // 실제로 쓴 인식 언어 / 모델
    double ms = 0; // 인식만 걸린 시간
    QVector<OcrLine> lines;
};

// 복사(Ctrl+C)가 안 되는 화면 목록(PoE2 탐험 룬 조합 보상 등)의 한 줄을 일괄 교환(static) 아이템으로 맞춘 결과
struct RewardHit {
    QString id;    // static id ("runic-alloy") = poe.ninja id
    QString name;  // 맞춘 언어의 이름
    QString group; // static 그룹 ("Verisium") = poe.ninja type
    Lang lang = Lang::Ko;
    int qty = 1;
    double score = 0; // 이름 유사도 0~1
    bool partial = false; // 줄 안에 이름이 들어 있기만 함 ("베리시움 더미" -> 베리시움): 대략값
    QString raw;      // OCR 원문
    QRectF box;
};

// OCR 설정 하나로 돌린 결과 (비교 모드 표 한 줄)
struct OcrTrial {
    QString engine = QStringLiteral("windows"); // windows / paddle
    QString lang; // 요청한 언어 ("ko", "en" ..., Paddle 은 비움)
    int scale = 1;
    int preprocess = 0; // 0 원본 / 1 흑백 대비 / 2 흑백 반전
    bool ok = false;
    QString error;
    QString usedLang; // 엔진이 실제로 쓴 언어 태그
    double ms = 0;
    QVector<OcrLine> lines;
};

namespace reward {

// "1x 룬 합금", "lx Aldur's Saga", "룬 합금 x3", "무작위 화폐 5개" -> 수량 (없으면 1). rest = 수량을 뺀 이름 부분
int splitQuantity(const QString& line, QString* rest);
// 비교용 키: 소문자, 글자/숫자만
QString nameKey(const QString& s);
// 1 - 편집거리 / 긴 쪽 길이
double similarity(const QString& a, const QString& b);
// OCR 줄들을 static 아이템 이름(한국어/영어)에 맞춤. 못 맞춘 줄(글자 3개 이상)은 unmatched 로
QVector<RewardHit> match(const QVector<OcrLine>& lines, const GameDb& db, QStringList* unmatched = nullptr);

// 가격 표시: 1 신성 이상이면 "1.25 div", 아니면 엑잘 환산 "16 ex" (환율 모르면 신성 소수)
QString formatPrice(double divine, double exaltedPerDivine);

// 영역 저장 단위 변환. client = 캡처 이미지 안 게임 창 클라이언트 영역 (픽셀).
// 저장 값은 클라이언트 왼쪽 위 기준, 클라이언트 높이를 1 로 한 값
QRectF toClientUnits(const QRect& imageRect, const QRect& client);
QRect fromClientUnits(const QRectF& units, const QRect& client);

QString preprocessName(int preprocess);

} // namespace reward
} // namespace pts
