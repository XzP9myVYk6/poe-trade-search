# Poe Trade Search

Path of Exile 아이템 위에서 PoE1은 Alt+D, PoE2는 Alt+E(또는 Ctrl+C)를 누르면 팝업을 띄워 시세를 바로 보여 주는 Windows 도구입니다.
[phiDelPark/PoeTradeSearch](https://github.com/phiDelPark/PoeTradeSearch)를 C++ / Qt 6로 다시 만들었습니다.

## 사용 안내

개인이 만든 비공식 도구입니다. Grinding Gear Games 및 카카오게임즈와 관계가 없으며 두 회사의 보증을 받지 않습니다.

> This product isn't affiliated with or endorsed by Grinding Gear Games or Kakao Games in any way.

시세 검색 단축키는 아이템 설명을 클립보드에 한 번 복사하고, 채팅 단축키는 한 번에 한 줄을 보냅니다. 시세는 공식 거래소 API에서 조회합니다. 게임 파일이나 메모리에 접근하지 않으며, 마우스를 대신 움직이거나 화면을 캡처하지 않습니다.

계정 제재 여부는 운영사의 정책과 판단에 따릅니다. 이 점을 참고해 사용 여부를 결정해 주세요.

## 스크린샷

### 시세 검색 팝업

<img src="docs/images/search-popup.png" alt="시세 검색 팝업" width="560" />

### 설정 창

| 기본 설정 | 단축키 (PoE1 / PoE2 분리) |
| :---: | :---: |
| <img src="docs/images/settings-basic.png" alt="기본 설정" width="380" /> | <img src="docs/images/settings-shortcuts.png" alt="단축키 설정" width="380" /> |

## 기능

- PoE1 / PoE2, 한국어(카카오) / 영어(글로벌) 클라이언트를 지원합니다.
- 아이템 옵션을 거래소 검색 조건으로 자동 변환합니다 (수치 완화, pseudo 합산, 프리셋, 타락·두 번 타락·삿된).
- 화폐거래소 지원 품목의 최근 체결 기준가를 카오스 오브 단위로 표시. `웹 매물` 탭에서 일반·일괄 교환 매물 조회. 체결 기준가가 비어 있으면 웹 매물부터 표시.
- 방어도·회피·에너지 보호막·DPS 같은 아이템 속성도 검색 조건으로 쓸 수 있습니다 (거래소처럼 퀄리티 20% 기준).
- 옵션은 게임 글씨 색과 접두/접미 등급(P1/S1)으로 표시하고, 글자를 눌러 검색에 넣거나 뺍니다.
- 기본으로 즉시 구입 매물 중 카오스 오브/신성한 오브(PoE2는 엑잘티드 오브/신성한 오브)로 가격을 올린 매물만 봅니다. 색채의 오브 같은 다른 화폐로 올린 매물은 제외되며, 설정에서 바꿀 수 있습니다.
- PoE1 용병 소환장은 빌드, 스킬, 보조 기술 등급으로 검색합니다. 기본은 빌드와 스킬만 찾고, 보조 기술은 체크한 것만 등급 조건(정확히 / 이상 / 이상 +, 2개까지 빠져도 됨)으로 좁힙니다. "영문 복사"로 영문 게임 문구를 복사해 영문 시세 사이트에 붙여 넣을 수 있습니다.
- 감정하지 않은 고유 아이템은 같은 베이스의 고유 후보를 그림과 이름으로 보여 줍니다. 하나를 고르면 그 이름으로 미확인 매물만 찾습니다. 후보가 하나뿐이면 바로 검색합니다.
- "거래소에서 찾기"로 브라우저에서 바로 열 수 있습니다.
- 채팅 매크로: F5 `/hideout`, F4 `/exit`
- 거래소 요청 제한을 지키므로 연속으로 검색해도 IP가 차단되지 않습니다.

## 설치

[Releases](https://github.com/XzP9myVYk6/poe-trade-search/releases)에서 받을 수 있습니다.

- `PoeTradeSearch-Setup-<버전>.exe`: 설치 파일 (권장). 관리자 권한 없이 설치됩니다.
- `PoeTradeSearch-win64-<버전>.zip`: 포터블 버전. 원하는 폴더에 압축을 풀고 `PoeTradeSearch.exe`를 실행하세요.

처음 실행할 때 Windows SmartScreen 경고가 나타날 수 있습니다. 코드 서명이 되어 있지 않아서 나타나는 경고이며, "추가 정보 → 실행"을 누르면 됩니다.

## 사용법

1. 프로그램을 실행하면 트레이에 아이콘이 생깁니다.
2. 게임에서 아이템에 마우스를 올리고 PoE1은 Alt+D, PoE2는 Alt+E를 누릅니다. 프로그램이 Ctrl+Alt+C(고급 설명 복사)를 대신 눌러 아이템 정보를 가져옵니다. 그냥 Ctrl+C로 복사해도 됩니다.
3. 팝업에서 시세를 확인합니다. 게임 화면을 클릭하면 닫히고(창 모드에서 다른 프로그램을 누르면 닫히지 않습니다), 트레이 아이콘을 누르면 다시 열립니다.

단축키와 옵션은 트레이 아이콘 우클릭 → 설정에서 바꿀 수 있습니다. 동작이 이상하면 트레이 우클릭 → **다시 시작**으로 프로그램을 바로 다시 켤 수 있습니다.
게임을 관리자 권한으로 실행한 경우, 게임 화면 클릭으로 팝업을 닫거나 단축키를 쓰려면 PoeTradeSearch도 관리자 권한으로 실행해야 함. 권한 차이가 감지되면 트레이 메뉴에 **관리자 권한으로 다시 실행**이 표시됨. Windows에서 승인하면 설정을 쓰던 위치 그대로 다시 열림. 매번 관리자 권한으로 띄우려면 설정에서 **항상 관리자 권한으로 실행**을 켜면 됨. 실행할 때마다 UAC 확인 창이 뜨고, 취소하면 일반 권한으로 그대로 실행됨.

## 업데이트

새 버전이 나오면 트레이 알림이 표시됩니다. 알림을 누르거나, 트레이 우클릭 메뉴의 "업데이트 확인" 또는 설정 > 프로그램 업데이트의 버튼으로 바로 업데이트할 수 있습니다.
설정에서 자동 설치 또는 확인 안 함으로 바꿀 수 있습니다. 설정과 캐시(`data\` 폴더)는 업데이트해도 그대로 유지됩니다.

## 빌드

Qt 6.5 이상, CMake 3.21 이상이 필요합니다.

```bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64
cmake --build build
```

테스트, 릴리즈 방법, 코드 구조는 [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md)를 참고하세요.
에이전트가 적용한 변경과 검증 범위는 [에이전트 작업 이력](docs/DEVELOPMENT.md#에이전트-작업-이력)에 기록함.

## 라이선스

GPL-3.0입니다. 원본이 GPL-3.0이므로 같은 라이선스를 따릅니다.

Qt 6(LGPL-3.0) 등 함께 쓰는 저작물의 고지는 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)에 있습니다. Path of Exile은 Grinding Gear Games의 상표입니다.

- 시세 데이터: GGG / 카카오 공식 거래소 API
- 옵션 매칭·고유 그림 데이터: [Awakened PoE Trade](https://github.com/SnosMe/awakened-poe-trade), [Exiled Exchange 2](https://github.com/Kvan7/Exiled-Exchange-2) (MIT)
