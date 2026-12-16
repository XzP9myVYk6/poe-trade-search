// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/RewardOcr.h"

#include <QString>
#include <memory>
#include <mutex>

class QImage;

namespace pts {

// PaddleOCR PP-OCRv5 (줄 찾기 det + 한국어 인식 rec) 를 ONNX Runtime 으로 돌림.
// 런타임 라이브러리(onnxruntime.dll / libonnxruntime.so)는 처음 쓸 때 직접 불러옴 -> 없으면 이 엔진만 못 씀.
// 모델 폴더: det.onnx, rec.onnx (PaddlePaddle/PP-OCRv5_mobile_det_onnx, korean_PP-OCRv5_mobile_rec_onnx),
// rec_dict.txt 는 선택 (없으면 앱 리소스 사전)
class PaddleOcr {
public:
    struct Timing {
        double detMs = 0;
        double recMs = 0;
    };

    PaddleOcr();
    ~PaddleOcr();
    PaddleOcr(const PaddleOcr&) = delete;
    PaddleOcr& operator=(const PaddleOcr&) = delete;

    // 여러 스레드에서 불러도 됨 (처음 한 번만 불러옴)
    bool load(const QString& runtimeLibrary, const QString& modelDir, QString* error);
    bool isLoaded() const;
    // 블로킹. 작업 스레드에서 부를 것
    OcrOutput recognize(const QImage& image, Timing* timing = nullptr);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
    mutable std::mutex m_mutex;
};

} // namespace pts
