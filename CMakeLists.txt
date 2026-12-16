cmake_minimum_required(VERSION 3.21)

project(PoeTradeSearch VERSION 0.0.80 LANGUAGES CXX)

# 앱 버전 = project() 버전. CI 는 태그 버전을 PTS_VERSION_OVERRIDE 로 넘김
# (캐시 변수를 버전 자체로 쓰면 project 버전을 올려도 기존 빌드 폴더에선 옛 값이 남음)
set(PTS_VERSION_OVERRIDE "" CACHE STRING "앱 버전 덮어쓰기 (비우면 project 버전)")
if(PTS_VERSION_OVERRIDE)
    set(PTS_VERSION "${PTS_VERSION_OVERRIDE}")
else()
    set(PTS_VERSION "${PROJECT_VERSION}")
endif()
message(STATUS "PoeTradeSearch version: ${PTS_VERSION}")
option(PTS_RELEASE_BUILD "배포 빌드: 자동 업데이트로 스스로 교체 가능" OFF)
set(PTS_UPDATE_REPO "XzP9myVYk6/poe-trade-search" CACHE STRING "업데이트 확인할 GitHub 저장소 owner/repo (비우면 끔)")
set(PTS_HOMEPAGE_REPO "XzP9myVYk6/poe-trade-search" CACHE STRING "설정 창 GitHub 링크 저장소 owner/repo")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

option(PTS_BUILD_TESTS "Build unit tests" ON)
option(PTS_BUILD_APP "Build the GUI application" ON)

find_package(Qt6 6.2 REQUIRED COMPONENTS Core Gui Widgets Network)

# ---- core (UI/플랫폼 없는 로직: 파서, 쿼리, 네트워크)
add_library(pts_core STATIC
    src/core/Types.h
    src/core/TextUtil.h src/core/TextUtil.cpp
    src/core/ErrorText.h src/core/ErrorText.cpp
    src/core/JsonUtil.h src/core/JsonUtil.cpp
    src/core/Keywords.h src/core/Keywords.cpp
    src/core/TradeDb.h src/core/TradeDb.cpp
    src/core/CheckedStore.h src/core/CheckedStore.cpp
    src/core/ItemParser.h src/core/ItemParser.cpp
    src/core/QueryBuilder.h src/core/QueryBuilder.cpp
    src/core/Config.h src/core/Config.cpp
    src/core/PriceSummary.h src/core/PriceSummary.cpp
    src/core/SearchDefaults.h src/core/SearchDefaults.cpp
    src/core/MatcherDb.h src/core/MatcherDb.cpp
    src/core/UniqueArt.h src/core/UniqueArt.cpp
    src/core/ItemNames.h src/core/ItemNames.cpp
    src/core/PriceEstimate.h src/core/PriceEstimate.cpp
    src/core/RewardOcr.h src/core/RewardOcr.cpp
    src/net/Endpoints.h src/net/Endpoints.cpp
    src/net/RateLimiter.h src/net/RateLimiter.cpp
    src/net/TradePort.h
    src/net/TradeClient.h src/net/TradeClient.cpp
    src/net/PriceSession.h src/net/PriceSession.cpp
    src/net/CurrencyExchange.h src/net/CurrencyExchange.cpp
    src/net/NinjaPrices.h src/net/NinjaPrices.cpp
    src/net/DataManager.h src/net/DataManager.cpp
    src/net/IconCache.h src/net/IconCache.cpp
    src/net/Updater.h src/net/Updater.cpp
    resources/resources.qrc
)
target_include_directories(pts_core PUBLIC src)
target_link_libraries(pts_core PUBLIC Qt6::Core Qt6::Network)
target_compile_definitions(pts_core PUBLIC
    PTS_VERSION="${PTS_VERSION}"
    PTS_UPDATE_REPO="${PTS_UPDATE_REPO}"
    PTS_HOMEPAGE_REPO="${PTS_HOMEPAGE_REPO}"
    QT_NO_CAST_FROM_ASCII
)
if(PTS_RELEASE_BUILD)
    target_compile_definitions(pts_core PUBLIC PTS_RELEASE_BUILD=1)
endif()
if(MSVC)
    target_compile_options(pts_core PUBLIC /W4 /utf-8 /permissive-)
else()
    target_compile_options(pts_core PUBLIC -Wall -Wextra)
endif()

# ---- Windows 글자 인식 (Windows.Media.Ocr, {OCR} 단축키). C++/WinRT 헤더가 C++20 코루틴을 요구해서 이 파일만 C++20 으로
# 따로 빌드. C++/WinRT 헤더는 Windows SDK(MSVC)에만 있어서 MSVC 빌드에서만 켬 (MinGW 빌드는 OCR 없이 동작)
set(PTS_WINOCR_LIB "")
if(WIN32 AND MSVC)
    add_library(pts_winocr STATIC src/platform/win/WinOcr.h src/platform/win/WinOcr.cpp)
    target_include_directories(pts_winocr PUBLIC src)
    set_target_properties(pts_winocr PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    target_compile_options(pts_winocr PRIVATE /W4 /utf-8 /permissive-)
    target_compile_definitions(pts_winocr PUBLIC PTS_WINOCR=1)
    target_link_libraries(pts_winocr PUBLIC windowsapp ole32)
    set(PTS_WINOCR_LIB pts_winocr)
endif()

# ---- OCR 공통 (이미지 손질) + 선택: PaddleOCR (ONNX Runtime). PTS_ONNXRUNTIME_DIR = 압축 푼 onnxruntime 배포본
# (include/onnxruntime_cxx_api.h). 런타임 라이브러리는 실행 중에 직접 불러오므로 링크하지 않음
set(PTS_ONNXRUNTIME_DIR "" CACHE PATH "onnxruntime 배포본 폴더 (PaddleOCR 엔진, 비우면 빼고 빌드)")
add_library(pts_ocr STATIC src/ocr/OcrPrep.h src/ocr/OcrPrep.cpp src/ocr/PaddleModels.h src/ocr/PaddleModels.cpp)
target_link_libraries(pts_ocr PUBLIC pts_core Qt6::Gui)
if(PTS_ONNXRUNTIME_DIR AND EXISTS "${PTS_ONNXRUNTIME_DIR}/include/onnxruntime_cxx_api.h")
    target_sources(pts_ocr PRIVATE src/ocr/PaddleOcr.h src/ocr/PaddleOcr.cpp)
    target_include_directories(pts_ocr PRIVATE "${PTS_ONNXRUNTIME_DIR}/include")
    target_compile_definitions(pts_ocr PUBLIC PTS_PADDLE=1)
    message(STATUS "PaddleOCR engine: ON (${PTS_ONNXRUNTIME_DIR})")
endif()

# ---- 앱
if(PTS_BUILD_APP)
set(PTS_APP_SOURCES
    src/main.cpp
    src/app/Application.h src/app/Application.cpp
    src/app/PopupPresence.h src/app/PopupPresence.cpp
    src/app/RewardScan.h src/app/RewardScan.cpp
    src/platform/Platform.h
    src/platform/HotkeyManager.h src/platform/HotkeyManager.cpp
    src/ui/MainPopup.h src/ui/MainPopup.cpp
    src/ui/RegionSelector.h src/ui/RegionSelector.cpp
    src/ui/RewardPopup.h src/ui/RewardPopup.cpp
    src/ui/FilterRow.h src/ui/FilterRow.cpp
    src/ui/ToggleLabel.h src/ui/ToggleLabel.cpp
    src/ui/SettingsDialog.h src/ui/SettingsDialog.cpp
    src/ui/HotkeyEdit.h src/ui/HotkeyEdit.cpp
    src/ui/LineIcons.h src/ui/LineIcons.cpp
)
if(WIN32)
    list(APPEND PTS_APP_SOURCES src/platform/win/WinPlatform.cpp resources/app.rc)
else()
    list(APPEND PTS_APP_SOURCES src/platform/stub/StubPlatform.cpp)
endif()

qt_add_executable(PoeTradeSearch WIN32 ${PTS_APP_SOURCES})
target_link_libraries(PoeTradeSearch PRIVATE pts_core pts_ocr Qt6::Widgets Qt6::Gui)
if(WIN32)
    target_link_libraries(PoeTradeSearch PRIVATE user32 advapi32 shell32 ${PTS_WINOCR_LIB})
endif()
endif()

# ---- 디버그 CLI
add_executable(pts_cli tools/pts_cli.cpp)
target_link_libraries(pts_cli PRIVATE pts_core)

# ---- 아이콘 생성기 (resources/app.svg -> app.ico/app.png, 결과물은 저장소에 커밋됨)
option(PTS_BUILD_TOOLS "Build maintenance tools (make_icon, readme_shots)" OFF)
if(PTS_BUILD_TOOLS)
    add_executable(make_icon tools/make_icon.cpp)
    target_link_libraries(make_icon PRIVATE Qt6::Gui)

    # OCR 엔진 비교 (보상 목록 {OCR}). 사용법은 tools/ocr_bench.cpp 머리말
    add_executable(ocr_bench tools/ocr_bench.cpp)
    target_link_libraries(ocr_bench PRIVATE pts_core pts_ocr Qt6::Gui ${PTS_WINOCR_LIB})

    # README 스크린샷 생성기 (오프스크린, 가짜 매물). 사용법은 tools/readme_shots.cpp 머리말
    add_executable(readme_shots
        tools/readme_shots.cpp
        src/ui/MainPopup.h src/ui/MainPopup.cpp
        src/ui/FilterRow.h src/ui/FilterRow.cpp
        src/ui/ToggleLabel.h src/ui/ToggleLabel.cpp
        src/ui/SettingsDialog.h src/ui/SettingsDialog.cpp
        src/ui/HotkeyEdit.h src/ui/HotkeyEdit.cpp
        src/ui/LineIcons.h src/ui/LineIcons.cpp
        $<$<BOOL:${WIN32}>:src/platform/win/WinPlatform.cpp>
        $<$<NOT:$<BOOL:${WIN32}>>:src/platform/stub/StubPlatform.cpp>
    )
    target_link_libraries(readme_shots PRIVATE pts_core Qt6::Widgets)
    if(WIN32)
        target_link_libraries(readme_shots PRIVATE user32 advapi32 shell32 ${PTS_WINOCR_LIB})
    endif()
endif()

# ---- 테스트
if(PTS_BUILD_TESTS)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    enable_testing()
    add_executable(test_core tests/test_core.cpp)
    target_link_libraries(test_core PRIVATE pts_core Qt6::Test)
    target_compile_definitions(test_core PRIVATE PTS_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    add_test(NAME test_core COMMAND test_core)

    add_executable(test_price_session tests/test_price_session.cpp)
    target_link_libraries(test_price_session PRIVATE pts_core Qt6::Test)
    add_test(NAME test_price_session COMMAND test_price_session)

    add_executable(test_updater tests/test_updater.cpp)
    target_link_libraries(test_updater PRIVATE pts_core Qt6::Test)
    add_test(NAME test_updater COMMAND test_updater)

    add_executable(test_badge_assets tests/test_badge_assets.cpp)
    target_link_libraries(test_badge_assets PRIVATE pts_core Qt6::Test)
    target_compile_definitions(test_badge_assets PRIVATE PTS_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    add_test(NAME test_badge_assets COMMAND test_badge_assets)

    if(PTS_BUILD_APP)
        add_executable(test_presence
            tests/test_presence.cpp
            src/app/PopupPresence.h src/app/PopupPresence.cpp
            src/platform/Platform.h
            src/platform/stub/StubPlatform.cpp
        )
        target_link_libraries(test_presence PRIVATE pts_core Qt6::Widgets Qt6::Test)
        add_test(NAME test_presence COMMAND test_presence)
        if(NOT WIN32)
            set_tests_properties(test_presence PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        endif()

        add_executable(test_ui
            tests/test_ui.cpp
            src/ui/MainPopup.h src/ui/MainPopup.cpp
            src/ui/RewardPopup.h src/ui/RewardPopup.cpp
            src/ui/FilterRow.h src/ui/FilterRow.cpp
            src/ui/ToggleLabel.h src/ui/ToggleLabel.cpp
            src/ui/SettingsDialog.h src/ui/SettingsDialog.cpp
            src/ui/HotkeyEdit.h src/ui/HotkeyEdit.cpp
            src/ui/LineIcons.h src/ui/LineIcons.cpp
            $<$<BOOL:${WIN32}>:src/platform/win/WinPlatform.cpp>
            $<$<NOT:$<BOOL:${WIN32}>>:src/platform/stub/StubPlatform.cpp>
        )
        target_link_libraries(test_ui PRIVATE pts_core pts_ocr Qt6::Widgets Qt6::Test)
        if(WIN32)
            target_link_libraries(test_ui PRIVATE user32 advapi32 shell32 ${PTS_WINOCR_LIB})
            add_test(NAME test_ui COMMAND test_ui -o -,txt -o test_ui.log,txt)
        else()
            add_test(NAME test_ui COMMAND test_ui)
            set_tests_properties(test_ui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen") # 화면 없는 환경
        endif()
    endif()
endif()
