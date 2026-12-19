# 개발 문서

원본 대비 바뀐 점과 뺀 기능은 [FEATURES.md](FEATURES.md)를 참고하세요.

## 원칙

이 프로그램의 목표는 **가볍고 빠른 것**입니다 (사용자 결정). 기능을 더할 때는 시작 시간, 팝업이 뜨는 속도, 메모리, 요청 수를 늘리지 않는지 먼저 봅니다. 자주 쓰지 않을 기능이나 화면을 복잡하게 만드는 요소는 넣지 않고, 이미 넣은 것도 쓸모가 적으면 뺍니다 (예: v0.0.37 최근 아이템 ◀/▶ 제거).

## 빌드 (Windows)

필요: Qt 6.5 이상 (MSVC 2022 64bit 또는 MinGW 64bit), CMake 3.21 이상, Ninja 권장

```bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64
cmake --build build
C:\Qt\6.8.3\msvc2022_64\bin\windeployqt.exe build\PoeTradeSearch.exe
```

데이터 폴더는 `PoeTradeSearch.exe` 옆의 `data\`입니다. 쓰기가 불가능한 위치라면 `%APPDATA%\PoeTradeSearch`를 사용하며, 환경 변수 `PTS_DATA_DIR`로 직접 지정할 수도 있습니다.

## 리눅스에서 개발 / 테스트

리눅스에서는 플랫폼 계층이 스텁이라 게임 감지와 단축키는 동작하지 않지만, 파서·쿼리·네트워크·UI는 그대로 동작합니다.

```sh
cmake -S . -B build -G Ninja && cmake --build build

# 거래소 데이터 받기 (data/cache/... 에 저장)
./build/pts_cli --data ./data --update --game poe1 tests/fixtures/poe1_en_rare_ring.txt

# 단위 테스트 (파서 테스트는 실데이터 필요, 없으면 SKIP)
PTS_TEST_DATA=./data ./build/test_core

# 아이템 텍스트 하나 파싱해서 쿼리 보기 / 실제 검색 / 시세
./build/pts_cli --data ./data --league Standard tests/fixtures/poe1_en_rare_sword.txt
./build/pts_cli --data ./data --league Standard --price 20 tests/fixtures/poe1_en_unique.txt

# 화면 없이 팝업 렌더링 확인
QT_QPA_PLATFORM=offscreen PTS_DATA_DIR=./data PTS_DEV_ITEM=tests/fixtures/poe1_ko_rare_ring.txt \
  PTS_DEV_SHOT=/tmp/popup.png ./build/PoeTradeSearch
```

## 구조

```
src/app       앱 연결(Application), 팝업 표시·포커스·Esc·바깥 클릭(PopupPresence)
src/core      파서(ItemParser), 거래소 DB/stat 인덱스(TradeDb), 검색 편집·스냅샷(SearchDefaults), 단일 쿼리 조립(QueryBuilder), 설정, 자동 체크
src/net       거래소 포트·레이트 리밋 큐(TradePort/TradeClient), 시세 조회 세션(PriceSession), 데이터 캐시(DataManager), 엔드포인트, 업데이터(Updater)
src/platform  Windows: 포그라운드 감지 / SendInput / RegisterHotKey / WS_EX_NOACTIVATE (그 외 OS 는 스텁)
src/ui        팝업, 옵션 행, 설정, 단축키 입력
resources     parser.json (한/영 키워드, 아이템 종류 매핑, pseudo 매핑 등), 아이콘
packaging     Inno Setup 설치 스크립트
tools         pts_cli (디버그용), make_icon, readme_shots (README 스크린샷, -DPTS_BUILD_TOOLS=ON)
```

`resources/parser.json`을 데이터 폴더에 복사해서 수정하면 그 파일이 우선 적용됩니다. 한국어 클라이언트 문구가 인식되지 않는 경우 이 파일만 수정하면 됩니다.

원본의 `Config.txt` / `Checked.txt`도 그대로 읽습니다. 예전 설정은 처음 실행할 때 자동으로 변환됩니다 (`{Wiki}`/poe.ninja 단축키 삭제, `/hideout`·`/exit`·`{Last}` 추가).

## 외부 데이터

- 거래소 데이터: GGG / 카카오 공식 trade API (`/api/trade(2)/data/*`), 자동 다운로드·캐시
- 옵션 매처: APT (PoE1) / Exiled Exchange 2 (PoE2)의 `stats.ndjson` (MIT). 저장소에는 포함하지 않고 데이터를 갱신할 때 받아서 `data/cache/<game>/<lang>/matchers.ndjson`에 저장합니다. 받지 못해도 기본 매칭은 동작합니다.
- 고유 그림: 같은 저장소의 `en/items.ndjson`을 `data/cache/<game>/en/unique-art.ndjson`으로 받아 영문 고유 이름+베이스 → poecdn 그림 주소, 베이스 칸 수만 읽습니다 (`UniqueArtDb`). 미감정 고유 후보 그리드에만 쓰고, 후보 목록 자체는 거래소 `items.json` 기준입니다 (APT 목록에는 빠진 고유가 있음). 받지 못하면 후보를 이름만으로 보여 줍니다.
- 환율: 거래소 일괄 교환 시세로 직접 계산합니다 (30분 캐시, poe.ninja는 사용하지 않습니다).
- 아이콘: `web.poecdn.com`

## 아이콘 수정

`resources/app.svg`를 수정한 다음 아래 명령을 실행합니다.

```sh
cmake -S . -B build -DPTS_BUILD_TOOLS=ON && cmake --build build --target make_icon
QT_QPA_PLATFORM=offscreen ./build/make_icon resources/app.svg resources/app.ico resources/app.png
```

## 릴리즈

main 푸시와 PR에서는 GitHub Actions가 Windows 빌드와 테스트만 수행합니다 (결과물은 Actions 아티팩트). 릴리즈는 `v*` 태그를 붙일 때만 만들어집니다.

```sh
# CMakeLists.txt 의 project(... VERSION x.y.z) 도 같이 올리기
git tag v0.0.58
git push origin v0.0.58
```

Release에는 태그가 붙은 `PoeTradeSearch-Setup-v0.0.69.exe`, `PoeTradeSearch-win64-v0.0.69.zip`과 각각의 `.sha256` 파일이 올라갑니다. v0.0.68 이하 앱의 자동 업데이트는 버전 없는 고정 이름(`PoeTradeSearch-Setup.exe`, `PoeTradeSearch-win64.zip`)만 찾기 때문에 같은 파일을 그 이름으로도 함께 올립니다. 업데이터는 태그 붙은 이름을 먼저 쓰고, 없으면 고정 이름을 씁니다.

### 앱 업데이트 동작

- GitHub `releases/latest`를 시작 15초 뒤와 이후 6시간마다 확인합니다.
- SHA256을 검증한 뒤 앱을 종료합니다. 설치판(설치 폴더에 `unins000.exe`가 있는 경우)은 새 Setup.exe를 `/VERYSILENT`로 실행하고, 포터블은 PowerShell로 zip을 덮어쓴 뒤 다시 실행합니다.
- 자동 설치는 배포 빌드(`PTS_RELEASE_BUILD`)에서만 동작합니다. 직접 빌드한 버전은 알림만 표시합니다.
- 실패하면 기존 버전으로 다시 실행되고 `data\update\update.log`에 사유가 기록됩니다.

## 아직 검증하지 못한 것

- 한국어 클라이언트 신규 문구 일부(역병에 유린당한, 삿된, 경로석 등급, PoE2 한글 아이템 종류)는 거래소 필터 텍스트를 기준으로 한 추정값입니다.
- PoE2 클립보드 형식은 `Requires: Level ...` 한 줄 요구 사항을 기준으로 판별합니다.
- `server_redirect` 모드(`/trade/search/{league}?q=`)
- 다른 언어 서버로 검색(한글 아이템 → 글로벌): 거래소 items 목록 순번으로 매칭하므로, 한/영 목록 길이가 다른 그룹은 실패합니다.

## 에이전트 작업 이력

에이전트가 수정한 항목만 버전별로 기록한다. 다음 작업부터는 변경 내용, 검증 방법, 남은 확인을 여기에 이어서 적는다.

### v0.0.80

- PoE2 탐험 룬 조합(Runeshape Combinations) 보상 목록처럼 복사가 안 되는 화면의 시세를 글자 인식(OCR)으로 보여 주는 `{OCR}` 단축키를 추가했습니다 (사용자 요청). 기본은 PoE2 `Alt+Shift+V`입니다. 설정 버전 14에서 `{OCR}`이 없고 PoE2에서 `Alt+Shift+V`가 비어 있으면 `{Run}` 바로 뒤에 넣습니다. [앱](../src/app/RewardScan.cpp) · [설정](../src/core/Config.cpp)
  - 흐름: PoE2 게임 창이 있는 모니터 캡처(게임 창 미표시·비활성 시 중단, 클라이언트 영역 안쪽으로 클리핑) → 처음엔 영역 드래그([오버레이](../src/ui/RegionSelector.cpp)) → OCR(Windows 내장 또는 PaddleOCR) → static(일괄 교환) 이름에 퍼지 매칭 → poe.ninja 값 → 영역 옆 결과 창([창](../src/ui/RewardPopup.cpp)). 줄을 누르면 `중첩 개수: 1/10`을 포함한 클립보드 텍스트를 만들어 기존 검색 창(일괄 교환 시세 및 교환 페이지 연결)으로 엽니다.
  - 영역은 게임 창 클라이언트 왼쪽 위 기준, 창 높이 단위로 저장합니다 (`ocr_region`). 창 모드에서 창을 옮기거나 크기를 바꿔도 따라갑니다 (사용자 요청). 룬 조합 창이 왼쪽 패널이라 높이에 맞춰 커진다고 봤습니다.
  - 매칭([코어](../src/core/RewardOcr.cpp)): 수량은 `1x`/`lx`(1을 l/I/|로 읽음)/뒤 `x3`/`N개`(두·세 자릿수 숫자 경계 및 영문 `Flux` 뒤 숫자 보호). 이름은 글자·숫자만 남기고 4글자 이상은 편집거리(음절/자모 중 큰 값) 유사도 0.74 이상, 3글자 이하는 정확 일치만 허용하며 다른 아이템 2등과 0.08 이상 차이(형제 이름 구분)를 요구합니다. 못 맞추면 줄 안에 통째로 든 가장 긴 이름을 대략값(`≈`)으로 씁니다. 거래소 목록 구분선(`sep`)은 뺍니다. 상자 읽기 순서는 `std::sort` strict weak ordering을 보장하는 2단계 정렬(`reward::readingOrder`)로 정합니다.
  - 시세([poe.ninja](../src/net/NinjaPrices.cpp)): `poe.ninja/poe2/api/economy/exchange/current/overview?league=&type=`. 거래소 static 그룹과 poe.ninja 분류가 다른 그룹(`Expedition` → `Ritual`/`Runes`/`Idols`, `Vaal` → `Currency`/`SoulCores`, `Ritual` → `Idols`/`Fragments`/`SoulCores`, `Delirium` → `Fragments`)을 함께 조회하고 아이템 ID 기준으로 가격을 찾습니다. 리그+종류별 15분 캐시(만료 시 오래된 가격·환율은 폐기), 실패 시 60초 뒤 재시도, 하단 상태줄에 시세 갱신 시각(`방금`/`N분 전`)과 `조회 실패`를 구분 표시합니다. 1 신성 이상은 `div`, 아래는 엑잘 환산 `ex`이며, 같은 아이템이 여러 줄에 나오면 `중복 합산` 가격도 함께 표시합니다.
  - 고유 종류 줄("고유 반지" / "Unique Ring"): [RewardOcr](../src/core/RewardOcr.cpp) `uniqueCategories()` 표로 거래소 category와 poe.ninja `stash/current/item/overview?type=Unique{Accessories,Armours,Weapons,Jewels,Flasks,Charms}`(type은 복수형, line.category로 종류 구분)를 잇습니다. 그 종류에서 드롭 제한·드롭 중단 고유(poe2wiki cargo `items.is_drop_restricted=1 OR items.drop_enabled=0`, 24시간 캐시, 못 받으면 거르지 않음), 모루 강화본(`Runeforged`/`Runemastered` 베이스), 매물 5개 미만을 빼고 가장 비싼 것을 `최대 N div` + `최고 <이름>`으로 표시합니다. 보상 풀 가중치는 공개 자료가 없어 기대값 대신 최고가만 보여 주고, 강조(best)와 중복 합산에서 뺍니다. 줄을 누르면 그 최고가 고유를 영문 클립보드 텍스트로 만들어 검색합니다.
  - 글자 인식은 엔진 두 개를 세 모드로 제공합니다.
    - **자동**(기본, `ocr_engine: auto`): Windows OCR에서 인식 실패, 매칭 0개, 미매칭 줄, 또는 낮은 신뢰도(`partial`·유사도 0.88 미만) 매칭이 있으면 PaddleOCR로 재검증합니다. 확실한 매칭 개수가 많은 쪽(동률이면 전체 매칭 수 → 미매칭 적은 쪽 → 유사도 합 → Windows 우선)을 표시합니다. 모델을 받는 동안 Windows 결과를 표시하고(영역 재지정·OCR 비교 비활성, 창을 닫으면 백그라운드 완료 시 다시 띄우지 않음), 다운로드나 Paddle 인식이 실패하면 기존 Windows 결과와 실패 이유를 표시합니다.
    - **Windows 내장 OCR만**(`ocr_engine: windows`): `Windows.Media.Ocr`. 언어 자동(한국어 먼저 읽고, 매칭이 0개이거나 영문 화면에서 미매칭·저신뢰 줄이 남았으면 영어로 재시도해 더 나은 결과를 선택)/한국어/영어. 한국어는 Windows 한국어 "광학 문자 인식" 기능이 있어야 합니다.
    - **PaddleOCR만**(`ocr_engine: paddle`): PP-OCRv5 mobile det + 한국어 rec(영문·숫자도 읽음)을 ONNX Runtime 1.32.0으로 돌립니다([엔진](../src/ocr/PaddleOcr.cpp)). `onnxruntime.dll`은 배포 파일에 넣고 실행 중에 `QLibrary`로 불러옵니다(`ORT_API_MANUAL_INIT`, 링크 안 함). 모델(det 4.8MB + rec 13.4MB)은 처음 쓸 때 Hugging Face에서 커밋 고정 주소로 받아 크기와 sha256을 확인하고 `data/ocr/paddle`에 저장하며, 디스크에 저장된 모델도 첫 로드 전 크기·sha256을 검증해 손상 파일을 자동 복구합니다([모델](../src/ocr/PaddleModels.cpp)). 다운로드가 실패하면 결과 창에 이유를 띄우고 다음 스캔 때 다시 시도합니다. 인식 사전은 앱 리소스(`resources/paddle/korean_rec_dict.txt`, rec 모델 `inference.yml`의 `character_dict`)에 넣었습니다.
  - 확대 1~3배(Windows: 엔진 최대 변 길이 안에서, Paddle: 2배까지), 전처리 원본/흑백 대비/흑백 반전. 결과 창 **OCR 비교**가 같은 캡처를 Windows 한/영 × 배율 × 전처리 18조합 + Paddle(모델이 있으면) 6조합으로 돌려 ms와 맞춘 개수를 표로 보여 주고(새 스캔 시 자동 갱신, 닫으면 즉시 취소), 고른 조합(엔진 포함)을 저장합니다. 설정에서 엔진을 바꾸면 배율/전처리는 그 엔진 기본값(Windows 2배 원본, Paddle 1배 원본)으로 돌아갑니다. 낮은 신뢰도 줄은 주황색으로 구분하고 비활성 창에서도 툴팁(`WA_AlwaysShowToolTips`)이 뜹니다. `data/ocr/last.png` 이미지와 OCR 원문 로그는 설정의 **OCR 디버그용 캡처·원문 저장**(`ocr_debug_save`, 기본 꺼짐)을 켰을 때만 남깁니다.
  - 한국어 OCR 누락, 인식 실패, Paddle 런타임 누락, 모델 다운로드 진행 및 실패를 결과 창에 표시합니다. **Windows 내장 OCR만** 모드에서 한국어 OCR이 빠져 결과를 찾지 못하면 **PaddleOCR 같이 쓰기**로 자동 모드를 활성화하고 같은 캡처를 다시 읽을 수 있습니다.
  - Windows OCR은 [C++/WinRT 래퍼](../src/platform/win/WinOcr.cpp)로 작업 스레드에서 부릅니다. C++/WinRT 헤더가 C++20 코루틴을 요구해서 `pts_winocr` 정적 라이브러리만 C++20으로 빌드하고 `windowsapp`, `ole32`를 링크합니다. 헤더가 Windows SDK에만 있어서 MSVC 빌드에서만 켜고(`PTS_WINOCR`), MinGW 빌드는 OCR 없이 안내만 합니다.
  - Windows 러너에서 처음엔 두 번째 OCR 호출에서 죽었습니다(segfault). 호출마다 `init_apartment`/`uninit_apartment`로 COM을 다 내렸는데 C++/WinRT 활성화 팩토리 캐시는 남아서 해제된 팩토리를 썼습니다(`uninit_apartment`는 `clear_factory_cache`를 부르지 않음). `CoIncrementMTAUsage`로 프로세스 MTA를 끝까지 살려두고, 작업 스레드는 암시적 MTA로 부르게 고쳤습니다.
  - Windows 한국어 OCR이 실제 화면에서 `1x`를 `1)(`로 자주 읽어서 수량 앞 표기에 `)(`, `)`, `(`도 받습니다. 룬 아이콘은 `囹변囹` 같은 한자 줄로 읽혀서, 못 맞춘 줄은 한글 음절·라틴 문자가 3자 이상이고 70% 이상인 줄만 보여 줍니다. `소멸`을 `소열`로 읽으면 음절 거리로는 `분열의 오브`와 동점이라 버려져서, 한글을 자모로 푼 거리도 같이 봅니다(둘 중 큰 값).
- 참고한 도구: poe2tools 룬 오버레이(.NET 8 단일 exe)를 실행하지 않고 번들만 풀어 확인했습니다. 서드파티 OCR 라이브러리 없이 `Windows.Media.Ocr`(한/영/일 감지), `LevenshteinDistance`, poe.ninja + Poe2Scout를 씁니다. 수량 정규식에 `)(`가 들어 있는 것도 같은 문제 때문으로 보입니다.
- README 사용 안내의 "화면을 캡처하지 않습니다"를 `{OCR}`을 누를 때만 한 장 캡처하고 외부로 보내지 않는다는 설명으로 바꿨습니다. 엔진 선택과 Paddle 모델 다운로드를 안내했습니다. [THIRD_PARTY_NOTICES](../THIRD_PARTY_NOTICES.md)에 ONNX Runtime(MIT, 배포 파일에 `onnxruntime-LICENSE.txt`, `onnxruntime-ThirdPartyNotices.txt` 동봉), PaddleOCR 모델/사전(Apache-2.0), poe.ninja를 적었습니다.
- 배포: [빌드](../.github/workflows/build.yml)가 ONNX Runtime 1.32.0 win-x64 zip(sha256 고정)을 받아 헤더로 빌드(`PTS_ONNXRUNTIME_DIR`)하고 `onnxruntime.dll`(약 20MB, 압축 7MB)을 넣습니다.
- 엔진 비교 도구 [`ocr_bench`](../tools/ocr_bench.cpp)(`PTS_BUILD_TOOLS`): 이미지 옆 `.txt`의 정답 id로 엔진 × 배율 × 전처리를 채점합니다. `--dump`로 읽은 글자만 JSON으로 남기고 `--replay`로 거래소 데이터가 있는 곳에서 채점합니다. `--fetch-paddle`은 앱과 같은 코드로 모델을 받습니다. Windows 결과는 테스트 브랜치(`ocr-bench`)의 GitHub Actions Windows 러너(Server, 한국어 OCR은 `Add-WindowsCapability`로 설치, 약 12분)에서 받았습니다. 실제 한국어 화면은 poe2tools 소개 페이지 스크린샷 2장 + 애니메이션 webp 프레임 6장(저장소에 안 올리고 러너가 원래 주소에서 받음), 합성은 Nanum 글꼴로 그린 36장입니다.

  | 엔진 (러너) | 실제 화면 8장, 정답 50 | 합성 36장, 정답 135 | 오답 |
  |---|---|---|---|
  | Windows 한국어 2배 원본 (기본) | 50 (수량까지 50), 88ms | 128, 45ms | 0 |
  | Windows 한국어 3배 원본 | 50 (50), 114ms | 129 (125), 54ms | 0 |
  | Windows 한국어 1배 원본 | 49 (49), 70ms | 121 (118), 41ms | 0 |
  | PaddleOCR 1배 원본 | 50 (50), 230ms | 134 (134), 94ms | 0 |
  | PaddleOCR 2배 원본 | 50 (50), 345ms | 135 (135), 144ms | 0 |
  | PaddleOCR 3배 | 50, 352ms | 112, 221ms | 6~7 |
  | Windows 영어 (한국어 화면) | 0 | 0 | 0 |

  러너마다 CPU가 달라 Paddle 시간은 2배까지 차이 났습니다(다른 러너에서 실제 화면 446ms). 자동 모드는 이 속도 차이를 고려해 Windows부터 시도하고, 인식이 부족할 때 PaddleOCR을 사용합니다.
- 테스트: `rewardOcrQuantityAndPrice`(`3)(` 수량, `(20레벨)`은 수량 아님), `rewardOcrMatchesStaticNames`(OCR 오타, 형제 이름, 레벨 8/18, 구분선, 대략값, 아이콘 한자 줄 버림), `ninjaOverviewParse`, `ocrConfigRoundTrip`(엔진 포함), `runHotkeyMigration` v13 -> v14 사례 5가지. Linux에서 빌드 및 `ctest` 6개 스위트 통과. Windows 러너(MSVC)에서 앱 + 테스트 + `ocr_bench` 빌드, `ctest` 통과. Paddle 모델 받기(`--fetch-paddle`, sha256 일치)와 리소스 사전으로 인식 확인.

**남은 확인.** Windows 실기에서 캡처·드래그·결과 창, 고DPI(125%/150%)와 다중 모니터에서 영역 위치, 결과 창 바깥 클릭 닫힘. 앱 안에서 Paddle 모델 받기와 첫 인식(러너에서는 `ocr_bench`로만 확인). 인식이 틀리면 `data/ocr/last.png`와 로그의 `reward ocr` 줄로 원인을 봅니다. 카카오 서버 리그는 poe.ninja에 없어서 시세가 비어 보일 수 있습니다.

### v0.0.79

- PoE2 마법봉의 `주문 피해 #% 증폭`(`#% more Spell Damage`)을 넣고 검색하면 매물이 0개이던 문제 수정 (사용자 보고). 새 리그에 이 문구의 stat 이 지팡이(`stat_2886964002`)/마법봉(`stat_586295982`)/집중구(`stat_3217704906`) 셋으로 나뉘었는데 문구와 범위가 같아 첫 번째(지팡이)를 골랐음. 글로벌 거래소 확인: 마법봉 + 지팡이 id 0개, 마법봉 id 10000개 이상. [파서](../src/core/ItemParser.cpp) · [쿼리](../src/core/QueryBuilder.cpp)
  - 같은 그룹에 문구·범위가 똑같은 stat 이 여럿이면 후보에 전부 담고(`ModCandidate::anyIds`), 체크하면 그중 아무거나 하나로 검색합니다 (EE2 `trivial-merge`와 같음). 정신력/모든 능력치 같은 기존 중복 문구도 같이 적용됩니다.
  - 비로그인 검색은 count 그룹이 4개면 `Query is too complex`로 거부돼서(3개까지 통과, 글로벌에서 확인), 이런 옵션은 count 그룹 하나에 모으고 최소 개수 = 옵션 수로 둡니다.
  - 사용자 아이템(마법봉, 주문 스킬 레벨 +2 + 주문 피해 39% 증폭)으로 글로벌 검색: 예전 쿼리 0개, 새 쿼리 81개.
- `poe2RareDefaultPseudoChecks`에 중복 문구 count 그룹 확인 추가. Linux에서 빌드 및 `ctest` 6개 스위트 통과.

**남은 확인.** 카카오 거래소에서 같은 쿼리가 받아지는지.

### v0.0.78

- `{Run}` 단축키(PoE2 `Alt+V`)를 처음 누르면 팝업이 안 뜨고 한 번 더 눌러야 뜨던 문제 대응 (사용자 보고). 원인은 Windows 실기에서 확인하지 못했고, EE2 복사 방식에 맞추고 재시도를 넣었습니다. [앱](../src/app/Application.cpp) · [Windows](../src/platform/win/WinPlatform.cpp)
  - 복사 전에 단축키 글자 키(`V`)를 뗍니다. 게임은 raw input으로 단축키 글자도 눌린 채로 봅니다 (예전 `Alt+D`의 D가 게임 이동으로 먹던 것과 같은 이유).
  - `Ctrl+Alt+C`를 보낸 뒤 수식키를 15ms 뒤에 뗍니다 (EE2는 10ms). 한꺼번에 떼면 게임이 `C`를 처리할 때 수식키가 이미 떨어진 상태로 볼 수 있습니다.
  - 350ms 안에 클립보드가 안 바뀌면 게임이 앞에 있을 때만 한 번 더 복사합니다. 늦게 들어온 같은 텍스트는 다시 띄우지 않습니다.
  - 1.5초 안에 아무것도 안 들어오면 로그에 `item copy timed out (clipboard unchanged)`, 재시도하면 `item copy retry`를 남깁니다.
- Linux에서 빌드 및 `ctest` 6개 스위트 통과, `WinPlatform.cpp`는 MinGW로 문법 검사만 했습니다.

**남은 확인.** Windows 실기 PoE2에서 `Alt+V` 한 번에 팝업이 뜨는지. 계속 두 번 눌러야 하면 로그(`PoeTradeSearch.log`)에 위 두 줄이 찍히는지로 원인을 나눕니다 (아무것도 없으면 단축키 자체가 안 들어온 것).

### v0.0.77

- PoE2 아이템 검색(`{Run}`) 기본 단축키를 `Alt+E`에서 `Alt+V`로 바꿨습니다 (사용자 요청). PoE1은 `Alt+D` 그대로입니다. 설정 버전 13 이전 설정은 PoE2 전용 `{Run}`이 예전 기본값(`Alt+E`) 그대로이고 PoE2에서 `Alt+V`를 다른 단축키가 쓰지 않을 때만 옮깁니다. 공통 `{Run}`과 직접 바꾼 키는 그대로 둡니다. [설정](../src/core/Config.cpp)
- 설정 창 안내문과 README의 단축키 표기를 `Alt+V`로 바꿨습니다. [설정 창](../src/ui/SettingsDialog.cpp)
- PoE2 레어/마법 장비·주얼의 기본 프리셋에 EE2 pseudo 프리셋 같은 기본 체크를 넣었습니다 (사용자 요청). 저항 합계로 합칠 저항 줄, 최대 생명력 줄, 이동 속도 줄을 켭니다. 카오스 저항이 룬 하나에서만 붙었으면 빼고, 이동 속도가 암시 옵션에만 있으면 뺍니다. 저항 합계 설정을 끄면 개별 저항은 켜지 않습니다. PoE1과 고유 아이템, 방어 속성 기본값(사용자 결정)은 그대로입니다. EE2와 달리 생명력 합계에 힘 ×2를 더하지 않아 검색 기준이 조금 느슨합니다. [파서](../src/core/ItemParser.cpp)
- 같은 pseudo id로 잡힌 줄(본 옵션 생명력 + 룬 생명력 등)은 검색할 때 값을 더해 한 줄로 보냅니다. 예전엔 같은 id를 두 번 보냈습니다. [쿼리](../src/core/QueryBuilder.cpp)
- `runHotkeyMigration`에 v12 -> v13 사례 6가지(옮김, 공통/PoE2 `Alt+V` 사용 중이면 유지, PoE1 전용 `Alt+V`는 무시하고 옮김, 공통 `{Run}` 유지, 커스텀 키 유지)를 넣었습니다. `poe2RareDefaultPseudoChecks` 추가(실제 PoE2 갑옷, 생명력/이동 속도 합침, 룬 카오스 저항 제외, 암시 이동 속도 제외, 저항 합계 끔, PoE1 그대로). Linux에서 빌드 및 `ctest` 6개 스위트 통과.

**남은 확인.** Windows 실기 PoE2에서 `Alt+V`가 게임 입력과 겹치지 않고 검색되는지, 기본 체크된 pseudo 검색이 카카오/글로벌 거래소에서 받아지는지.

### v0.0.76

- v0.0.75 글로벌 자동 전환의 무한 반복 수정 (사용자 보고: "다른 언어 서버용 이름으로 바꾸지 못해..." 알림이 계속 뜸). 카카오 장애 중엔 한국어 데이터를 새로 못 받아 새 리그 아이템이 들어간 영문 목록과 그룹 크기가 달라지고, 순번 매칭(`translateByOrder`)이 실패하면 `buildTradeQuery`가 아이템 언어 서버(카카오)로 되돌림 -> 카카오 실패 -> 글로벌 전환 -> 다시 카카오... 가 끝없이 돌았음. `fallBackToGlobal()`은 이제 이번에 카카오 -> 글로벌로 실제로 바꿨을 때만 다시 검색함. [앱](../src/app/Application.cpp)
- 한<->영 이름 바꾸기에 APT/EE2 `ko/items.ndjson`(MIT, `name`/`refName`) 이름표를 대체 경로로 추가 (`ItemNames`, `GameDb::translateByNames`). 순번 매칭이 안 될 때만 쓰고, 바꾼 이름이 대상 거래소 목록에 있을 때만 씀. GitHub에서 받아 영문 캐시 폴더에 `names-ko.ndjson`으로 두므로 카카오가 죽어도 받아짐. 오래된 한국어 데이터 + 오늘 받은 영문 데이터로 확인: `살금박살 루비 반지`, `아르듀라의 문양 방울 문양 방패` 모두 순번 매칭은 실패, 이름표로 `Cracklecreep Ruby Ring`, `Crest of Ardura Jingling Crest Shield`. [이름표](../src/core/ItemNames.cpp) · [데이터](../src/net/DataManager.cpp)
- Linux에서 빌드 및 `ctest` 6개 스위트 통과 (`test_core`에 `translateItemFallsBackToNameMap` 추가). Windows 앱에서 카카오 장애 중 전환은 확인 전.

### v0.0.75

- 끝난 리그로 검색하면 거래소가 `400 {"error":{"code":2,"message":"Invalid query"}}`를 줌 (PoE2 `Conquerors of Wraeclast` 시작 후 지난 리그로 확인). 리그 목록은 앱 시작 때만 받으므로 켜 둔 채 새 리그가 열리면 지난 리그로 계속 검색해 실패했음. 이제 검색이 code 2로 거절되면(`SearchResult::invalidQuery`, 복잡한 쿼리 제외) 리그 목록을 다시 받고 `fixLeagues()`로 현재 리그로 바꿈. 바뀌면 팝업이 다시 조회함. 진짜 잘못된 쿼리일 수 있어 게임당 10분에 한 번. [앱](../src/app/Application.cpp) · [시세](../src/net/PriceSession.cpp)
- 거래소 JSON 오류가 없는 실패 응답은 `HTTP <상태>`(+ 본문 요약, HTML이면 `<title>`)로 표시하고 실패 요청을 `PoeTradeSearch.log`에 남김. HTTP/2 응답은 사유 문구가 없어 Qt 문구 `server replied: `만 보여 원인을 알 수 없었음 (카카오 PoE2 새 리그 검색 실패 보고). '거래소 열기' 검색도 code 2면 리그 재확인. [거래소](../src/net/TradeClient.cpp)
- 카카오 거래소 장애 시 글로벌(GGG)로 자동 전환. 카카오 요청이 5xx(Cloudflare 502/524 포함)나 연결 실패·시간 초과로 실패하면 `TradeClient`가 5분(`kDownMs`) 동안 카카오를 '응답 없음'으로 보고, 그동안 카카오 요청은 네트워크로 보내지 않고 바로 실패시킴. 앱은 시세 조회·거래소 열기를 같은 조건으로 글로벌에서 다시 하고, 새 아이템도 그동안 글로벌로 검색함 (트레이 알림 1회). 카카오 요청은 설정 대기 시간과 관계없이 응답 없이 5초(`kKakaoTimeoutSec`) 넘게 기다리지 않음. GGG는 갈 곳이 없어 추적하지 않음. Cloudflare 오류 JSON은 `title`만 표시. 2026-12-12 카카오 PoE2 거래소 502/524 장애 중 확인: 카카오 0.5초에 `HTTP 502: Error 502: Bad gateway`, 같은 조건 GGG 7건. [거래소](../src/net/TradeClient.cpp) · [앱](../src/app/Application.cpp)
- 시세 조회 실패 문구를 짧게: `시세 조회 실패 · 서버 오류 (HTTP 502)` 처럼 이유만 한 줄로 쓰고 원문(URL 이 든 Qt 문구 등)은 툴팁으로 (`briefError`, [ErrorText](../src/core/ErrorText.cpp)). 예전엔 원문이 그대로 들어가 팝업이 옆으로 길어졌음. '거래소 열기' 실패 대화상자도 같은 짧은 이유. 실패 문구면 다시 검색 버튼을 강조.
- Linux에서 빌드 및 `ctest` 6개 스위트 통과 (`test_core`에 `searchInvalidQueryError`, `httpErrorTextShowsStatus`, `serverUnreachableDetection`, `briefErrorIsShort`, `downServerRequestsFailFast`, `test_price_session`에 `invalidQueryRequestsLeagueRecheck`, `unreachableServerIsReported` 추가). 카카오 거래소 API는 이 환경에서 접속이 안 돼(시간 초과) 같은 오류 코드를 주는지 확인 못 함.

### v0.0.74

- 필수 데이터가 전부 304(안 바뀜)이고 선택 데이터(매처·고유 그림)만 못 받았을 때도 `.tried` 표시를 남김. 전에는 이 경우에만 표시가 빠져 `isStale()`이 계속 참이라 실행할 때마다 데이터 업데이트를 다시 돌렸음. [데이터](../src/net/DataManager.cpp)
- 설정창이 열린 동안 데이터 업데이트로 리그가 바뀌면(`fixLeagues()`) 설정창 리그 목록을 다시 채움. 전에는 OK를 누르면 지난 리그로 되돌아갔음. 사용자가 직접 고른 리그가 새 목록에 있으면 유지. [설정](../src/ui/SettingsDialog.cpp)
- 백그라운드 업데이트 확인 중에 누른 설치를 버리지 않고 확인이 끝난 뒤 진행. [업데이터](../src/net/Updater.cpp)
- 모든 사용자 설치본을 조용히 업데이트한 뒤 앱을 원래 사용자 권한으로 다시 켬 (`[Run]` `runasoriginaluser`). 전에는 설치 프로그램의 관리자 권한을 물려받았음. [설치](../packaging/installer.iss)
- Config.txt를 못 읽으면 기본값으로 덮기 전에 `Config.broken-<시각>.txt`로 보관.
- CI: 기본 토큰 권한을 `contents: read`로 낮추고 릴리즈 업로드를 별도 `release` job(쓰기 권한)으로 분리. action을 커밋 SHA로 고정. 안 쓰는 `platform::sendKeyToGame` 제거.
- Linux에서 빌드 및 `ctest` 6개 스위트 통과 (`test_ui`에 `dataManagerAll304KeepsTriedForMissingOptional`, `settingsDialogRefreshLeaguesAfterDataUpdate`, `test_updater`에 `installClickDuringBackgroundCheckRunsAfterCheck` 추가). 워크플로는 actionlint 통과. 태그 릴리즈 job과 Windows 실기는 태그 푸시 후 확인 필요.

### v0.0.70

- 이중 인격처럼 수치는 고정이지만 붙는 옵션이 랜덤인 고유는 고정 롤 줄도 기본 체크함. `parser.json`의 `random_fixed_uniques` 목록으로 지정하며, 목록 밖 고유(선도자의 상징 등)는 기존처럼 범위 없는 고정 롤을 끔. [파서](../src/core/ItemParser.cpp)
- 물리 DPS·방어 속성의 "(퀄 20)" 표시를 실제로 퀄리티 20 기준 환산했을 때만 붙임 (`ParsedItem::q20Physical`/`q20Defences`). PoE2 타락·복제·신성화 장비와 퀄리티 변환 인챈트 아이템은 현재 값이라 표시하지 않음. [팝업](../src/ui/MainPopup.cpp)
- PoE2 아직 드러나지 않은 훼손 옵션 줄("훼손된 접두어"/"훼손된 접미어")을 거래소 유사 옵션 `pseudo_number_of_unrevealed_prefix_mods`/`..._suffix_mods`(최소 1)로 연결함. 한국어만 추가했고 영어 게임 문구는 확인 전.
- 대형 성단 주얼 목소리의 "아무것도 부여하지 않는 소형 패시브 수"를 정확한 최대값으로 검색. 즉시 구입 0건이면 직접 거래 포함으로 1회 자동 재조회(설정), 팝업 글자 크기·불투명도 설정, README 사용 안내 추가.
- 인게임 고급 복사 픽스처 추가: PoE1 예외 고유(고상한 오만, 선도자의 상징, 이중 인격, 숭고한 환영, 불가능한 탈출, 금단의 화염, 희망의 실타래, 성유 바른 마릴린의 오산), 예지의 오브, 시련 마법봉, PoE2 룬 활·미공개 훼손 철퇴.
- Linux에서 빌드 및 `ctest` 6개 스위트 통과 (`test_core`에 `poe1ExceptionUniques`, `poe2UnrevealedDesecratedAndQ20` 추가). Windows 실기 확인 전.

### v0.0.69

- 릴리즈 배포 파일 이름 뒤에 태그 버전을 붙임 (`PoeTradeSearch-Setup-<태그>.exe`, `PoeTradeSearch-win64-<태그>.zip` 및 각 `.sha256`). `v0.0.68` 이하 자동 업데이터 호환을 위해 버전 없는 고정 이름 파일도 함께 업로드하며, 업데이터(`Updater::parseRelease`)는 태그 붙은 파일 이름을 우선 사용하고 없을 때 고정 이름으로 fallback 함. [워크플로](../.github/workflows/build.yml) · [업데이터](../src/net/Updater.cpp)
- Linux에서 빌드 및 `ctest` 6개 스위트 통과 (`test_updater`에 버전 파일 우선 선택·구버전 fallback·`.sha256` 짝 검증 테스트 추가). GitHub Actions 태그 릴리즈 업로드 및 Windows 자동 업데이트는 태그 푸시 후 확인 필요.

### v0.0.68

- 하단 시세 요약에 화폐 아이콘이 들어가도 글자 기준선을 검색 건수·요청 한도와 맞춤. 아이콘이 포함된 텍스트의 줄 높이로 중앙을 잡던 방식에서 기본 글꼴의 기준선으로 배치함. [팝업](../src/ui/MainPopup.cpp)
- Linux에서 `ctest` 6개 스위트 통과. 하단 픽셀 위치 비교 테스트를 Qt 배율 100%, 125%, 150%, 200%에서 확인함. Windows 게임 화면은 실기 확인 전.

### v0.0.67

- 트레이 우클릭 메뉴에 `다시 시작` 추가 (사용자 요청, `종료` 바로 위). `{Restart}` 단축키와 같은 `Application::restart()`로 같은 데이터 폴더·권한의 새 프로세스를 띄운 뒤 종료함. 새 프로세스를 못 띄우면 종료하지 않고 알림만 띄우게 고침 (예전엔 실패해도 그대로 꺼졌음). README 사용법에 한 줄. [앱](../src/app/Application.cpp)

**검증.** Linux 빌드 및 `ctest` 6개 스위트 통과. 트레이 메뉴·재시작은 자동 테스트가 없어 Windows 실기 확인 필요.

**남은 확인.** Windows 실기: 트레이 우클릭 `다시 시작` → 트레이 아이콘이 잠깐 사라졌다 다시 생기는지, 관리자 권한으로 실행 중이면 재시작 후에도 관리자 권한인지(UAC 다시 안 묻는지).

### v0.0.66

- 팝업에 `WA_AlwaysShowToolTips`를 켬 (사용자 요청: `요청 가능 5/5`에 마우스를 올려도 설명이 안 뜸). 팝업은 게임 포커스를 안 뺏는 비활성 창인데 Qt 는 비활성 창에서 툴팁을 띄우지 않음. 툴팁 문구는 5/5일 때도 들어가 있었고, 4/5 이하에서 보였던 건 콤보·입력칸을 눌러 창이 활성화된 뒤였던 것으로 봄. 팝업의 다른 툴팁(속성 칸, 버튼 등)도 같이 보이게 됨. [팝업](../src/ui/MainPopup.cpp)
- 상태 칸을 모두 `[거래소 사이트 필터 이름][모두 / 예 / 아니요 콤보]` 한 형식으로 통일 (사용자 요청). `분할 / 분할됨 / [예]`, `타락 / 타락됨 / [예]`처럼 이름과 값 칸 글자가 겹치던 것을 없앰. 이름은 거래소 표기 그대로 `복제된`, `분할됨`, `분열된 아이템`(PoE2 `분열된`), `식별됨`, `타락`, `삿된 아이템`(PoE2 `함양된 바알 고유`, 이름 칸 상한을 96 → 120px 로 늘려 안 잘림), 선택지는 사이트처럼 `아니요`. 켜고 끄던 칩(`복제된 아이템만`, `분열 속성 없음`, `미확인 매물만`)도 콤보로 바꿔 `아니요`까지 고를 수 있음. 타락·삿된 아이템이면 콤보를 굵은 빨강으로 표시하고, `수정 가능` 설명은 항목 툴팁으로. `수정 가능`으로 복제 칸이 잠긴 동안은 실제 검색값인 `아니요`를 보여 주고 풀면 이전 선택으로 되돌림. 식별됨 검색 상태는 `bool unidentified` → `int identified`(0 모두/1 예/2 아니요). [팝업](../src/ui/MainPopup.cpp) · [검색 조건](../src/core/SearchDefaults.cpp)
- 분할된(Split) 아이템에 `분할됨` 상태 칸 추가 (사용자 요청, 거래소 사이트처럼 `모두 / 예 / 아니요` 콤보, 기본 예). 지금까지는 분할된 아이템을 분할 조건 없이 검색해 분할 안 된(비싼) 매물이 섞였음. 분할 안 된 아이템은 예전처럼 칸 없이 시즌 리그 비고유 장비에서 분할 매물을 뺌. PoE2 거래소엔 분할 필터가 없어 PoE1 아이템에만 칸이 생김. 칸 순서는 복제 다음이라 보통 희귀도 옆 빈 칸에 들어감. [검색 조건](../src/core/SearchDefaults.cpp) · [쿼리](../src/core/QueryBuilder.cpp) · [팝업](../src/ui/MainPopup.cpp)
- README 스크린샷 3장(`docs/images/search-popup.png`, `settings-basic.png`, `settings-shortcuts.png`)을 지금 화면으로 다시 만듦 (사용자 요청). 생성기 `tools/readme_shots.cpp`를 저장소에 둬서 다음에도 같은 화면을 뽑을 수 있음 (이름띠 양쪽 문양도 앱처럼 받음):
  ```sh
  cmake -S . -B build -G Ninja -DPTS_BUILD_TOOLS=ON && cmake --build build --target readme_shots
  QT_QPA_PLATFORM=offscreen build/readme_shots --data <PTS_TEST_DATA> \
      --item tests/fixtures/poe1_ko_rare_gloves_eldritch_fractured.txt --out docs/images \
      --item-icon https://web.poecdn.com/gen/image/WzI1LDE0LHsiZiI6IjJESXRlbXMvQXJtb3Vycy9HbG92ZXMvR2xvdmVzRGV4SW50MiIsInciOjIsImgiOjIsInNjYWxlIjoxfV0/e18b986979/GlovesDexInt2.png
  ```
  매물은 가짜이고 판매자 계정 번호는 실제 계정(`#4자리`)에 있을 수 없는 5자리. 추정가·환산·경과 시간은 앱과 같은 함수로 계산. [생성기](../tools/readme_shots.cpp)
- 속성 이름(아이템 희귀도·아이템 레벨·홈·에너지 보호막·분열된 아이템·타락 등)을 회색(`#9a9a9a`)에서 흰색(`#e6e6e6`)으로 (사용자 요청). [속성 칸](../src/ui/FilterRow.cpp)
- 팝업 버튼 정리 (사용자 요청): 오른쪽 위 `설정` 글자 버튼을 톱니바퀴 아이콘 버튼으로(툴팁·접근성 이름 `설정`), 새로고침 버튼은 OS 기본 아이콘(Windows 에선 파랑) 대신 흰색 원호 화살표, `거래소에서 찾기` 굵은 글씨 제거. Svg 모듈 없이 QPainter 로 그린 16px 아이콘(1x·1.25x·1.5x·1.75x·2x·3x, Windows 소수 배율에서 안 흐리게). 설정 버튼은 리그 콤보 높이에 맞춘 고정 크기(스타일마다 아이콘 버튼 최소 폭이 달라서). [아이콘](../src/ui/LineIcons.cpp) · [팝업](../src/ui/MainPopup.cpp)
- 꺼진 속성 값(아이템 레벨·홈·회피 등) 글자를 덜 흐리게 (사용자 요청). 꺼진 글자를 배경 쪽으로 45% 섞던 것을 속성 값만 10%로 낮춤(어두운 배경에서 `#6e~#7c` → `#b4~#b7`). 이름은 흰색, 켜짐은 지금처럼 테두리 상자로 구분. 옵션 줄은 그대로. [속성 칸](../src/ui/FilterRow.cpp) · [ToggleLabel](../src/ui/ToggleLabel.cpp)
- 속성 칸과 옵션 머리줄 사이 구분선 위아래에 4px 여백 (사용자 요청, 선이 입력칸·머리줄에 붙어 보였음). [팝업](../src/ui/MainPopup.cpp)
- Windows 실기에서 화면이 남는데도 옵션 영역에 스크롤바가 생기던 문제. 옵션 영역 높이는 배치 전 추정값이라 Windows 글꼴·화면 배율에 따라 몇 px 모자랄 수 있음 → 창 높이를 맞춘 뒤 실제로 넘친 만큼을 화면에 남은 높이 안에서 더 줌(감싼 레이아웃 캐시를 바로 갱신해야 실제로 늘어남). 화면 높이가 모자라면 스크롤 유지. 떠 있는 동안 옵션 영역 내용이 바뀌면(글꼴 폴백, 늦은 polish 등) 그 자체로 다시 맞춤을 예약해 보정이 다시 돎(팀 검토에서 지적). 첫 표시 직전(창이 숨은 상태)엔 스크롤바가 없어 보정을 못 하고 표시 직후 한 번 맞춤 — Windows 에서 한 번 깜빡일 수 있음. [팝업](../src/ui/MainPopup.cpp)

**검증.** Linux 빌드 및 `ctest` 6개 스위트 통과 (`test_core` 신규 `splitItemFilter`(PoE2 분할 무시 포함), `test_ui` 26/26: 신규 `popupButtonsAndPropertyLabels`, `optionAreaGrowsWhenEstimateFallsShort` — 배치 뒤 옵션 줄 글꼴을 키워 추정 부족을 흉내 냄, 다른 계기 없이 저절로 고쳐지는지 확인하고 자동 다시 맞춤을 끈 코드에서 36px 넘쳐 실패 확인, `stateRowsInPropGrid`에 복제 잠금 표시·복원, 분열된 아이템 콤보 3값 → 쿼리, 분할 `아니요` → 쿼리·다음 아이템 초기화 추가). 푸시 전 Orca 팀 검토(Codex: 쿼리 의미, Claude: Qt 화면·Windows 위험, Antigravity: 문서·스샷·도구)에서 blocker 없음, 지적 사항 반영. 사용자 장화(`tests/fixtures/poe1_ko_rare_boots_eldritch_fractured.txt`) 오프스크린 렌더링으로 구분선 여백 확인.

**남은 확인.** Windows 실기에서 같은 장화로 스크롤바가 사라지는지, 게임이 앞에 있는 상태(팝업 비활성)에서 `요청 가능 5/5` 툴팁이 뜨는지.

### v0.0.65

- 교환 품목의 시세 팝업에 `화폐거래소 체결`과 `웹 매물` 탭 추가. 최신 완료 시간의 GGG 체결 집계를 게임별로 캐시하고 리그별로 개당 카오스 기준가를 계산함. 직접 카오스 체결이 없으면 같은 집계의 디바인 또는 엑잘티드 쌍으로 환산함. 기본 탭에 기준가, 카오스 오브 아이콘, 집계 시간, 거래량을 표시함. 체결가가 비어 있거나 조회에 실패하면 웹 매물로 전환함. [체결 조회](../src/net/CurrencyExchange.cpp) · [팝업](../src/ui/MainPopup.cpp)
- 거래소 품목과 체결 집계의 ID 매핑 갱신은 저장소 루트에서 `python3 tools/update_exchange_ids.py` 실행. [생성 도구](../tools/update_exchange_ids.py)
- 속성 아래에 따로 있던 검색 조건 줄(`수정 가능` 체크, 범위, 타락·삿된 콤보, 역병 체크 2개, 강탈·결전 콤보)을 없애고 속성 2열 칸으로 합침 (사용자 요청, Antigravity 독립 검토와 비교해 결정). [팝업](../src/ui/MainPopup.cpp) · [속성 칸](../src/ui/FilterRow.cpp)
  - 상태 칸은 `[이름][상태 글자][콤보]`. 콤보가 유일한 조작점이고 값 칸은 누를 수 없는 상태 글자(`타락됨`/`두 번 타락` 빨강, `삿된 고유`, 지도 역병 상태)만 보여 줌. 콤보 폭은 최소+최대 칸(88px)에 맞춰 오른쪽 끝을 숫자 줄과 맞춤.
  - `수정 가능`은 타락 콤보의 마지막 항목(제작 대상만)으로 흡수. 고르면 상태 글자가 `타락·복제 아님`이 되고 복제 줄을 잠금. 잠긴 줄은 켜진 상자 대신 흐리게 그림 (예전엔 잠겨서 검색에 안 들어가는데도 `복제된 아이템만`이 켜진 상자로 보였고, 흐리게 섞을 배경을 비활성 팔레트의 흰색에서 읽어 오히려 밝아졌음). 고유 아닌 장비는 복제 안 된 아이템이면 복제 매물을 이미 빼고 타락 기본값도 `아니오`라, 희귀 장비에선 별도 체크가 결과를 바꾸지 않았음.
  - 역병 / 역병 침식 체크 2개를 콤보 하나(`모두 / 역병 / 역병 침식`)로. 둘 다 켜면 서로 모순되는 조건으로 0건이 나오던 문제.
  - 범위 콤보(`일치 / -N%`, 소환장 등급)는 옵션 머리줄 `최소` 바로 왼쪽으로. 옵션이 없으면 머리줄과 함께 숨음.
  - 배치: 희귀도 옆 빈 칸을 상태 칸(복제 → 분열 없음 → 미확인 → 삿된 → 역병 → 타락 순)으로 먼저 채우고, 나머지 상태 칸은 숫자 줄 뒤에. 희귀도 줄이 없는 젬은 빈 칸 없이 이어 붙임. 강탈 가치·결전 보상은 두 칸을 합친 한 줄. 분열 희귀 장갑 기준 팝업 높이 739 → 719px.
- 타락된 아이템은 이름 띠 테두리를 빨강(`#b65353`)으로 표시 (사용자 요청). 기준은 검색 조건이 아니라 복사한 아이템의 타락 여부이고, 희귀도는 이름 글자 색으로 그대로 보임. [팝업](../src/ui/MainPopup.cpp)
- 옵션 영역 높이를 내용의 최소 높이까지 잡도록 고침. 긴 옵션 문구는 최소 폭 기준으로 두 줄로 계산돼 최소 높이가 실제 높이보다 커지는데, 높이를 실제 폭 기준으로만 잡아 화면이 넉넉해도 그 차이(12px)만큼 스크롤바가 생겼음. [팝업](../src/ui/MainPopup.cpp)

**검증.** Linux 빌드 및 `ctest` 6개 스위트 통과 (`test_ui` 24/24: 신규 `stateRowsInPropGrid`·`optionAreaNoScrollbarWhenRoomy`, `optionAreaNoScrollbarWhenRoomy`는 고치기 전 코드에서 실패 확인). 실응답으로 PoE1 군단 실낱과 PoE2 한국어 신성한 오브의 카오스 아이콘·체결가 표시를 확인함. 실데이터 오프스크린 렌더링으로 분열 희귀 장갑, T16 지도, 바알 젬, 두 번 타락 고유, 복제 반지의 상태 칸 배치와 옵션 영역 스크롤바 없음을 확인함.

**남은 확인.** Windows 게임 화면 위 팝업 및 단축키 실기 확인.

### v0.0.64

- 팝업 하단 왼쪽(`7/24 검색` 옆)에 거래소 검색 레이트 리밋 잔여 횟수(`요청 가능 4/5`, `요청 가능 1/15`, 제한 시 `요청 대기 N초`)와 3개 구간(10초·1분·5분) 상세 호버 툴팁을 추가했습니다 (사용자 요청). 팝업이 열려 있고 활성 사용량이 있을 때만 1초 주기로 실시간 회복을 갱신해 평상시 CPU 부담이 없습니다. [RateLimiter](../src/net/RateLimiter.cpp) · [TradeClient](../src/net/TradeClient.cpp) · [팝업](../src/ui/MainPopup.cpp) · [앱](../src/app/Application.cpp)

**검증.** 경고 0건 Ninja 빌드, `ctest` 6개 스위트 전부 통과 (`test_ui` 신규 `rateLimiterStatusAndPopupDisplay` 포함).

### v0.0.63

- 미감정 고유 아이템 시세를 고쳤습니다 (사용자 요청). 지금까지는 이름 없이 베이스 + 고유로만 검색해서 같은 베이스 고유가 전부 섞였습니다 (가죽 허리띠 12종, 헤드헌터 포함). 이제 거래소 `items.json`에서 같은 베이스 고유 후보를 뽑아(`unidentifiedUniqueCandidates`) 매물 표 자리에 그림 + 이름 그리드("어떤 아이템을 검색할까요?")로 보여 주고, 고를 때까지는 자동 조회·자동 재검색·새로고침을 막습니다. 고르면 이름 + 베이스 + `identified=false`(미확인 매물만)로 조회하고, `다시 고르기` 버튼으로 되돌릴 수 있습니다. 후보가 하나면 그리드 없이 바로 검색하고, 후보를 못 찾으면 예전처럼 베이스로 검색합니다(미확인 조건은 유지). [검색 조건](../src/core/SearchDefaults.cpp) · [쿼리](../src/core/QueryBuilder.cpp) · [팝업](../src/ui/MainPopup.cpp) · [앱](../src/app/Application.cpp)
  - 그리드: 베이스 칸 수로 그림 크기를 정합니다(칸 28px, 2칸 높이 56px 상한). 1칸 폭(반지·주얼)은 4열, 나머지 3열. 높이는 화면 1/3(160~300px) 상한 안에서 늘고 넘치면 스크롤합니다 (PoE1 코발트색 주얼 55종 등 9개 베이스만 해당, PoE2 는 최대 7종).
  - 미감정 아이템에 `미확인` 속성 줄(`미확인 매물만`)을 추가했습니다. 고유는 기본 켬, 마법·희귀는 기본 끔.
- 고유 그림 주소를 APT/EE2 `en/items.ndjson`(MIT)에서 받습니다. 영문 폴더에만 `unique-art.ndjson`으로 저장하고, 매처처럼 304 조건부 갱신·실패 시 기존 파일 유지·`art.tried` 표시를 따릅니다. 한국어 아이템은 거래소 데이터 순번으로 영문 이름을 찾아 그림을 붙입니다. [UniqueArt](../src/core/UniqueArt.cpp) · [DataManager](../src/net/DataManager.cpp)
- 선택 데이터(매처·그림)가 줄바꿈 없는 한 줄짜리여도 ndjson 으로 인정합니다. 필터 데이터가 없을 때 쓰는 기본 그룹 표에 `identified`(misc_filters)를 넣었습니다.

**검증.** 경고 0건 Ninja 빌드, `ctest` 6개 스위트 전부 통과 (`test_core` 실데이터 87/87: 신규 `uniqueArtParsing`·`unidentifiedNonUniqueDefaults`·`unidentifiedUniqueCandidates`, `test_ui` 20/20: 신규 `unidentifiedUniquePicker`, `dataManagerConditional304AndCooldown`에 그림 파일 검사 추가). 실데이터 오프스크린 렌더링으로 한국어 가죽 허리띠(12종, 3열, 스크롤 없음)와 코발트색 주얼(55종, 4열, 300px 스크롤) 그리드, 고른 뒤 헤더 그림·`다시 고르기` 버튼을 확인했습니다.

**남은 확인.** Windows 실기: 미감정 고유 Alt+D 후 그리드 표시와 그림 로딩 속도(첫 실행은 poecdn 에서 받음), 고른 뒤 실제 조회 결과에 미확인 매물만 나오는지, 카카오 서버 한국어 이름 검색.

### v0.0.62

- 거래소 데이터 자동 갱신에 HTTP `ETag`/`Last-Modified` 조건부 요청(`304 Not Modified`)을 도입했습니다 (사용자 요청). 캐시 폴더별 `meta.json`에 헤더를 저장해 변경 없는 파일은 본문 다운로드·디스크 교체·메모리 재로딩을 생략하고, 리그 초 핫픽스나 신규 리그로 실제로 바뀐 파일만 내려받아 반영합니다. 수동 갱신 버튼은 `force=true`로 무조건 새로 받습니다. [TradeClient](../src/net/TradeClient.cpp) · [DataManager](../src/net/DataManager.cpp) · [앱](../src/app/Application.cpp)
- 데이터 갱신 주기에 `0 = 매 실행`(30분 이내 연속 재실행은 생략)을 추가하고 기본값(`dataMaxAgeDays`)을 `7일` → `0(매 실행)`으로 변경했습니다(v12 설정 마이그레이션으로 기존 기본값 `7`만 자동 전환, 사용자 지정 값은 유지). `게임: PoE1/PoE2 고정` 설정이면 해당 게임 데이터만 확인합니다. [설정](../src/core/Config.cpp) · [설정 창](../src/ui/SettingsDialog.cpp)
- 초기 비교 메모 `docs/REFERENCE.md`를 원격 저장소에서 제외(`.gitignore` 로컬 전용)하고, 필수 MIT/GPL 고지를 제외한 소스 코드 내 타 툴 비교 주석을 도메인 설명으로 정리했습니다.

**검증.** 경고 0건 Ninja 빌드, `ctest` 6개 스위트 전부 통과 (`test_ui` 신규 `dataManagerConditional304AndCooldown` 포함).

### v0.0.61

- 설정 기본 탭에 `항상 관리자 권한으로 실행` 체크박스(`run_as_admin`, 기본 꺼짐, Windows 전용)를 추가했습니다 (사용자 요청). 켜면 시작 시 중복 실행 잠금을 잡은 뒤 일반 권한이면 UAC를 거쳐 같은 데이터 폴더로 승격 재실행하고, UAC를 취소하면 일반 권한으로 계속 실행합니다. 설정에서 새로 켜면 바로 재실행합니다. 트레이 `관리자 권한으로 다시 실행`과 같은 경로(`Application::restartElevated`)를 씁니다. [시작 처리](../src/main.cpp) · [설정 창](../src/ui/SettingsDialog.cpp) · [트레이 동작](../src/app/Application.cpp)
- `test_updater`의 고정 `qWait` 타이밍 검사를 `QTRY_*` 폴링으로 바꿔 Windows 타이머 해상도(15.6ms)·CI 지터로 인한 간헐 실패를 없앴습니다. [업데이터 테스트](../tests/test_updater.cpp)

**검증.** Linux 경고 0건 빌드, `ctest` 6개 스위트 통과 (`test_core`에 `run_as_admin` 저장/복원 검사 추가). `test_updater` 일반 30회·전 코어 부하 30회 반복 실패 0건.

**남은 확인.** Windows 실기: 체크 직후 UAC 승인/취소, 이미 실행 중일 때 UAC 없이 중복 실행 안내, 업데이트 후 재시작 시 UAC 1회.

### v0.0.60

- 팝업 구분선(`hline`)을 Qt 기본 `QFrame::HLine + Sunken`(2px 밝은 베벨)에서 얇은 `1px` 플랫 라인(`#3a3a3a`)으로 낮추고, 옵션 목록 안의 인챈트(`enchant`) · 고정(`implicit`/`scourge`) · 일반 어픽스 경계에 한 단계 더 연한 `1px` 미세 구분선(`#2c2c2c`)을 추가했습니다 (사용자 요청). [팝업](../src/ui/MainPopup.cpp) · [UI 테스트](../tests/test_ui.cpp)
- [README.md](../README.md)에 시세 검색 팝업(`docs/images/search-popup.png`)과 설정 창 기본/단축키 탭(`docs/images/settings-basic.png`, `docs/images/settings-shortcuts.png`) 스크린샷을 추가했습니다.

**검증.** 경고 0건 Ninja 빌드, `ctest` 6개 스위트 전부 통과 (`test_ui` 18/18, 신규 `thinDividersAndModGroupSeparators` 통과).

### v0.0.59

- 아이템 속성 영역(`m_propRows`)을 2열 그리드로 재구성하고, 보이는 속성의 라벨 폭을 균일하게 맞춰(`qBound(48, max+8, 96)`) 양쪽 열 값의 시작 위치를 수직으로 통일했습니다 (사용자 요청, Orca 팀 3인 병렬 구현·검증). `아이템 희귀도 | 복제/분열`, `아이템 레벨 | 퀄리티`, `홈 | 링크`, `방어도 | 회피`, `수량 | 희귀도` 등이 자연스럽게 짝을 이루며 `옵션·전체·최소·최대` 헤더를 구분선 아래 옵션 목록 바로 위로 옮겨 2열(최소/최대 placeholder)과 1열 옵션 영역을 깔끔하게 구분했습니다. [옵션 줄](../src/ui/FilterRow.cpp) · [팝업](../src/ui/MainPopup.cpp)
- 하단 기타 바의 `영향 없음` 콤보박스 2개(`m_infl1`, `m_infl2`)와 첫 실행 시 6종 영향 아이콘 일괄 선요청(`influenceIconSources`)을 제거해 헤더 영향력 문양 클릭 토글로 일원화했습니다. [팝업](../src/ui/MainPopup.cpp) · [앱](../src/app/Application.cpp)
- 헤더 배지(영향·총주교·포식자·분열·결합) 켜짐 테두리를 `2px`에서 `1px`(`rgba(..., 0.14)` 배경)으로 줄였고, 콤보 라벨 `타락: 무관`·`삿된/변이: 무관`을 공식 거래소 표기에 맞춰 **`모두`**로 통일했습니다. [팝업](../src/ui/MainPopup.cpp)
- 아이템 아이콘(`m_icon`)을 헤더 바깥 왼쪽에서 헤더 내부(아이템 이름/베이스 바로 왼쪽, `42×42`)로 옮겨 아이콘 유무와 관계없이 헤더 띠가 팝업 전체 폭으로 좌우 대칭을 유지하도록 정리했습니다. [팝업](../src/ui/MainPopup.cpp)

**검증.** 경고 0건 Ninja 빌드, `ctest` 6개 스위트 전부 통과 (`test_core` 실데이터 캐시 84/84, `test_price_session` 11/11, `test_updater` 7/7, `test_badge_assets` 7/7, `test_presence` 8/8, `test_ui` 17/17). 1920×1080 오프스크린 렌더링으로 6L 삼중방어 갑옷(`660×729`), 결합+복제 마법봉 `괴로운 나뭇가지`(`660×911`, 기존 1045px 대비 -134px), 엘드리치+분열 장갑 `경악의 손바닥`(`660×767`, 기존 849px 대비 -82px, 헤더 내부 아이콘 좌우 대칭) 모두 정렬·1px 배지·무스크롤 표시를 확인했습니다.

### v0.0.58

- 단축키에 대상 게임(`공통` / `PoE1` / `PoE2`)을 지정할 수 있게 하고, 기본 아이템 검색 단축키를 **PoE1 `Alt+D` / PoE2 `Alt+E`**로 나눴습니다 (사용자 요청). 포그라운드 게임 창(PoE1/PoE2)에 맞는 단축키만 등록해 PoE2 WASD와 충돌하지 않습니다. 기존 v10 이하 설정의 기본 `Alt+E` `{Run}`은 자동으로 분리합니다. [설정](../src/core/Config.cpp) · [설정 창](../src/ui/SettingsDialog.cpp) · [앱](../src/app/Application.cpp)
- 시작 트레이 알림과 데이터 수신 중 안내 문구가 하드코딩된 `Ctrl + C`/`Alt+E` 대신 현재 설정된 `{Run}` 단축키(`Config::runShortcutHint()`)를 그대로 표시하도록 고쳤습니다. [설정](../src/core/Config.cpp) · [앱](../src/app/Application.cpp)
- 팝업을 드래그해 위치를 옮기면 새 좌표를 `Config.txt`(`popup_x`/`popup_y`, `popup_position="last"`)에 저장해 다음 검색과 재시작 후에도 같은 위치에 열리게 했습니다. [팝업](../src/ui/MainPopup.cpp) · [PopupPresence](../src/app/PopupPresence.cpp) · [앱](../src/app/Application.cpp)
- 팝업 상단 헤더 문양(작열의 총주교·세계 포식자·분열·결합·영향 6종)을 affix처럼 클릭해 개별 검색 조건을 켜고 끌 수 있게 바꿨습니다 (Orca 팀 3개 작업자 병렬 구현·통합). 합쳐져 있던 `엘드리치` 줄과 일반 장비의 `결합` 체크박스를 없애고 헤더 문양으로 통일했으며, 총주교·포식자·결합·분열의 기본값은 모두 꺼짐(`모두`, 클릭 시 `예`)으로 맞췄습니다. 분열·결합 문양은 게임 이름판처럼 양쪽 대칭으로 표시하고 공식 27×27 결합 문양을 추가했습니다. [팝업](../src/ui/MainPopup.cpp) · [검색 기본값](../src/core/SearchDefaults.cpp) · [쿼리](../src/core/QueryBuilder.cpp) · [엔드포인트](../src/net/Endpoints.cpp)
- 팝업 상단에서 `한국 서버 / 글로벌 서버` 콤보를 빼고 설정 창에서만 고르도록 단순화했습니다. 리그 콤보는 `설정` 버튼 옆으로 옮기고 프리셋 콤보에 `프리셋: 기본/정확/베이스` 표기를 넣었습니다. 옵션 영역의 고정 420px 스크롤 상한을 화면 사용 가능 높이 비례로 풀고 `FilterRow` 최소 높이 누락으로 생기던 불필요한 스크롤바도 고쳐, 어픽스가 많은 아이템도 한눈에 보이게 했습니다. [팝업](../src/ui/MainPopup.cpp) · [설정 창](../src/ui/SettingsDialog.cpp)

**검증.** 경고 0건 Ninja 빌드, `ctest` 6개 스위트 전부 통과 (`test_core` 실데이터 캐시 82/82, `test_price_session` 11/11, `test_updater` 7/7, `test_badge_assets` 6/6, `test_presence` 8/8, `test_ui` 14/14). 분열+총주교+포식자 장갑(`경악의 손바닥`)과 결합+복제 마법봉(`괴로운 나뭇가지`) 오프스크린 렌더링으로 상단 배치, 기본 꺼짐 문양, 스크롤 없는 전체 옵션 표시를 확인했습니다.

**남은 확인.** Windows 실기에서 PoE1(`Alt+D`) ↔ PoE2(`Alt+E`) 전환 시 단축키 재등록, 시작 트레이 안내 문구, 팝업 드래그 후 재시작 위치 복원, 헤더 문양 클릭 토글 확인.

### v0.0.57

- 소환장 등급 콤보의 "등급 이상 (넓게)"를 "등급 이상 +"로 줄였습니다 (사용자 요청). 일반 아이템 범위 콤보와 같이 꼬리표를 빼서 폭을 맞췄고, 뜻은 툴팁에 남겼습니다. [팝업](../src/ui/MainPopup.cpp)
- 아키텍처 심화 (Orca 팀 3개 작업자 병렬 구현·통합): 런타임 동작·요청 수·캐시 정책은 유지하고 `Application.cpp`를 약 1,510줄에서 931줄로 줄였습니다.
  - **시세 조회 세션 통합**: `TradePort` 이음매 뒤에 `PriceSession`을 두어 환율 선요청/대기자/60초 재시도, 1분 결과 캐시, 교환+일반 병합·요약 선택, 페이지 추가 조회, 5곳에 중복돼 있던 취소/초기화 규칙을 한곳으로 모았습니다. `MainPopup::priceAddRow`는 문자열 목록 대신 `PriceRow` 값 타입을 받아 `agoText`를 뺀 필드로 `×N` 묶기 키를 계산합니다. [TradePort](../src/net/TradePort.h) · [PriceSession](../src/net/PriceSession.cpp) · [팝업](../src/ui/MainPopup.cpp)
  - **검색 필터 편집·스냅샷 통합**: 일반 값 범위(`applyRange`)와 소환장 등급(`applyWarrantTier`) 전이를 분리하고, `MainPopup`의 9개 개별 게터를 `SearchSnapshot` 하나로 통합해 `RequestContext` 중복 조립과 위젯 인덱스 2회 병합을 없앴습니다. [SearchDefaults](../src/core/SearchDefaults.cpp) · [팝업](../src/ui/MainPopup.cpp)
  - **단일 쿼리 조립**: `makeRequest` + 55필드 중간 레코드 `SearchRequest` + `QueryBuilder::build` 체인을 `buildTradeQuery` 하나로 축약해 이름/베이스 전송 판정과 번역 폴백 불일치, 호출자별 DB 재선택, `pts_cli` 리그 누락을 해결했습니다. [QueryBuilder](../src/core/QueryBuilder.cpp) · [CLI](../tools/pts_cli.cpp)
  - **팝업 표시·포커스 정책 통합**: 위치 계산, `WS_EX_NOACTIVATE`/활성화 전환, Esc 전역 단축키, 바깥 클릭 감시, 모달 후 복원(`afterModalClosed`)을 `PopupPresence`로 모으고 `StubPlatform` 테스트 훅으로 리눅스 테스트를 붙였습니다. [PopupPresence](../src/app/PopupPresence.cpp) · [StubPlatform](../src/platform/stub/StubPlatform.cpp)
  - **업데이터 생명주기 통합**: 최신 릴리즈 추적, 구버전 zip 무효화, 중복 설치 방지, 팝업 열림 대기 재시도 상태 기계를 `Updater` 내부로 옮기고 주입 가능한 훅으로 네트워크 없이 테스트합니다. [Updater](../src/net/Updater.cpp)

**검증.** 경고 0건으로 Ninja 빌드 후 `ctest` 5개 스위트 전부 통과 (`test_core` 81/81 실데이터 캐시 통과·스킵 0, `test_price_session` 11/11, `test_updater` 7/7, `test_presence` 7/7, `test_ui` 11/11), `pts_cli` 리그별 `split` 필터 출력 및 오프스크린 소환장 팝업 렌더링 확인.

**남은 확인.** Windows MSVC CI 빌드 및 실기 확인(WinPlatform 포커스/Esc/바깥 클릭, 실제 업데이트 흐름).

### v0.0.56

- 옵션 값 범위 콤보(일치 / -10% / -20%)를 맨 위 줄에서 결합·수정 가능·영향·타락 줄로 옮겼습니다 (사용자 요청). 콤보 폭은 글자에 맞추고, "(넓게)" 꼬리표를 빼서 줄였습니다. 맨 위 줄에는 프리셋 콤보만 남습니다. 소환장의 등급 콤보도 같은 자리에 나옵니다. [팝업](../src/ui/MainPopup.cpp)

**검증.** 코어 테스트 79개, UI 테스트 11개가 통과했습니다. 콤보가 가장 많은 고유 무기(결합, 수정 가능, 범위, 영향 2개, 삿된, 타락)를 오프스크린으로 찍어 최소 폭 660px 안에 들어가는 것을 확인했습니다.

### v0.0.55

- 게임이 내려가 있을 때 팝업이 Esc 로 닫히지 않던 문제를 고쳤습니다 (사용자 제보). 게임 위에 띄운 팝업은 포커스를 뺏지 않는 창(WS_EX_NOACTIVATE)이라, 게임을 내린 뒤 팝업을 눌러도 활성화되지 않아 Esc 가 팝업에 들어가지 않았습니다. 이제 게임이 앞에 없으면 팝업을 보통 창으로 되돌려 클릭하면 활성화됩니다. 트레이로 다시 열 때 Windows 가 창 전환을 막으면 앞 창의 입력 스레드에 잠깐 붙어서 전환합니다. [앱](../src/app/Application.cpp) · [Windows](../src/platform/win/WinPlatform.cpp)
- 용병 소환장의 `재의 전령` 이 숫자 그룹에 두 번 들어가는 것은 정상입니다. 거래소 데이터에 같은 이름의 기술 id 가 둘(`skill_44334`, `skill_31201`) 있고 아이템 글로는 구분할 수 없어 둘 중 하나를 찾습니다. 실측: 우물의 군목은 `skill_31201` 만 매물이 있고, `skill_44334` 는 다른 빌드에서 1285건 나옵니다.

**검증.** UI 테스트 `escClosesPopupFromChildFocus` 추가: 팝업 안 콤보, 입력칸, 시세 표에 포커스가 있어도 Esc 로 닫히는지 확인합니다. 코어 테스트 79개, UI 테스트 11개가 통과했습니다. Windows 전용 코드는 CI 빌드로 확인합니다.

**남은 확인.** Windows 실기에서 게임을 내린 상태로 팝업을 눌러 Esc, 트레이로 다시 연 뒤 Esc.

### v0.0.54

- 용병 소환장의 보조 기술 줄을 기본으로 꺼 두고 스킬만 체크합니다 (사용자 결정). 보조 기술을 전부 요구하면 같은 용병이 거의 없어 매물이 0 에 가까웠습니다 (실측: 악명 높은 독성학자는 넓게로도 0, 스킬만 40). 이제 빌드+스킬 매물에서 시작해 값어치 있는 보조 기술만 체크해 좁힙니다. 등급 콤보는 체크한 보조 기술에만 적용됩니다. [파서](../src/core/ItemParser.cpp) · [팝업](../src/ui/MainPopup.cpp)

**검증.** 코어 테스트 `mercenaryWarrant` 가 기본 체크(스킬만)와 기본 쿼리에 count 그룹이 없는 것을 확인하고, 보조 기술을 모두 켠 경우의 등급 모드 검사는 그대로 유지합니다. 코어 테스트 79개, UI 테스트 10개가 통과했습니다.

### v0.0.53

- PoE1 용병 소환장 검색을 넣었습니다 (사용자 요청). 지금까지는 "용병 소환장" 종류만 검색해 빌드와 스킬이 다른 매물이 섞였습니다. [파서](../src/core/ItemParser.cpp) · [검색 조건](../src/core/SearchDefaults.cpp) · [쿼리](../src/core/QueryBuilder.cpp) · [팝업](../src/ui/MainPopup.cpp)
  - `빌드: X` 줄로 거래소 종류(`{option: 빌드 id, discriminator: mercenary_warrant}`)를 찾습니다. 악명 높은 빌드도 별도 종류입니다.
  - 구분선 사이 첫 줄은 스킬, 나머지 `X (등급: N)` 줄은 그 스킬의 보조 기술입니다. 거래소 `mercenary` 옵션(`X (N등급)`)으로 바꿔 줄마다 옵션 행을 만듭니다. 보조 기술은 `└` 와 T1~T3 로 표시합니다.
  - 스킬은 모두 AND 조건입니다. 보조 기술은 count 그룹 하나로 묶습니다. 거래소 쿼리로는 보조 기술이 어느 스킬에 붙었는지 지정할 수 없고, 로그인하지 않은 요청은 AND 1개 + count 3개를 넘으면 "쿼리가 너무 복잡합니다" 오류가 나기 때문입니다.
  - 범위 콤보가 소환장에서는 등급 조건으로 바뀝니다: 등급 정확히(같은 등급 id 만) / 등급 이상(기본, 같거나 높은 등급 id, 보조 기술 전부) / 등급 이상 (넓게)(2개까지 빠져도 됨). 프리셋 콤보는 숨깁니다. 보조 기술 행을 끄면 필요 개수가 하나 줄어듭니다.
  - 한 그룹 안에 같은 id 가 두 번 들어가면 "Invalid stat hash type" 오류가 나서 id 를 중복 제거합니다. 같은 이름 id 가 둘인 스킬(재의 전령 등)은 count min 1 그룹으로 보냅니다.
  - "영문 복사" 버튼(소환장에서만 보임): 영문 거래소 데이터로 빌드, 용병 레벨, 스킬, 보조 기술을 영문 게임 문구(`Build: Bloodletter`, `Greater Multistrike (Tier: 3)` 등)로 바꿔 클립보드에 넣습니다. 영문 시세 사이트에 붙여 넣는 용도입니다. 용병 이름과 설명 문단은 번역할 데이터가 없어 뺍니다.
  - "거래소에서 찾기"는 팝업과 같은 조건으로 엽니다.

**검증.** 소환장 3개(사혈자, 우물의 군목, 악명 높은 독성학자)를 고정 파일로 넣었습니다. 코어 테스트 `mercenaryWarrant`: 종류/구분자, 스킬 6개, 모든 줄 매칭, AND id 중복 없음, count 그룹 id 가 AND 와 안 겹침, 모드별 필요 개수(사혈자 11/11/9), 보조 기술 하나 끄면 1 감소, 영문 문구 형식. UI 테스트 `warrantPopupControls`: 등급 콤보 3단계, 프리셋 숨김, 영문 복사 버튼은 소환장에서만 보임. 코어 테스트 79개, UI 테스트 10개가 통과했습니다. 카카오 Covens 실측(즉시 구입): 빌드+스킬만 사혈자 126 / 독성학자 40 / 군목 1463, 등급 이상(기본) 4 / 0 / 3, 넓게 34 / 0 / 97. 영문(GGG) 거래소도 같은 개수였습니다.

**남은 확인.** 다른 빌드 소환장(사용자가 샘플 추가 예정), 영문 복사 문구를 영문 시세 사이트에 붙여 넣었을 때 인식되는지.

### v0.0.52

- 환율을 프로그램 시작 시 미리 받아 둡니다 (사용자 제안). 전에는 첫 시세 조회 때 환율 요청 2개(디바인, 엑잘티드/카오스)를 다 받은 뒤에야 검색을 시작해서 첫 조회가 약 1.9초 걸렸습니다. [앱](../src/app/Application.cpp)
  - `prefetchRates()`: 게임 데이터를 읽은 직후, 설정 저장 뒤(`applyConfig`), 팝업에서 리그를 바꿨을 때 PoE1·PoE2 환율을 받아 둡니다. 서버가 자동이면 아이템 언어를 아직 모르므로 시스템 언어로 짐작합니다 (한국어면 한국 서버).
  - 시세 조회는 받아 둔 환율이 있으면 30분이 지났어도 기다리지 않고 바로 검색합니다. 오래된 환율은 뒤에서 새로 받고 다음 조회부터 씁니다. 한 번도 못 받았을 때만 환율을 기다립니다 (이미 받는 중이면 그 요청에 합류).
  - 주기 타이머는 두지 않았습니다. 게임을 안 하는 동안 요청을 보내지 않습니다.

**검증.** 코어 테스트 78개, UI 테스트 9개가 통과했습니다. 오프스크린에서 임시 시각 기록으로 확인했습니다. 시작 직후 환율 요청이 나가고, 두 번째 아이템은 조회 즉시(0ms) 검색을 시작했습니다. 카카오 PoE2 Standard 는 일괄 교환 매물이 0건이라(securable/online 모두) 환율이 비는데, 서버 사정이고 이번 변경과 무관합니다 (60초 뒤 재시도 규칙 그대로).

**남은 확인.** Windows 실기에서 첫 조회가 빨라졌는지.

### v0.0.51

- 설정 창 기본 탭의 GitHub 아이콘과 라이선스 안내 문구를 GitHub 뱃지 버튼 하나로 바꿨습니다 (사용자 요청). 라이선스·상표 고지는 README 와 `THIRD_PARTY_NOTICES.md`, 배포 zip 에만 둡니다. [설정 창](../src/ui/SettingsDialog.cpp)
- 속도 측정 기록 (리눅스 Release 빌드, 오프스크린, 임시 계측 후 되돌림): 시작 시 데이터 로드 PoE1 약 445ms + PoE2 약 165ms (UI 스레드), RSS 43MB → 데이터 로드 후 127MB (옵션 매칭 데이터가 약 24MB·270ms 차지). 아이템 파싱 약 1ms, 팝업 표시 첫 회 약 70ms·이후 약 9ms. 첫 시세 조회는 환율(일괄 교환 2건)을 먼저 받느라 약 1.9초, 환율 캐시 뒤에는 약 1.0초.

**검증.** 코어 테스트 78개, UI 테스트 9개가 통과했습니다. 설정 창을 오프스크린으로 찍어 뱃지를 확인했습니다.

### v0.0.50

- PoE2 리그 콤보에 설정된 리그 하나만 나오던 문제를 고쳤습니다 (사용자 제보). v0.0.34 에서 콘솔 중복을 빼려고 realm 이 "pc" 인 리그만 남겼는데, PoE2 거래소는 realm 을 "poe2" 로 줘서 목록이 통째로 비었습니다. 이제 콘솔(xbox/sony)만 빼고 나머지는 남깁니다. [리그 목록](../src/core/TradeDb.cpp)

**검증.** `leaguesPcOnlyNoDuplicates` 에 PoE2 목록 확인(Standard, Hardcore 포함, 4개 이상, 중복 없음)을 넣었습니다. 받아 둔 PoE2 리그 데이터 6개가 모두 realm "poe2" 인 것을 확인했습니다. 코어 테스트 78개, UI 테스트 9개가 통과했습니다.

**남은 확인.** Windows 실기 PoE2 팝업에서 리그 콤보에 Standard 등이 나오는지.

### v0.0.49

- 아이템 검색({Run}) 기본 단축키를 Alt+D 에서 Alt+E 로 바꿨습니다 (사용자 결정). PoE2 는 WASD 로 이동하므로 D 가 게임 입력과 겹칩니다. 설정 버전 10 이전에 예전 기본값(Alt+D) 그대로인 설정은 Alt+E 를 다른 단축키가 쓰지 않을 때만 옮깁니다. 직접 바꾼 키(예: Ctrl+C)는 그대로 둡니다. [설정](../src/core/Config.cpp)
- 설정 창 안내문, 데이터 준비 중 알림, README 의 단축키 표기를 Alt+E 로 바꿨습니다.

**검증.** `runHotkeyMigration` 에 v10 이전 사례 3가지(Alt+D → Alt+E, Alt+E 가 이미 쓰이면 유지, Ctrl+C 유지)와 기본값 Alt+E 확인을 넣었습니다. 코어 테스트 78개, UI 테스트 9개가 통과했습니다.

**남은 확인.** Windows 실기 PoE2 에서 Alt+E 가 게임에 먹히지 않고 검색되는지.

### v0.0.48

코드 감사(사용자 요청). 다른 회사 모델 둘에게 읽기 전용으로 나눠 맡겼습니다: Sol 6.2 high(src/core, src/ui), Neon high(src/app, src/net, src/platform, main.cpp, 설치/CI). 리더가 지적마다 재현 테스트를 먼저 만들고, 수정을 빼면 실패하는 것을 확인한 뒤 고쳤습니다.

코어/팝업 (Sol):
- 희귀도 조건을 끄면 고유 아이템 이름이 검색에서 빠지던 문제. 희귀도를 안 보내도 고유면 이름을 보냅니다. [QueryBuilder](../src/core/QueryBuilder.cpp)
- 범위(일치/-N%)를 바꾸면 손으로 바꾼 체크가 초기화되던 문제. 지금 체크 상태를 유지하고 최소/최대만 다시 계산합니다. [팝업](../src/ui/MainPopup.cpp)
- PoE2 경로석에 아이템 레벨 줄이 두 번 나오던 문제. [파서](../src/core/ItemParser.cpp)
- 일치 프리셋에서 "분열 아님" 조건을 끌 수 없던 문제. [SearchDefaults](../src/core/SearchDefaults.cpp)
- 이름·베이스를 둘 다 끈 분류 검색인데도 번역 실패로 서버가 바뀌던 문제. 글자를 실제로 보낼 때만 번역합니다.
- 한국어 경로석이 PoE1으로 판정되던 문제. 분류 이름을 영어로 바꿔 비교합니다. [Keywords](../src/core/Keywords.cpp)
- 같은 가격·판매자의 일반/교환 줄이 ×N으로 합쳐지던 문제. 등록 시간을 뺀 모든 칸과 가격으로 묶습니다.
- 가격 메모가 12.25 를 12.3 으로 반올림하던 문제. 소수 넷째 자리까지 그대로 씁니다. [PriceSummary](../src/core/PriceSummary.cpp)
- 새 아이템을 띄워도 이전 결과의 "더 불러오기" 상태가 남아, 빈 표에서 휠을 굴리면 요청이 나가던 문제.
- 자동 체크 최소 레벨 규칙이 부분 문자열로 맞춰져 `Fingerless Silk Gloves(84)`가 `Silk Gloves`에도 걸리던 문제. 베이스 이름을 정확히 비교합니다. [CheckedStore](../src/core/CheckedStore.cpp)
- 설정 JSON에서 끝 쉼표 뒤에 `//` 주석이 있으면 읽지 못하던 문제. [JsonUtil](../src/core/JsonUtil.cpp)

앱/네트워크/Windows (Neon):
- 교환 응답이 JSON이 아니면(차단 페이지 등) 빈 결과가 캐시되고 오류도 안 보이던 문제. 형식을 검사해 오류로 알립니다. [TradeClient](../src/net/TradeClient.cpp)
- fetch 결과의 이름에 붙은 `<<set:MS>>` 태그를 떼지 않아 아이콘 학습이 어긋나던 문제.
- 거래소 웹 열기 주소에서 `+`, `%` 가 인코딩되지 않아 서버가 다른 글자로 읽던 문제. [Endpoints](../src/net/Endpoints.cpp)
- 업데이트 적용이 겹쳐 두 번 설치될 수 있던 문제, 더 새 버전이 나와도 이전에 받은 zip을 쓰던 문제, 받는 중에 설치를 누르면 엉뚱한 경고가 뜨던 문제. 설치 실패 시 임시 폴더를 지웁니다. [앱](../src/app/Application.cpp) · [Updater](../src/net/Updater.cpp)
- 데이터 폴더가 없으면 잠금 파일을 못 만들어 "이미 실행 중"이 잘못 뜨던 문제. 시작 시 폴더를 만듭니다. 로그 기록을 잠금으로 보호합니다. [main](../src/main.cpp)
- 첫 시세 조회 중 팝업을 닫았다 다시 열면 "시세 확인중..."에 멈춰 있던 문제. 취소 안내를 띄우고 클릭하면 다시 조회합니다.
- 화면 정보를 못 얻으면 팝업 위치 계산에서 죽을 수 있던 문제.
- 오른쪽 Alt/Ctrl/Win 을 보낼 때 확장 키 플래그가 빠지던 문제. [WinPlatform](../src/platform/win/WinPlatform.cpp)

고치지 않은 지적: 요청 한도 기록 시점(보낸 시각 기준, 의도한 설계), `{Run}`이 클립보드를 비우는 것(의도한 동작), 쓰기 권한 없는 설치 폴더용 zip 대체 경로.

구조 개선 제안(이번엔 적용 안 함, 가볍고 빠르게 원칙에 맞춰 필요할 때만): Application.cpp에서 시세 조회를 PriceController로 분리, 팝업 편집 상태를 ItemFilterState 하나로 통일, ItemParser::parse를 단계별 함수로 분리, 시세 줄을 문자열 목록 대신 작은 값 타입으로.

**검증.** 코어 테스트 `auditCoreFixes`, `auditNetFixes`, UI 테스트 `auditPopupFixes`를 더했습니다. 수정을 하나씩 빼고 돌려 각각 실패하는 것을 확인했습니다. 코어 테스트 78개, UI 테스트 9개가 통과했습니다. 확장 키 수정은 Windows 전용이라 CI 빌드로만 확인합니다.

**남은 확인.** Windows 실기에서 단축키(오른쪽 Alt 조합), 업데이트 한 번만 설치되는지, 범위 바꿀 때 체크 유지.

### v0.0.47

- 설정 창 기본 탭 맨 아래에 GitHub 아이콘 버튼을 넣었습니다. 누르면 저장소(`PTS_HOMEPAGE_REPO`, 기본 XzP9myVYk6/poe-trade-search)를 엽니다. 아이콘은 Octicons `mark-github`(MIT)를 64px PNG로 한 번 그려 리소스에 넣었습니다. Qt SVG 모듈은 링크하지 않습니다. [설정 창](../src/ui/SettingsDialog.cpp)
- 라이선스 고지를 정리했습니다 (사용자 요청).
  - 설정 창: GPL-3.0, 원본 phiDelPark/PoeTradeSearch, Qt 6(LGPL-3.0), 옵션 매칭 데이터(MIT), 오픈소스 고지 링크, Path of Exile 상표·무관 고지.
  - 새 [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md): 원본, Qt 6 LGPL-3.0(동적 링크, 소스 위치, Qt 안의 다른 라이브러리), VC++ 런타임, 내려받는 데이터, 아이콘, 상표.
  - 배포 zip/설치 파일에 `THIRD_PARTY_NOTICES.md`와 `LGPL-3.0.txt`(packaging/licenses)를 같이 넣습니다. TLS는 Windows schannel 백엔드라 OpenSSL은 배포하지 않습니다(v0.0.46 zip 확인).
  - README 라이선스 절에 고지 문서 링크를 더했습니다.

**검증.** UI 테스트 `settingsDialog...`에 GitHub 버튼(아이콘 있음)과 고지 링크 확인을 더했습니다. 코어 테스트 76개, UI 테스트 8개가 통과했습니다. 오프스크린으로 설정 창 아래쪽을 찍어 배치를 확인했습니다.

**남은 확인.** Windows 다크 테마에서 GitHub 아이콘과 링크 색이 잘 보이는지, 배포 zip에 고지 파일 2개가 들어갔는지.

### v0.0.46

- 영향 콤보(쉐이퍼·엘더·십자군·대속자·사냥꾼·전쟁군주) 항목 앞에 이름판 배지와 같은 문양을 붙였습니다 (사용자 요청). 문양을 못 받으면 영향 엑잘티드 오브 아이콘을 씁니다. 아이콘은 PoE1 아이템을 처음 띄울 때 한 번만 요청하고, 받은 파일은 아이콘 캐시(`data/cache/icons`)에 남아 다음 실행부터는 바로 붙습니다. [팝업](../src/ui/MainPopup.cpp) · [앱](../src/app/Application.cpp)
- 결합 아이템은 게임 이름판에도 문양이 없어 배지를 붙이지 않습니다 (기존 동작 유지).

**검증.** UI 테스트 `influenceComboIcons` 추가: 문양 파일을 넣으면 두 영향 콤보의 해당 항목에만 아이콘이 붙는지 확인합니다. 코어 테스트 76개, UI 테스트 8개가 통과했습니다. 오프스크린에서 쉐이퍼·사냥꾼 반지를 띄워 콤보 문양을 확인했습니다.

**남은 확인.** Windows 실기에서 콤보 펼침 목록의 아이콘 표시.

### v0.0.45

- 팝업을 더 작게 만들었습니다 (사용자 요청).
  - 맨 아래 "거래소에서 찾기 / 닫기" 버튼 줄을 없앴습니다. 거래소 버튼과 새로고침(아이콘만)은 시세 상태 줄 오른쪽으로 옮겼습니다. 닫기 버튼은 뺐습니다. 팝업은 Esc 나 게임 화면 클릭으로 닫힙니다. [팝업](../src/ui/MainPopup.cpp)
  - DPS 종류가 하나뿐인 무기(물리만, 원소만)는 같은 값을 반복하던 "DPS" 줄을 숨깁니다. 이때 자동 체크는 해당 물리/원소 DPS 줄에 걸립니다. 혼종이나 혼돈 피해가 있으면 전과 같이 "DPS" 줄을 보여 줍니다. [파서](../src/core/ItemParser.cpp)
- 결합·수정 가능 체크박스를 왼쪽, 영향·삿된·변이·타락 콤보를 오른쪽에 모았습니다 (사용자 요청).

**검증.** 코어 테스트 76개(물리 전용 쇠뇌는 "DPS" 줄 없이 물리 DPS 가 체크되고, 혼합 검은 "DPS" 줄이 남는 검사 추가), UI 테스트 7개가 통과했습니다. 오프스크린에서 고유 갈퀴(물리 전용)와 초대장(일반+교환)을 띄워 버튼 배치와 높이(약 800px)를 확인했습니다.

**남은 확인.** Windows 실기에서 상태 줄 버튼 배치와 새로고침 강조 표시.

### v0.0.44

- 일괄 교환되는 아이템(화폐·조각·초대장 등)은 일반 검색과 일괄 교환을 **함께** 조회해 한 목록에 보여 줍니다 (사용자 제안). 목록에 "구분" 열을 두어 일반/교환으로 표시합니다. 교환은 카오스(PoE2 엑잘티드)로 사는 매물을 보고, 그 아이템이 기준 화폐 자체면 디바인으로 봅니다. 즉시 구입으로는 쌓이는 화폐가 일반 검색에 거의 나오지 않아(실측: 디바인·연금술 0건) 교환을 빼면 화폐 시세가 비기 때문입니다. [시세 조회](../src/app/Application.cpp)
- 팝업의 교환 화폐 콤보 두 개를 뺐습니다. 요약은 "일반 추정 · 교환 1개 ≈ X", 일반 매물이 없으면 교환 요약만 보여 줍니다. 건수는 "20/2379 검색 · 교환 12건" 형태입니다.
- 설정 기본 탭에 "교환 매물도 함께 조회" 체크(기본 켬, `exchange_search`)를 넣었습니다. 끄면 일반 검색만 합니다. 거래소에서 찾기는 쌓이는 아이템이고 이 설정이 켜져 있을 때만 교환 페이지를 엽니다.

**검증.** 코어 테스트 76개(설정 저장·교환 지불 화폐 테스트 추가), UI 테스트 7개(교환 콤보 테스트 삭제)가 통과했습니다. 오프스크린 실조회: 절규하는 초대는 교환 12건 + 일반 2379건이 한 목록에 구분 표시되고, 연금술의 오브는 일반 0건이라 교환 11건만 표시되었습니다.

**남은 확인.** Windows 실기에서 요청 제한 대기 중 두 조회가 이어지는지.

### v0.0.43

- 쌓이지 않는 교환 아이템(절규하는 초대 같은 초대장 등)은 기본으로 일반 검색을 합니다 (사용자 요청). 일괄 교환은 매물이 적어 이상값(9c, 10c) 하나에 추정가가 흔들렸습니다. 카카오 실측으로 즉시 구입 기준 절규하는 초대는 교환 13건, 일반 검색 2467건이었습니다. 쌓이는 화폐(신성한 오브, 에센스, 화석 등)는 즉시 구입 일반 검색 매물이 0건이라 지금처럼 교환 시세가 기본입니다. 교환 콤보는 그대로 남아 있어 직접 고르면 교환 시세도 볼 수 있습니다. [팝업](../src/ui/MainPopup.cpp)

**검증.** UI 테스트 `exchangeDefaultOnlyForStackable` 추가: 스택 크기가 없는 초대장은 교환 화폐가 비어(일반 검색) 있고, 스택 크기가 있는 화폐는 카오스 오브가 기본인지 확인합니다. 수정을 빼면 실패하는 것을 확인했습니다. 코어 테스트 75개, UI 테스트 8개가 통과했습니다.

**남은 확인.** Windows 실기에서 초대장 일반 검색 결과와 추정가.

### v0.0.42

- 방어구의 Q20 방어 수치(방어도/회피/에너지 보호막)를 기본으로 켜지 않습니다 (사용자 결정). 지금까지는 방어 종류가 하나뿐인 베이스면 그 수치를 켜고, 수치에 들어간 로컬 방어 옵션(방어도 #% 증가 등)은 체크를 껐습니다. Q20 수치는 로컬 % 옵션 수치에 따라 크게 달라져서 비슷한 매물이 많이 빠졌습니다. 이제 방어 수치는 사용자가 켤 때만 걸고, 로컬 방어 옵션도 다른 옵션처럼 그대로 둡니다. 무기 DPS 자동 체크는 그대로입니다. [파서](../src/core/ItemParser.cpp)

**검증.** `aptRules`: 회피만 있는 장갑에서 회피 속성이 꺼져 있는지 확인합니다. `groupedNumbersAndQuality`: 방어 속성이 기본으로 꺼져 있는지, 켜면 Q20 값(648, 1043)이 그대로 들어가는지 확인합니다. 코어 테스트 75개, UI 테스트 7개가 통과했습니다.

### v0.0.41

- 주얼의 타락 기본값이 빠져 있던 문제를 고쳤습니다 (사용자 제보: 분열 심연 주얼 시세가 5카오스~수 디바인으로 벌어짐). 타락 아닌 아이템이면 타락 매물을 빼는 기본값이 장비·플라스크·젬·지도에만 적용되고 주얼은 "모두"로 검색했습니다. 분열 생명력 심연 주얼은 제작 베이스라 타락된 매물은 수 카오스, 타락 안 된 매물은 1 디바인 이상입니다. 이제 주얼도 아이템 상태대로 타락 필터를 겁니다. [파서](../src/core/ItemParser.cpp)

**검증.** 카카오 거래소에 같은 조건으로 비교 조회했습니다: 기존(타락 모두) 437개, 최저 5카오스부터 타락 매물 5개 / 타락 제외 394개, 최저 100카오스 다음 1 디바인. 아이템 레벨 85 조건은 결과에 거의 영향이 없었습니다(432개, 최저 그대로). 코어 테스트 `aptRules` 에 주얼 타락 기본값 검사를 넣었고, 수정을 빼면 실패하는 것을 확인했습니다. 코어 테스트 75개, UI 테스트 7개가 통과했습니다.

### v0.0.40

- 은신처(`/hideout`) 기본 단축키를 F2 에서 F5 로 바꿨습니다 (사용자 요청). 로그아웃(`/exit`)은 원래대로 F4 입니다. 기존 설정은 설정 버전 9 로 올리면서, 은신처가 예전 기본값 F2 그대로이고 F5 가 비어 있을 때만 F5 로 옮깁니다. 직접 다른 키로 바꿨거나 F5 를 이미 쓰는 설정은 건드리지 않습니다. [설정](../src/core/Config.cpp)

**검증.** 코어 테스트 `hideoutHotkeyMigration` 추가 (F2 → F5, F5 사용 중이면 유지, 다른 키면 유지, 기본값 F5/F4). 코어 테스트 75개, UI 테스트 7개가 통과했습니다.

### v0.0.39

- 설정 창의 단축키·자동 체크 탭 안내문과 버전 정보 글자가 다크 테마에서 거의 보이지 않던 문제를 고쳤습니다. `palette(mid)` 색이 어두운 배경과 같아졌습니다. 읽히는 보조 회색(#b4b4b4)으로 바꾸고 줄바꿈을 켰습니다. [설정 창](../src/ui/SettingsDialog.cpp)
- 개발 문서 맨 위에 "가볍고 빠르게" 원칙을 적었습니다.

**검증.** 코어 테스트 74개, UI 테스트 7개가 통과했습니다. 설정 창 세 탭을 오프스크린으로 찍어 안내문 줄바꿈을 확인했습니다 (테스트 환경은 밝은 테마).

### v0.0.38

- 앱 전체 글꼴을 맑은 고딕으로 지정했습니다 (사용자 요청). 지정하지 않으면 Qt 6 Windows 기본(Segoe UI)이라 영문·숫자는 Segoe UI, 한글은 맑은 고딕으로 섞여 보였습니다. 맑은 고딕이 없으면 나눔고딕 → Noto Sans KR 순으로 씁니다. 크기는 시스템 기본 그대로입니다. [main](../src/main.cpp)

**검증.** 코어 테스트 74개, UI 테스트 7개가 통과했습니다. 리눅스(맑은 고딕 없음)에서는 나눔고딕으로 그려지는 것을 오프스크린으로 확인했습니다.

**남은 확인.** Windows 에서 맑은 고딕으로 표시되는지.

### v0.0.37

- 최근 아이템 ◀/▶ 기능(v0.0.33)을 사용자 결정으로 뺐습니다. 버튼, 아이템 기억(`ItemHistory`), 관련 테스트를 지웠고 팝업 위치 유지 인자도 정리했습니다. [앱](../src/app/Application.cpp) · [팝업](../src/ui/MainPopup.cpp)

**검증.** 코어 테스트 74개(히스토리 테스트 1개 삭제), UI 테스트 7개가 통과했습니다. 오프스크린에서 지도 → 갈매기 순서로 띄워 버튼이 없어진 상단과 펼쳐진 옵션 영역을 확인했습니다.

### v0.0.36

- 옵션 영역이 다시 2줄 높이로 눌리던 문제를 근본적으로 고쳤습니다 (리더 직접). v0.0.32 는 팝업을 띄우는 순간 한 번만 창 높이를 맞췄습니다. Windows 에서 새 옵션 줄이 그 뒤에 보이거나, 떠 있는 상태에서 옵션 줄을 다시 그리면(프리셋/범위/히스토리 등) 창은 그대로이고 옵션 영역만 최소 높이(34px)로 눌렸습니다. 이제 띄운 직후 대기 중인 이벤트가 처리된 뒤 한 번 더 맞추고, 떠 있는 동안 옵션 줄이 바뀔 때마다 다시 맞춥니다. 커진 창이 화면 아래로 나가면 위로 올립니다. [팝업 크기](../src/ui/MainPopup.cpp)

**검증.** UI 테스트 `popupGrowsForManyRows` 추가: 떠 있는 팝업에 옵션 10줄 아이템을 띄우면 창이 커지고 옵션 영역이 최대 높이까지 펼쳐지는지 확인합니다. 다시 맞춤을 빼면 창이 479px 에 머물러 실패하는 것으로 재현을 확인했습니다. 코어 테스트 75개, UI 테스트 7개가 통과했습니다.

**남은 확인.** Windows 실기에서 같은 상황(옵션 많은 아이템)으로 확인.

### v0.0.35

- 리그 목록이 세 번씩 나오던 문제를 고쳤습니다 (리더 직접). 거래소 `leagues` 응답이 같은 리그를 PC/Xbox/PlayStation 용으로 따로 주는데 그대로 썼습니다. 데이터를 읽을 때 PC(`realm=pc`)만 남기고 중복을 뺍니다. 설정 창 리그 콤보도 같이 고쳐졌습니다. [거래소 데이터](../src/core/TradeDb.cpp)
- 팝업 위 리그 이름을 콤보박스로 바꿨습니다. 누를 수 있다는 걸 알기 어려웠습니다. 고르면 설정에도 저장합니다. 창 이동은 상단의 빈 곳을 끌면 됩니다. [팝업](../src/ui/MainPopup.cpp)
- 최근 아이템 ◀/▶ 버튼은 최근 아이템이 두 개 이상일 때만 보이고, 툴팁에 용도를 적었습니다.

**검증.** 코어 테스트 75개(리그 중복 검사 추가), UI 테스트 6개가 통과했습니다. 오프스크린에서 지도 → 반짝이 반지 순서로 띄워 리그 콤보와 ◀ 버튼을 확인했습니다.

**남은 확인.** 사용자 스샷에서 리그 메뉴를 연 순간 아이템 이름 칸이 비어 보였습니다. 오프스크린에서는 재현되지 않았고, 예전 리그 메뉴는 띄울 때 창을 강제로 활성화했는데 이번에 그 메뉴를 없앴습니다. 다시 생기면 상황을 확인해야 합니다.

### v0.0.34

- 정복자 시타델 지도를 찾지 못하던 문제를 고쳤습니다 (리더 직접). 고급 복사 줄 `지도에 바란의 시타델(...) 등장`의 `(...)` 때문에 거래소 옵션(`implicit.stat_2563183002`, 선택지 1=바란/2=베리타니아/3=알-헤즈민/4=드록스)과 글자가 맞지 않았습니다. 옵션 줄에서 `(...)`를 지우고 매칭합니다. [파서](../src/core/ItemParser.cpp)
- 지도의 고정 옵션(정복자 시타델, 태초자의 기억 등)을 기본으로 켭니다. 지도 가치를 정하는 옵션인데 꺼져 있어서 T16 희귀 지도 전체(10,000건)가 검색됐습니다.

**검증.** 사용자가 보낸 `금단의 노고` 지도로 카카오 Covens 조회: 바란 시타델 + 태초자 조건 333건 (예전 조건 없음 10,000건). 코어 테스트 74개, UI 테스트 6개가 통과했습니다.

### v0.0.33

팀원 두 명이 먼저 읽기 전용 점검(코어: Sol / UI·앱·네트워크·Windows: Neon)을 하고, 사용자가 판매자 계정 복사를 뺀 전부를 승인했습니다. 세 갈래(코어 버그: Sol, 앱 버그: Neon, 기능: Sol)로 나눠 각자 worktree 에서 고쳤고, 리더가 리뷰·머지(충돌 2곳 해결)·통합 검증을 했습니다.

**코어 (검색 조건/시세 추정)** [파서](../src/core/ItemParser.cpp) · [검색 조건](../src/core/SearchDefaults.cpp) · [추정](../src/core/PriceEstimate.cpp)
- 분열 저항이 총 저항(`pseudo_total_resistance`)으로 바뀌던 문제. 분열·정확 프리셋 원본 옵션은 합산에서 뺍니다. 카카오 실측 10,000건(상한) → 90건.
- 천 단위 쉼표(`414-1,043`)를 피해·방어 숫자에서 처리합니다. PoE2 석궁 pDPS 428 → 1502.
- PoE2 젬 홈은 `gem_sockets`로, 보조 홈 3개부터 기본 조건에 넣습니다 (59건 → 36건). `Item Class` 줄 없는 PoE2 메타 젬을 받아들입니다.
- 작열의 총주교/세계 포식자 상태를 검색 조건에 넣고 팝업에 `엘드리치` 줄을 추가했습니다 (10,000건 → 2,366건).
- 정확 프리셋이 분열 베이스의 분열 옵션과 군 주얼 패시브 조건을 유지합니다.
- Q20 보정을 곱연산으로 바꿨습니다 (로컬 방어도 100% 장갑 660 → 720).
- 총 저항 합산이 복합·모든 원소 저항의 원소 수를 반영합니다. PoE2 훼손 머리줄을 인식합니다. 일반 플라스크는 고유 매물을 뺍니다.
- 추정: 매물 3건 이하에서는 미끼 제거를 하지 않고, 독립 판매자 둘 이상이 받치는 낮은 가격대를 보존합니다. 일괄 교환·환율에 판매자당 2건 상한. 환산 못 하는 매물이 20% 이상이면 화폐별 범위로 표시. 추정가와 범위의 반올림 통일.

**앱·UI·네트워크·Windows** [앱](../src/app/Application.cpp) · [팝업](../src/ui/MainPopup.cpp) · [설정 창](../src/ui/SettingsDialog.cpp) · [네트워크](../src/net/) · [Windows](../src/platform/win/WinPlatform.cpp)
- 팝업 판매 방식 콤보에 `직접 거래 (리그 접속 중)` 추가, 설정 창과 목록·문구 통일 (예전에는 이 설정이 매번 `즉시 구입만`으로 바뀜).
- 환율 조회가 실패하면 빈 환율을 30분 캐시하던 것을 60초 뒤 재시도로 바꾸고, 화폐별 마지막 성공 환율을 보존합니다. 캐시 키에 서버를 넣었습니다.
- 조건을 바꾸면 진행 중인 시세 조회를 취소합니다. 분홍(조건 바뀜) 추정가를 누르면 노트 복사 대신 다시 조회합니다.
- 설정 창 중복 열기 방지, 설정 창이 열려 있으면 자동 업데이트 적용을 기다립니다. 설정 창 기본 탭 스크롤, 타락 기본값 콤보, 버튼 재활성화, 안내 문구 정리.
- 추가 조회·아이콘 도착 후 표 열 너비 맞춤, 옵션 우클릭 기억 상태 유지, 희귀도 콤보 폭.
- 레이트 리밋 한도에 닿으면 로컬 기록이 충분할 때 가장 오래된 요청 만료까지만 기다립니다.
- 재시작·업데이트 재실행에 데이터 폴더를 넘기고, 업데이트 확인 중복 방지, PowerShell `-LiteralPath`. 매처 데이터 실패 시 매번 전체 재다운로드하던 문제와 캐시 폴더 교체 실패 처리.
- Windows: 일반 권한에서 관리자 게임 판정 접근 거부를 관리자 게임으로 간주, 게임이 앞에 있을 때만 항상 위 창 클릭을 게임 클릭으로 판정, 빈 `^{Enter}`가 채팅창을 바로 닫던 문제.

**기능** (Sol)
- 조건을 바꾸면 0.8초 뒤 자동으로 다시 조회합니다 (설정 `auto_price_refresh`, 기본 켬). 최소/최대 칸에서 Enter 는 즉시 조회.
- 포커스가 있는 최소/최대 칸 위에서 휠로 ±1, Shift+휠 ±10 (소수는 0.1/1).
- 최근 아이템 10개를 팝업 왼쪽 위 ◀/▶ 로 전환합니다 (1분 시세 캐시 사용).
- 팝업 위 리그 이름을 누르면 리그 메뉴가 열려 바로 바꿉니다 (드래그로 창 이동은 그대로).

**검증.** 합친 상태에서 코어 테스트 73개, UI 테스트(`test_ui`, 오프스크린 위젯) 6개가 통과했습니다. 분열 저항 쿼리와 PoE2 석궁 DPS 를 리더가 다시 확인했고, 나머지 실측 수치는 팀원 보고입니다. 오프스크린에서 젬 → 장갑, 반짝이 반지 → 지도 순서로 팝업을 찍어 엘드리치 줄, 문양 배지, ◀/▶ 상태, 지도 옵션 영역을 확인했습니다. Windows 코드는 MinGW 문법 검사만 했습니다.

**남은 확인.** Windows 실기: 자동 재검색과 레이트 리밋 대기, 휠 조절, ◀/▶, 리그 메뉴, 관리자 게임 판정, 업데이트 후 데이터 폴더 유지.

### v0.0.32

- 팝업이 떠 있는 상태에서 옵션이 많은 아이템(지도 등)을 검색하면 옵션 영역이 2줄 높이로 눌리던 문제를 고쳤습니다 (리더 직접). 원인은 두 가지였습니다. (1) 떠 있는 창에 새로 넣은 옵션 줄은 Qt 가 다음 이벤트 때 보여 줘서 높이 계산 시점에 `isHidden()` 이라 계산에서 빠졌습니다. 명시적으로 숨긴 줄만 빼도록 바꿨습니다. (2) 옵션 영역 컨테이너의 크기 변경이 대기 중인 레이아웃 이벤트로 남아 창 크기 힌트가 이전 아이템(젬 등) 기준이었습니다. 창 크기를 맞추기 전에 대기 중인 레이아웃 요청을 처리하고 레이아웃을 다시 계산합니다. 처음 띄울 때는 창이 숨겨져 있어 재현되지 않았습니다. [팝업 크기](../src/ui/MainPopup.cpp)

**검증.** 오프스크린에서 젬 → 지도 순서로 띄우면 창이 534px 에 머물고 옵션 영역 최대 높이가 167px 로 계산되던 것을 재현했고, 수정 뒤 지도 단독 실행과 같은 화면(옵션 영역 420px, 창 800px)이 나왔습니다. 지도 → 젬 순서에서는 다시 529px 로 줄어듭니다. 코어 테스트 61개가 통과했습니다.

**남은 확인.** Windows 실기에서 같은 순서(작은 아이템 → 지도)로 확인.

### v0.0.31

- 반짝이 버전 고유(Foil Unique)를 구분합니다 (리더 직접). 클립보드의 `반짝이 버전 고유 아이템 (...)` / `Foil Unique (...)` 줄을 읽어, 반짝이 버전이면 희귀도 `고유 (반짝이 버전)`(`uniquefoil`)으로, 일반 고유는 `foil_variation=none` 을 넣어 반짝이 버전을 빼고 검색합니다. 예전에는 둘이 섞여 매물 수와 시세가 틀어졌습니다. 희귀도 콤보에 `고유 (반짝이 버전)`을 추가했습니다. [파서](../src/core/ItemParser.cpp) · [검색 조건](../src/core/SearchDefaults.cpp) · [쿼리](../src/core/QueryBuilder.cpp)

**검증.** 코어 테스트 61개가 통과했습니다. 카카오 Covens 의 반짝이 니미스(같은 옵션 조건): 고유 전체 17건 = 일반 14건 + 반짝이 3건. 수정 후 반짝이 니미스는 3건, 일반 고유(갈매기)는 반짝이 제외로 10건이 나왔습니다.

**남은 확인.** 영어 클라이언트의 반짝이 줄 문구(`Foil Unique (...)`)는 실제 복사 텍스트로 확인하지 못했습니다.

### v0.0.30

리더(Claude)가 작업을 나누고 팀원 두 명(Sol 6.2 High, Gemini 4 Neon High)이 각자 git worktree 에서 병렬로 작업했습니다. 리더가 diff 를 리뷰하고 master 에 합친 뒤 통합 빌드·테스트·화면 확인을 했습니다.

- 빈 접두어/접미어 필터를 추가했습니다 (Sol). 고급 복사의 옵션 머리줄로 접두/접미 개수를 세고, 감정된 마법·희귀 장비와 주얼에서 빈 칸이 있으면 `빈 접두어`/`빈 접미어` 줄을 보여 줍니다. 기본은 꺼져 있고, 켜면 `pseudo.pseudo_number_of_empty_prefix_mods`/`..._suffix_mods` 최소 조건으로 검색합니다. 타락·복제 아이템이나 고급 복사가 아닌 텍스트에서는 숨깁니다. [파서](../src/core/ItemParser.cpp) · [검색 조건](../src/core/SearchDefaults.cpp) · [팝업](../src/ui/MainPopup.cpp)
- 시세 표의 가격 칸이나 추정가를 누르면(우클릭 메뉴도 가능) `~b/o 13 divine` 형식의 가격 노트를 클립보드에 복사합니다 (Neon). 일괄 교환은 1개당 가격으로 복사합니다. 앱이 복사한 노트는 2초 동안 클립보드 감시에서 무시해 검색이 다시 걸리지 않습니다. 추정가 줄을 누르면 예전처럼 다시 조회하지 않고 노트를 복사하므로, 다시 조회는 `새로고침` 버튼을 씁니다. [노트·툴팁](../src/core/PriceSummary.cpp) · [클립보드](../src/app/Application.cpp)
- 매물 행에 마우스를 올리면 그 매물의 이름/베이스, 아이템 레벨, 타락·분열 등 상태, 인챈트/고정/분열/일반/제작 옵션을 게임 색으로 보여 줍니다 (Neon). 거래소 fetch 응답의 item 필드를 같이 저장합니다. [매물 파싱](../src/net/TradeClient.cpp)

**검증.** 합친 상태에서 코어 테스트 60개가 통과했습니다. 카카오 Covens 에서 같은 레비아탄 건틀릿 쿼리가 빈 접미어 조건 없이 10,000건, 1개 이상 조건으로 3,492건이었습니다. 실제 카카오 조회로 오프스크린 팝업을 찍어 빈 접두어 줄 정렬, 표와 추정가 표시를 확인했습니다. 노트 문자열과 툴팁 HTML 은 단위 테스트로 확인했습니다.

**남은 확인.** Windows 실기에서 가격 칸 클릭 복사, 툴팁 표시, 복사 뒤 클립보드 감시가 검색을 다시 띄우지 않는지. PoE2 거래소 실측.

**작업 방식 메모.** 팀원끼리 같은 데이터 폴더를 쓰면 앱의 중복 실행 잠금(`PoeTradeSearch.lock`)에 걸려, 오프스크린에서 보이지 않는 "이미 실행 중" 대화상자로 멈춥니다. 팀원마다 데이터 폴더를 따로 주고 앱 실행에는 `timeout` 을 겁니다.

### v0.0.29

- 거래 검색 팝업에서 Windows 제목 표시줄을 제거하고, 팝업 상단에 검색에 사용하는 리그를 표시한다. 리그명을 드래그해 창을 옮길 수 있고, 리그가 바뀌면 이전 매물과 추가 조회를 초기화한다. [팝업](../src/ui/MainPopup.cpp) · [리그 변경 처리](../src/app/Application.cpp)
- PoE1 마법 분열 장비는 아이템 레벨을 기본 최소 조건으로 포함한다. 제보된 바알 도끼는 아이템 레벨 85 이상과 분열 옵션 두 개를 함께 검색한다. 같은 분열 옵션과 물리 DPS 조건으로 Covens 거래소를 조회했을 때, 레벨 조건을 켜니 결과가 62건에서 45건으로 줄었다. [파서](../src/core/ItemParser.cpp) · [회귀 테스트](../tests/test_core.cpp)
- Windows 빌드와 실데이터 코어 테스트 42개가 통과했다. 팝업 테스트에서 상단 리그 표시, 드래그, Esc와 하단 닫기, 설정에서 리그 변경 시 이전 매물 초기화를 확인했다.

### v0.0.28

- Windows에서 관리자 권한 게임과 일반 권한 PoeTradeSearch의 조합이 감지되면 트레이에 한 번 안내하고, 메뉴에 `관리자 권한으로 다시 실행`을 표시한다. Windows에서 승인하면 기존 데이터 폴더를 넘겨 다시 실행한다. 취소하면 기존 인스턴스를 유지한다. [트레이 동작](../src/app/Application.cpp) · [Windows 권한 확인](../src/platform/win/WinPlatform.cpp)
- 기존 설치본을 관리자 권한으로 다시 실행했을 때 실제 게임 화면 클릭으로 팝업이 닫히는 것을 사용자가 확인했다.
- 팝업 시세 갱신 버튼의 표시 문구를 `새로고침`으로 줄였다.
- 일반 매물 목록의 첫 조회는 선택한 건수만큼 표시한다. 목록 맨 아래에 닿으면 같은 검색 결과의 다음 매물을 10건씩 추가한다. 검색 조건이 바뀌면 이전 결과의 추가 조회를 중단하고, 거래소가 반환한 매물 ID를 모두 소비하면 조회를 끝낸다. [매물 조회](../src/app/Application.cpp) · [거래소 요청](../src/net/TradeClient.cpp)
- 장비 등 제작 대상에 `수정 가능` 필터를 추가했다. 켜면 시세와 거래소 검색 모두에서 미타락·미복제 매물로 좁힌다. [검색 조건](../src/core/SearchDefaults.cpp)
- 군 주얼의 옵션 영역이 내용에 맞춰 펼쳐지고, 소형 패시브 효과의 반복 문구를 줄였다. 화면 높이가 부족하면 옵션 영역을 스크롤할 수 있고 하단 버튼은 화면에 남는다. [팝업 레이아웃](../src/ui/MainPopup.cpp) · [옵션 표시](../src/ui/FilterRow.cpp)
- Windows 빌드와 코어 테스트 41개가 통과했다. 실제 카카오 거래소를 사용하는 테스트 팝업에서 20건에서 30건으로 추가되고, 기존 행과 스크롤 위치가 유지되며, 검색 조건을 바꾸면 이전 목록의 추가 조회가 멈추는 것을 확인했다.
- 한글 활 대형 군 주얼 샘플로 높이 870px에서 모든 옵션 표시, 470px에서 옵션 스크롤과 하단 버튼 표시를 확인했다.

### v0.0.27

- PoE1 젬 시세와 거래소 검색에서 복사한 젬의 부여 여부를 맞춘다. `도륙의 천상의 단도`의 기존 변성 구분자는 정상으로, 최저가 1신성 매물에 내장 보조가 붙은 부여된 젬이 섞인 게 원인이었다. [검색 조건](../src/core/SearchDefaults.cpp) · [회귀 테스트](../tests/test_core.cpp)
- Windows 팝업 바깥 게임 클릭을 버튼을 누른 시점의 위치와 창으로 감지한다. 짧게 누른 클릭을 놓치던 30ms 폴링과 팝업 직후 250ms 차단을 교체했다. Windows 이벤트 등록 실패 시에만 폴링을 사용한다. [팝업 제어](../src/app/Application.cpp) · [Windows 클릭 감지](../src/platform/win/WinPlatform.cpp)

**검증.** Windows 빌드와 코어 테스트 40개가 통과했다. 카카오 Covens에서 제보한 20/20 한 번 타락 젬을 다시 검색한 결과 116건, 최저 500카오스였다. Windows 클릭 이벤트 등록·해제를 확인했고, 테스트 팝업에서 뜨자마자 누른 게임 클릭, 다른 앱 클릭, 모달 보호, 다시 띄운 팝업에 대한 이전 클릭 무시, 설정 끄기를 검증했다.

**남은 확인.** 실제 PoE 클라이언트 위에서 바깥 클릭을 재검증한다.

### v0.0.26

- PoE1 바알 젬은 복사 텍스트 뒤쪽의 바알 스킬 이름으로 검색한다. 일반 타락 젬은 기본 이름을 쓰고, 변성 바알 젬은 거래소 구분자를 유지한다. [파서](../src/core/ItemParser.cpp) · [회귀 테스트](../tests/test_core.cpp)
- 팝업을 열 때 Esc를 바로 등록한다. 트레이에서 다시 열거나 설정·선택 상자를 조작한 뒤에도 Esc를 받을 수 있도록 포커스 처리를 보완했다. 거래소 열기 요청은 대기 상태를 표시하고, 팝업을 닫거나 새 아이템을 검색하면 이전 요청을 취소한다. 바깥 클릭 자동 닫기는 게임 화면을 기준으로 동작한다. [팝업 제어](../src/app/Application.cpp) · [Windows 게임 창 판정](../src/platform/win/WinPlatform.cpp)
- 팝업의 최소·최대 헤더를 입력칸에 맞췄다. 옵션이 없는 젬 등에서는 프리셋과 전체 선택을 숨기고 속성 영역을 줄인다. 화면 높이에 맞춰 필터 목록을 스크롤할 수 있게 하고, 시세 갱신 버튼에 `시세 새로고침`을 표시한다. [팝업 UI](../src/ui/MainPopup.cpp) · [필터 행](../src/ui/FilterRow.cpp)
- Windows CRLF 작업트리에서 테스트 픽스처를 가공할 때 타락 줄과 방어 속성 줄 삭제가 누락되던 문제를 고쳤다. 테스트용 픽스처는 LF로 읽고, CRLF 클립보드 입력도 별도로 파싱해 결과를 비교한다. [코어 테스트](../tests/test_core.cpp)

**검증.** Windows에서 `PTS_TEST_DATA`로 거래소 캐시를 지정해 코어 테스트 39개를 통과했다. `poe1_ko_gem_vaal_haste.txt`로 한국·글로벌 스탠다드 거래소 검색 응답을 확인했다. Qt 팝업 검사로 닫기, 거래소 응답 후 숨김, 요청 중 닫고 다시 열기를 확인했다. 젬에서 옵션이 긴 희귀 아이템으로 바꿔 높이를 470px로 제한한 뒤 열 정렬·스크롤·하단 버튼을 확인했고, 젬으로 돌아오면 속성 영역이 다시 줄어드는 것도 확인했다.

**남은 확인.** 실제 게임 화면 위에서 팝업을 띄운 직후 Esc를 누르는 경우와 멀티 모니터에서 팝업 밖 게임 화면을 클릭하는 경우를 실기로 확인한다.

### v0.0.25

- 영향/총주교/포식자/분열 배지를 게임 이름판 문양으로 바꿨습니다. pathofexile.com CSS 에 있는 서명된 주소(`web.poecdn.com/protected/image/item/popup/*-symbol.png`)를 실행 중에 받습니다. 받지 못하면 거래소 정적 데이터의 오브 아이콘, 그것도 없으면 글자 배지로 표시합니다. 문양이 하나면 게임처럼 이름 양쪽에 같은 문양을 붙입니다. [주소 목록](../src/net/Endpoints.cpp) · [배지 표시](../src/ui/MainPopup.cpp)

**남은 확인.** GGG 가 서명 키를 바꾸면 문양 대신 오브 아이콘으로 표시됩니다. 그때는 CSS 에서 주소를 다시 가져와야 합니다.

### v0.0.24

- 분열된 아이템 배지를 추가했습니다 (v0.0.25 에서 문양으로 교체).

### v0.0.23

- 일괄 교환 시세를 판매 매물 방향(화폐를 내고 아이템을 받음)으로 바꿨습니다. 예전에는 아이템을 내고 화폐를 받는 방향이라 아이템을 사려는 매물만 나왔습니다. 카카오 Covens 의 `절규하는 초대`가 1건에서 13건이 됐고, 추정가는 미끼를 뺀 가장 싼 5개의 중앙값입니다. [시세 조회](../src/app/Application.cpp)
- 추정가 줄의 화폐 이름을 긴 이름부터 아이콘으로 바꿉니다. `카오스 오브`의 `오브`가 남던 문제를 고쳤습니다.

### v0.0.22

- 속성 줄을 옵션 줄과 같은 열로 나눴습니다. 이름은 종류 콤보 열, 값은 옵션 글자 열에 표시하고, 이름을 눌러도 켜고 끕니다. [속성 줄](../src/ui/FilterRow.cpp)
- 영향/총주교/포식자 배지를 거래소 정적 데이터의 오브 아이콘으로 표시했습니다 (v0.0.25 에서 문양으로 교체).

### v0.0.21

- 젬·화폐·조각·카드의 설명 문단을 숨기고, 젬은 레어도 줄도 숨깁니다.

### v0.0.20

- 분열 옵션은 유사(pseudo)보다 분열 그룹을 먼저 고릅니다. `에너지 보호막 최대치`처럼 유사 후보가 있는 분열 옵션이 유사로 잡혀 분열 조건이 빠지던 문제였습니다. 카카오 실측 554건. [파서](../src/core/ItemParser.cpp)

### v0.0.19

- 장비 퀄리티가 20을 넘으면 퀄리티 줄을 기본으로 켭니다 (APT 와 같은 기준).
- 분열 안 된 고유 제외 장비에 `분열 속성 없음` 줄을 추가했습니다. 기본으로 켜져 있어 분열된 매물을 뺍니다.
- 창 위치 설정을 화면 가운데(기본)/커서 근처/마지막 위치로 바꿨습니다 (설정 v8).
- 화폐 콤보의 `등가물` 글자를 [기준 화폐][≈] 아이콘으로 바꿨습니다.

### v0.0.18

- 분열 옵션을 다시 분열 id 로 검색하고, 분열된 아이템이면 기본으로 켭니다. v0.0.9 에서 일반 id 로 바꾼 탓에 분열 안 된 매물까지 섞였습니다 (카카오 실측: 분열 28건 vs 일반 2,152건). 일반 id 변환은 PoE2 훼손 옵션에만 남겼습니다.

### v0.0.17

- 바깥 클릭 판정에 게임 영역 위의 항상 위 창(오버레이)을 게임 화면으로 보는 규칙을 넣고, 클릭마다 판정 근거를 로그에 남겼습니다. 실제 원인은 관리자 권한 차이였고 v0.0.27~28 에서 해결됐습니다.
