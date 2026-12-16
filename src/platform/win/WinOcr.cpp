// SPDX-License-Identifier: GPL-3.0-or-later
#include "platform/win/WinOcr.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <chrono>

namespace pts::winocr {
namespace {

namespace Ocr = winrt::Windows::Media::Ocr;
namespace Imaging = winrt::Windows::Graphics::Imaging;
namespace Streams = winrt::Windows::Storage::Streams;
using winrt::Windows::Globalization::Language;

constexpr winrt::hresult kChangedMode{static_cast<int32_t>(0x80010106)}; // RPC_E_CHANGED_MODE

// 이 스레드를 MTA 로. 이미 다른 방식으로 초기화된 스레드면 그대로 쓰고 해제도 안 함
class Apartment {
public:
    Apartment()
    {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            m_owned = true;
        } catch (const winrt::hresult_error& e) {
            if (e.code() != kChangedMode)
                throw;
        }
    }
    ~Apartment()
    {
        if (m_owned)
            winrt::uninit_apartment();
    }
    Apartment(const Apartment&) = delete;
    Apartment& operator=(const Apartment&) = delete;

private:
    bool m_owned = false;
};

Ocr::OcrEngine createEngine(const std::wstring& lang)
{
    if (lang.empty())
        return Ocr::OcrEngine::TryCreateFromUserProfileLanguages();
    const Language language{winrt::hstring(lang)};
    if (!Ocr::OcrEngine::IsLanguageSupported(language))
        return nullptr;
    return Ocr::OcrEngine::TryCreateFromLanguage(language);
}

} // namespace

Result recognize(const unsigned char* bgra, int width, int height, const std::wstring& lang)
{
    Result out;
    if (!bgra || width <= 0 || height <= 0) {
        out.error = L"empty image";
        return out;
    }
    try {
        Apartment apartment;
        const Ocr::OcrEngine engine = createEngine(lang);
        if (!engine) {
            out.error = L"OCR language not installed: " + (lang.empty() ? std::wstring(L"user profile") : lang);
            return out;
        }
        const unsigned maxDim = Ocr::OcrEngine::MaxImageDimension();
        if (maxDim > 0 && (static_cast<unsigned>(width) > maxDim || static_cast<unsigned>(height) > maxDim)) {
            out.error = L"image too large for OCR (max " + std::to_wstring(maxDim) + L"px)";
            return out;
        }

        Streams::DataWriter writer;
        const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
        writer.WriteBytes(winrt::array_view<uint8_t const>(bgra, bgra + bytes));
        const Streams::IBuffer buffer = writer.DetachBuffer();
        const Imaging::SoftwareBitmap bitmap = Imaging::SoftwareBitmap::CreateCopyFromBuffer(
            buffer, Imaging::BitmapPixelFormat::Bgra8, width, height, Imaging::BitmapAlphaMode::Premultiplied);

        const auto started = std::chrono::steady_clock::now();
        const Ocr::OcrResult result = engine.RecognizeAsync(bitmap).get();
        out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        out.lang = engine.RecognizerLanguage().LanguageTag().c_str();

        for (const Ocr::OcrLine& line : result.Lines()) {
            Line l;
            l.text = line.Text().c_str();
            bool first = true;
            float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            for (const Ocr::OcrWord& word : line.Words()) {
                const auto r = word.BoundingRect();
                if (first) {
                    x1 = r.X;
                    y1 = r.Y;
                    x2 = r.X + r.Width;
                    y2 = r.Y + r.Height;
                    first = false;
                } else {
                    x1 = (std::min)(x1, r.X);
                    y1 = (std::min)(y1, r.Y);
                    x2 = (std::max)(x2, r.X + r.Width);
                    y2 = (std::max)(y2, r.Y + r.Height);
                }
            }
            l.x = x1;
            l.y = y1;
            l.w = x2 - x1;
            l.h = y2 - y1;
            out.lines.push_back(std::move(l));
        }
        out.ok = true;
    } catch (const winrt::hresult_error& e) {
        out.error = e.message().c_str();
    } catch (...) {
        out.error = L"OCR failed";
    }
    return out;
}

std::vector<std::wstring> languages()
{
    std::vector<std::wstring> out;
    try {
        Apartment apartment;
        for (const Language& l : Ocr::OcrEngine::AvailableRecognizerLanguages())
            out.emplace_back(l.LanguageTag().c_str());
    } catch (...) {
    }
    return out;
}

unsigned maxImageDimension()
{
    try {
        Apartment apartment;
        return Ocr::OcrEngine::MaxImageDimension();
    } catch (...) {
        return 0;
    }
}

} // namespace pts::winocr
