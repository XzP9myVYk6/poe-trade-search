// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/RewardOcr.h"

#include <QDialog>
#include <QFrame>
#include <QTimer>
#include <optional>

class QLabel;
class QTableWidget;
class QVBoxLayout;

namespace pts {

// 보상 목록 OCR 결과: 영역 옆에 뜨는 작은 시세 창. 포커스를 안 뺏고, 바깥을 누르면 닫힘
class RewardPopup : public QFrame {
    Q_OBJECT
public:
    struct Row {
        RewardHit hit;
        std::optional<double> unitDivine; // 없으면 시세 없음. 고유 종류 줄이면 그 종류 최고 시세
        QString bestName;                 // 고유 종류 줄: 최고 시세 고유 이름
    };
    struct View {
        QVector<Row> rows;
        QStringList unmatched;
        double exaltedPerDivine = 0;
        bool loading = false;     // 시세 받는 중
        bool priceFailed = false; // 유효한 시세 캐시 없이 조회 실패
        bool busy = false;        // OCR 인식 또는 모델 다운로드 진행 중
        QString title;
        QString status; // OCR 언어/시간 등
        QString notice;           // 못 읽은 이유나 할 일 (결과 위에 강조)
        bool offerPaddle = false; // notice 옆에 "PaddleOCR 같이 쓰기" 버튼
    };

    explicit RewardPopup(QWidget* parent = nullptr);
    // anchor = 스캔 영역 (전역 논리 좌표). 그 옆에 띄움
    void showView(const View& view, const QRect& anchor);
    void updateView(const View& view); // 위치 그대로 내용만

signals:
    void searchRequested(const pts::RewardHit& hit);
    void reselectRequested();
    void compareRequested();
    void usePaddleRequested();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuild(const View& view);
    void place(const QRect& anchor);
    void checkOutsideClick();

    QVBoxLayout* m_body = nullptr;
    QWidget* m_content = nullptr;
    QVector<RewardHit> m_hits; // 행 순서
    QRect m_anchor;
    QTimer m_clickTimer;
    bool m_mouseWasDown = false;
};

// 같은 캡처를 OCR 설정 조합마다 돌린 결과 비교 (언어 x 배율 x 전처리)
class OcrCompareDialog : public QDialog {
    Q_OBJECT
public:
    struct Entry {
        OcrTrial trial;
        QVector<RewardHit> hits;
        QStringList unmatched;
    };
    explicit OcrCompareDialog(QWidget* parent = nullptr);
    void setRunning(const QString& message);
    void setEntries(const QVector<Entry>& entries);

signals:
    void applyRequested(const QString& engine, const QString& lang, int scale, int preprocess);

private:
    QLabel* m_status = nullptr;
    QTableWidget* m_table = nullptr;
    QVector<Entry> m_entries;
};

} // namespace pts
