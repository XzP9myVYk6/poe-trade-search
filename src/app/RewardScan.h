// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/RewardOcr.h"
#include "net/NinjaPrices.h"

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QSet>
#include <atomic>
#include <functional>
#include <memory>

class QThread;

namespace pts {

struct Config;
struct GameDb;

class OcrCompareDialog;
class PaddleModels;
class PaddleOcr;
class RegionHighlight;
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
        std::function<void(const QString& itemText)> search; // 클립보드 형식 아이템 텍스트로 거래소 검색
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
        QImage image;  // 게임 창이 있는 화면 전체 (물리 픽셀)
        QRect client;  // 이미지 안 게임 창 클라이언트 영역 (모르면 이미지 전체)
        QPoint origin; // 화면 왼쪽 위 (전역 논리 좌표)
        double ratio = 1; // 이미지 픽셀 / 논리 픽셀
    };

    bool grab(Shot* shot);
    void select(const Shot& shot);
    void scan(const Shot& shot, const QRect& imageRect);
    // 엔진 설정(auto/windows/paddle)에 따라 읽음. auto 는 Windows 먼저, 못 맞춘 게 있으면 Paddle 로 한 번 더
    void recognize();
    void runWindows(int attempt);
    bool runPaddle(bool fallback); // 모델을 받거나 인식을 시작하면 true
    bool paddleModelsReady() const;
    void onRecognized(const OcrTrial& trial, int attempt);
    void finishResult(const OcrTrial& trial, const QVector<RewardHit>& hits, const QStringList& unmatched);
    void present(const OcrTrial& trial, const QVector<RewardHit>& hits, const QStringList& unmatched); // 시세 받고 결과 창
    void showResult();
    std::optional<NinjaPrices::UniqueLine> bestUnique(const RewardHit& hit) const; // 고유 종류 줄의 최고 시세
    QString uniqueDisplayName(const NinjaPrices::UniqueLine& u, Lang lang) const;
    void showNotice(const QString& notice); // 인식 결과 없이 이유만 결과 창에 (새 스캔 결과는 비움)
    void addNotice(const QString& notice);  // 이번 스캔 결과 창에 같이 보일 안내
    void resetScan();                       // 새로 읽기 전에 이번 스캔 상태 비움
    void usePaddle();                       // 결과 창 버튼: 엔진을 자동(Windows -> Paddle)으로 바꾸고 다시 인식
    QString resolveLang(const QString& want) const; // 설치된 언어 태그, 없으면 빈 문자열
    QString league() const;

    Deps m_d;
    RewardPopup* m_popup = nullptr;
    QPointer<RegionSelector> m_selector;
    RegionHighlight* m_highlight = nullptr; // 스캔 영역 테두리 (잠깐)
    QPointer<OcrCompareDialog> m_compare;
    bool m_busy = false;

    QImage m_crop;   // 마지막 스캔 영역 이미지
    QRect m_anchor;  // 그 영역의 전역 논리 좌표 (결과 창 위치)
    QString m_engine; // 이번 스캔을 시작할 때 선택한 엔진 모드
    OcrTrial m_trial;
    QVector<RewardHit> m_hits;
    QStringList m_unmatched;
    std::shared_ptr<PaddleOcr> m_paddle; // 작업 스레드도 같이 잡고 있음 (처음 쓸 때 불러옴)
    PaddleModels* m_paddleModels = nullptr;
    QString m_notice;          // 이번 스캔 안내 (한국어 OCR 없음, 인식 실패 ...)
    QString m_progress;        // Paddle 모델 받는 중 안내
    bool m_offerPaddle = false; // 안내 옆에 "PaddleOCR 같이 쓰기"
    bool m_koMissing = false;   // 이번 스캔: 한국어 OCR 이 없어 영어로 읽음
    bool m_winRetry = false;    // 언어 자동: 한국어 Windows OCR 결과를 두고 영어 Windows OCR 로 재시도 중
    bool m_fallback = false;    // 자동: Windows 결과를 두고 Paddle 모델을 받거나 다시 읽는 중
    bool m_popupShown = false;  // 이번 스캔에서 결과 창을 한 번 띄웠음 (닫으면 백그라운드 완료 시 다시 띄우지 않음)
    quint64 m_cropId = 0;       // 새 스캔마다 증가
    quint64 m_compareCropId = 0; // 비교 창이 보여 주는 캡처 번호
    qint64 m_shownProgressMb = -1;
    QSet<QThread*> m_workers;
    std::shared_ptr<std::atomic<bool>> m_cancelCompare;
};

} // namespace pts
