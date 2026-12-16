// SPDX-License-Identifier: GPL-3.0-or-later
#include "ocr/PaddleOcr.h"

#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#undef ORT_API_MANUAL_INIT

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QLibrary>
#include <QTextStream>

#include <algorithm>
#include <array>
#include <cmath>
#include <thread>
#include <vector>

namespace pts {
namespace {

// PP-OCRv5 det/rec 전처리 값 (inference.yml)
constexpr float kDetMean[3] = {0.485f, 0.456f, 0.406f};
constexpr float kDetStd[3] = {0.229f, 0.224f, 0.225f};
constexpr float kDetThresh = 0.3f;    // 확률맵 이진화
constexpr float kDetBoxThresh = 0.6f; // 상자 평균 확률
constexpr float kUnclipRatio = 1.5f;
constexpr int kDetMaxSide = 1600; // 캡처 영역이 아주 크면 줄임 (작은 영역은 그대로)
constexpr int kRecHeight = 48;
constexpr int kRecMinWidth = 320;
constexpr int kRecMaxWidth = 3200;

std::basic_string<ORTCHAR_T> ortPath(const QString& path)
{
#ifdef _WIN32
    return QDir::toNativeSeparators(path).toStdWString();
#else
    return QFile::encodeName(path).toStdString();
#endif
}

struct Box {
    int x0, y0, x1, y1; // 원본 이미지 픽셀, 포함
    float score;
};

} // namespace

struct PaddleOcr::Impl {
    QLibrary runtime;
    std::unique_ptr<Ort::Env> env;
    std::unique_ptr<Ort::Session> det;
    std::unique_ptr<Ort::Session> rec;
    std::string detIn, detOut, recIn, recOut;
    QStringList dict; // rec 출력 1..N (0 = blank), N+1 = 공백

    std::vector<Box> detect(const QImage& rgb, double* ms);
    QString recognizeLine(const QImage& rgb, const Box& b, float* conf);
};

PaddleOcr::PaddleOcr() = default;
PaddleOcr::~PaddleOcr() = default;

bool PaddleOcr::isLoaded() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return d && d->rec;
}

bool PaddleOcr::load(const QString& runtimeLibrary, const QString& modelDir, QString* error)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (d && d->rec)
        return true;
    auto fail = [&](const QString& msg) {
        if (error)
            *error = msg;
        d.reset();
        return false;
    };
    const QDir dir(modelDir);
    for (const char* f : {"det.onnx", "rec.onnx"}) {
        if (!dir.exists(QLatin1String(f)))
            return fail(QStringLiteral("PaddleOCR 모델 파일이 없습니다: %1").arg(dir.filePath(QLatin1String(f))));
    }
    // 사전: 모델 폴더에 있으면 그것, 없으면 앱 리소스 (korean_PP-OCRv5_mobile_rec 의 inference.yml character_dict)
    const QString dictPath = dir.exists(QStringLiteral("rec_dict.txt")) ? dir.filePath(QStringLiteral("rec_dict.txt"))
                                                                        : QStringLiteral(":/data/paddle_rec_dict.txt");
    auto impl = std::make_unique<Impl>();
    impl->runtime.setFileName(runtimeLibrary);
    if (!impl->runtime.load())
        return fail(QStringLiteral("ONNX Runtime 을 불러오지 못했습니다: %1").arg(impl->runtime.errorString()));
    using GetApiBase = const OrtApiBase* (*)();
    const auto getBase = reinterpret_cast<GetApiBase>(impl->runtime.resolve("OrtGetApiBase"));
    const OrtApi* api = getBase ? getBase()->GetApi(ORT_API_VERSION) : nullptr;
    if (!api)
        return fail(QStringLiteral("ONNX Runtime 버전이 맞지 않습니다 (API %1 필요).").arg(ORT_API_VERSION));
    Ort::InitApi(api);

    QFile df(dictPath);
    if (!df.open(QIODevice::ReadOnly | QIODevice::Text))
        return fail(QStringLiteral("PaddleOCR 사전을 읽지 못했습니다: %1").arg(dictPath));
    QTextStream ts(&df);
    ts.setEncoding(QStringConverter::Utf8);
    while (!ts.atEnd()) {
        QString line = ts.readLine();
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
        impl->dict << line;
    }

    try {
        impl->env = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_ERROR, "pts-ocr");
        Ort::SessionOptions so;
        so.SetIntraOpNumThreads(static_cast<int>(std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u)));
        so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        impl->det = std::make_unique<Ort::Session>(*impl->env, ortPath(dir.filePath(QStringLiteral("det.onnx"))).c_str(), so);
        impl->rec = std::make_unique<Ort::Session>(*impl->env, ortPath(dir.filePath(QStringLiteral("rec.onnx"))).c_str(), so);
        Ort::AllocatorWithDefaultOptions alloc;
        impl->detIn = impl->det->GetInputNameAllocated(0, alloc).get();
        impl->detOut = impl->det->GetOutputNameAllocated(0, alloc).get();
        impl->recIn = impl->rec->GetInputNameAllocated(0, alloc).get();
        impl->recOut = impl->rec->GetOutputNameAllocated(0, alloc).get();
        const auto shape = impl->rec->GetOutputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
        if (shape.size() != 3 || (shape[2] > 0 && shape[2] != impl->dict.size() + 2))
            return fail(QStringLiteral("rec 모델 출력(%1)과 사전 크기(%2)가 맞지 않습니다.")
                            .arg(shape.size() == 3 ? shape[2] : -1)
                            .arg(impl->dict.size()));
    } catch (const Ort::Exception& e) {
        return fail(QStringLiteral("PaddleOCR 모델을 불러오지 못했습니다: %1").arg(QString::fromUtf8(e.what())));
    }
    d = std::move(impl);
    return true;
}

std::vector<Box> PaddleOcr::Impl::detect(const QImage& rgb, double* ms)
{
    QElapsedTimer t;
    t.start();
    // 크기: 긴 변 최대 kDetMaxSide, 짧은 변 최소 64, 둘 다 32 배수
    const int w0 = rgb.width(), h0 = rgb.height();
    double scale = 1.0;
    if (std::max(w0, h0) > kDetMaxSide)
        scale = static_cast<double>(kDetMaxSide) / std::max(w0, h0);
    if (std::min(w0, h0) * scale < 64)
        scale = 64.0 / std::min(w0, h0);
    const int w = std::max(32, static_cast<int>(std::round(w0 * scale / 32.0)) * 32);
    const int h = std::max(32, static_cast<int>(std::round(h0 * scale / 32.0)) * 32);
    const QImage img = rgb.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

    std::vector<float> input(static_cast<size_t>(3) * w * h);
    const size_t plane = static_cast<size_t>(w) * h;
    for (int y = 0; y < h; ++y) {
        const uchar* p = img.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            // 모델은 BGR 순서로 학습됨. 평균/표준편차는 채널 순서대로
            const float bgr[3] = {p[x * 3 + 2] / 255.f, p[x * 3 + 1] / 255.f, p[x * 3] / 255.f};
            for (int c = 0; c < 3; ++c)
                input[c * plane + static_cast<size_t>(y) * w + x] = (bgr[c] - kDetMean[c]) / kDetStd[c];
        }
    }
    const std::array<int64_t, 4> shape{1, 3, h, w};
    const Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    Ort::Value in = Ort::Value::CreateTensor<float>(mem, input.data(), input.size(), shape.data(), shape.size());
    const char* inNames[] = {detIn.c_str()};
    const char* outNames[] = {detOut.c_str()};
    auto out = det->Run(Ort::RunOptions{nullptr}, inNames, &in, 1, outNames, 1);
    const float* prob = out[0].GetTensorData<float>();
    const auto oshape = out[0].GetTensorTypeAndShapeInfo().GetShape();
    const int ph = static_cast<int>(oshape[oshape.size() - 2]);
    const int pw = static_cast<int>(oshape[oshape.size() - 1]);

    // 이진화 -> 8방향 덩어리 -> 축 정렬 상자 (게임 UI 글자는 가로 줄이라 회전 상자 대신)
    std::vector<int> label(static_cast<size_t>(pw) * ph, 0);
    std::vector<Box> boxes;
    std::vector<int> stack;
    int next = 0;
    for (int y = 0; y < ph; ++y) {
        for (int x = 0; x < pw; ++x) {
            const size_t i = static_cast<size_t>(y) * pw + x;
            if (label[i] || prob[i] <= kDetThresh)
                continue;
            ++next;
            int x0 = x, x1 = x, y0 = y, y1 = y;
            stack.assign(1, static_cast<int>(i));
            label[i] = next;
            while (!stack.empty()) {
                const int k = stack.back();
                stack.pop_back();
                const int cx = k % pw, cy = k / pw;
                x0 = std::min(x0, cx);
                x1 = std::max(x1, cx);
                y0 = std::min(y0, cy);
                y1 = std::max(y1, cy);
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = cx + dx, ny = cy + dy;
                        if (nx < 0 || ny < 0 || nx >= pw || ny >= ph)
                            continue;
                        const size_t j = static_cast<size_t>(ny) * pw + nx;
                        if (!label[j] && prob[j] > kDetThresh) {
                            label[j] = next;
                            stack.push_back(static_cast<int>(j));
                        }
                    }
                }
            }
            const int bw = x1 - x0 + 1, bh = y1 - y0 + 1;
            if (std::min(bw, bh) < 3)
                continue;
            double sum = 0;
            for (int yy = y0; yy <= y1; ++yy)
                for (int xx = x0; xx <= x1; ++xx)
                    sum += prob[static_cast<size_t>(yy) * pw + xx];
            const float score = static_cast<float>(sum / (static_cast<double>(bw) * bh));
            if (score < kDetBoxThresh)
                continue;
            // DB unclip: 넓이 * 비율 / 둘레 만큼 바깥으로
            const float dist = static_cast<float>(bw) * bh * kUnclipRatio / (2.f * (bw + bh));
            const double sx = static_cast<double>(w0) / pw, sy = static_cast<double>(h0) / ph;
            Box b;
            b.x0 = std::clamp(static_cast<int>(std::floor((x0 - dist) * sx)), 0, w0 - 1);
            b.y0 = std::clamp(static_cast<int>(std::floor((y0 - dist) * sy)), 0, h0 - 1);
            b.x1 = std::clamp(static_cast<int>(std::ceil((x1 + 1 + dist) * sx)) - 1, 0, w0 - 1);
            b.y1 = std::clamp(static_cast<int>(std::ceil((y1 + 1 + dist) * sy)) - 1, 0, h0 - 1);
            b.score = score;
            boxes.push_back(b);
        }
    }
    // 위에서 아래, 같은 줄(세로 겹침)이면 왼쪽부터 (strict weak ordering 보장)
    QVector<QRectF> rects;
    rects.reserve(static_cast<int>(boxes.size()));
    for (const Box& b : boxes)
        rects.push_back(QRectF(b.x0, b.y0, b.x1 - b.x0 + 1, b.y1 - b.y0 + 1));
    const QVector<int> order = reward::readingOrder(rects);
    std::vector<Box> sorted;
    sorted.reserve(boxes.size());
    for (int idx : order)
        sorted.push_back(boxes[static_cast<size_t>(idx)]);
    boxes = std::move(sorted);
    if (ms)
        *ms = t.nsecsElapsed() / 1e6;
    return boxes;
}

QString PaddleOcr::Impl::recognizeLine(const QImage& rgb, const Box& b, float* conf)
{
    const QImage crop = rgb.copy(b.x0, b.y0, b.x1 - b.x0 + 1, b.y1 - b.y0 + 1);
    const double ratio = static_cast<double>(crop.width()) / std::max(1, crop.height());
    const int rw = std::clamp(static_cast<int>(std::ceil(kRecHeight * ratio)), 1, kRecMaxWidth);
    const int W = std::max(kRecMinWidth, rw); // 오른쪽은 0 으로 채움
    const QImage img = crop.scaled(rw, kRecHeight, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    std::vector<float> input(static_cast<size_t>(3) * kRecHeight * W, 0.f);
    const size_t plane = static_cast<size_t>(kRecHeight) * W;
    for (int y = 0; y < kRecHeight; ++y) {
        const uchar* p = img.constScanLine(y);
        for (int x = 0; x < rw; ++x) {
            const float bgr[3] = {p[x * 3 + 2] / 255.f, p[x * 3 + 1] / 255.f, p[x * 3] / 255.f};
            for (int c = 0; c < 3; ++c)
                input[c * plane + static_cast<size_t>(y) * W + x] = (bgr[c] - 0.5f) / 0.5f;
        }
    }
    const std::array<int64_t, 4> shape{1, 3, kRecHeight, W};
    const Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    Ort::Value in = Ort::Value::CreateTensor<float>(mem, input.data(), input.size(), shape.data(), shape.size());
    const char* inNames[] = {recIn.c_str()};
    const char* outNames[] = {recOut.c_str()};
    auto out = rec->Run(Ort::RunOptions{nullptr}, inNames, &in, 1, outNames, 1);
    const float* p = out[0].GetTensorData<float>();
    const auto oshape = out[0].GetTensorTypeAndShapeInfo().GetShape(); // [1, T, C]
    const int T = static_cast<int>(oshape[1]);
    const int C = static_cast<int>(oshape[2]);

    // CTC 탐욕 디코딩: 칸마다 최대값, 연속 중복과 blank(0) 제거
    QString text;
    double confSum = 0;
    int kept = 0;
    int prev = -1;
    for (int t = 0; t < T; ++t) {
        const float* row = p + static_cast<size_t>(t) * C;
        const int best = static_cast<int>(std::max_element(row, row + C) - row);
        if (best != 0 && best != prev) {
            if (best - 1 < dict.size())
                text += dict[best - 1];
            else
                text += QLatin1Char(' ');
            confSum += row[best];
            ++kept;
        }
        prev = best;
    }
    if (conf)
        *conf = kept ? static_cast<float>(confSum / kept) : 0.f;
    return text.trimmed();
}

OcrOutput PaddleOcr::recognize(const QImage& image, Timing* timing)
{
    OcrOutput out;
    Impl* impl = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        impl = d.get();
    }
    if (!impl || !impl->rec) {
        out.error = QStringLiteral("PaddleOCR 이 준비되지 않았습니다.");
        return out;
    }
    const QImage rgb = image.convertToFormat(QImage::Format_RGB888);
    if (rgb.isNull()) {
        out.error = QStringLiteral("empty image");
        return out;
    }
    QElapsedTimer t;
    t.start();
    try {
        double detMs = 0;
        const std::vector<Box> boxes = impl->detect(rgb, &detMs);
        QElapsedTimer rt;
        rt.start();
        for (const Box& b : boxes) {
            float conf = 0;
            const QString text = impl->recognizeLine(rgb, b, &conf);
            if (!text.isEmpty())
                out.lines.push_back({text, QRectF(b.x0, b.y0, b.x1 - b.x0 + 1, b.y1 - b.y0 + 1)});
        }
        if (timing) {
            timing->detMs = detMs;
            timing->recMs = rt.nsecsElapsed() / 1e6;
        }
        out.ok = true;
        out.lang = QStringLiteral("paddle-ko");
    } catch (const Ort::Exception& e) {
        out.error = QString::fromUtf8(e.what());
    }
    out.ms = t.nsecsElapsed() / 1e6;
    return out;
}

} // namespace pts
