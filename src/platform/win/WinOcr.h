// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Windows.Media.Ocr (C++/WinRT) 래퍼. WinRT 헤더와 Qt 헤더를 한 파일에 섞지 않으려고 표준 타입만 씀
// (WinOcr.cpp 는 C++20 별도 대상으로 빌드)

#include <string>
#include <vector>

namespace pts::winocr {

struct Line {
    std::wstring text;
    float x = 0, y = 0, w = 0, h = 0; // 단어 상자를 합친 줄 상자 (이미지 픽셀)
};

struct Result {
    bool ok = false;
    std::wstring error;
    std::wstring lang; // 실제로 쓴 인식 언어 태그
    double ms = 0;     // 인식(RecognizeAsync)만 걸린 시간
    std::vector<Line> lines;
};

// bgra: 위에서 아래, 줄 여백 없이 width*4 바이트씩. lang 비우면 사용자 프로필 언어.
// 블로킹: 결과를 기다림 (STA/UI 스레드에서 부르지 말 것. 작업 스레드는 프로세스 MTA 에 암시적으로 들어감)
Result recognize(const unsigned char* bgra, int width, int height, const std::wstring& lang);

// 설치된 OCR 언어 태그 ("ko", "en-US" ...)
std::vector<std::wstring> languages();
// 엔진이 받는 이미지 최대 변 길이 (모르면 0)
unsigned maxImageDimension();

} // namespace pts::winocr
