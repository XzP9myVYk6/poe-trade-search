// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/RewardOcr.h"

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <functional>
#include <memory>

namespace pts {

struct Config;
struct GameDb;
class NinjaPrices;
class OcrCompareDialog;
class PaddleModels;
class PaddleOcr;
class RegionSelector;
class RewardPopup;

// {OCR} 단축키: 화면 캡처 -> (처음엔 영역 드래그) -> 글자 인식 -> static 아이템 이름 맞춤 -> poe.ninja 시세 창.
// 복사(Ctrl+C)가 안 되는 PoE2 탐험 룬 조합 보상 목록용
class RewardScan : public QObject {
    Q_OBJECT
public:
    struct Deps {
        Config* cfg = nullptr;
        std::function<void()> saveConfig;
        std::function<const GameDb*()> db; // PoE2 데이터 (매번 가져옴: 갱신되면 바뀜)
        NinjaPrices* ninja = nullptr;
        QString dataDir; // 마지막 캡처 저장 (ocr/last.png)
        std::function<void(const RewardHit&)> search;
        std::function<void(const QString&)> notify;
    };

    RewardScan(Deps deps, QObject* parent = nullptr);
    ~RewardScan() override;

    void trigger(); // 저장한 영역이 있으면 바로 스캔, 없으면 영역 드래그
    void reselect();
    void compare(); // 마지막 캡처를 모든 OCR 조합으로

    // PaddleOCR 엔진: 이 빌드에 들어 있고 런타임(onnxruntime) 파일이 있으면 true. 아니면 why 에 이유
    static bool paddleAvailable(QString* why = nullptr);

private:
    struct Shot {
        QImage image;  // 커서가 있는 화면 전체 (물리 픽셀)
        QRect client;  // 이미지 안 게임 창 클라이언트 영역 (모르면 이미지 전체)
        QPoint origin; // 화면 왼쪽 위 (전역 논리 좌표)
        double ratio = 1; // 이미지 픽셀 / 논리 픽셀
    };

    bool grab(Shot* shot);
    void select(const Shot& shot);
    void scan(const Shot& shot, const QRect& imageRect);
    void recognize(int attempt);
    enum class PaddleState { Off, Ready, Downloading };
    // 설정이 paddle 이고 쓸 수 있으면 Ready. 모델이 없으면 내려받기 시작하고 Downloading (끝나면 다시 인식)
    PaddleState paddleState();
    void onRecognized(const OcrTrial& trial, int attempt);
    void showResult();
    void showNotice(const QString& notice); // 인식 결과 없이 이유만 결과 창에 (새 스캔 결과는 비움)
    void addNotice(const QString& notice);  // 이번 스캔 결과 창에 같이 보일 안내
    void usePaddle();                       // 결과 창 버튼: 엔진을 PaddleOCR 로 바꾸고 다시 인식
    QString resolveLang(const QString& want) const; // 설치된 언어 태그, 없으면 빈 문자열
    QString league() const;

    Deps m_d;
    RewardPopup* m_popup = nullptr;
    QPointer<RegionSelector> m_selector;
    QPointer<OcrCompareDialog> m_compare;
    bool m_busy = false;

    QImage m_crop;   // 마지막 스캔 영역 이미지
    QRect m_anchor;  // 그 영역의 전역 논리 좌표 (결과 창 위치)
    OcrTrial m_trial;
    QVector<RewardHit> m_hits;
    QStringList m_unmatched;
    std::shared_ptr<PaddleOcr> m_paddle; // 작업 스레드도 같이 잡고 있음 (처음 쓸 때 불러옴)
    PaddleModels* m_paddleModels = nullptr;
    QString m_notice;          // 이번 스캔 안내 (한국어 OCR 없음, 모델 받는 중 ...)
    bool m_offerPaddle = false; // 안내 옆에 "PaddleOCR 로 바꾸기"
    bool m_koMissing = false;   // 이번 스캔: 한국어 OCR 이 없어 영어로 읽음
    qint64 m_shownProgressMb = -1;
    bool m_paddleFailedOnce = false; // 방금 모델 받기 실패 -> 이번 인식은 Windows OCR 로
};

} // namespace pts
