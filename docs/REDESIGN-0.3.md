# Vyra 0.3 재설계안: 탐색기에서 바로, 가장 빠르게 압축·해제

목표: 압축 파일 브라우저를 없애고, 탐색기에서 파일·폴더를 골라 **최속 압축**, 압축 파일을 골라 **최속 해제**만 한다. 화면은 진행률 창 하나다. 근거가 된 측정은 [PERFORMANCE-RESEARCH.md](PERFORMANCE-RESEARCH.md)에 있다.

**상태 (2026-12-09)**: 1단계(UI 정리), 2단계(최속 해제), nvCOMP 6.1 업그레이드, 그리고 GPU 해제 타임아웃·CPU 폴백(`VYRA_GPU_DECODE_TIMEOUT_MS`, 기본 10초)을 완료했다. 12-08의 1차 수정은 손상 파일에서 여전히 멈춰서, 12-09에 배치가 진행 중일 때는 메모리를 해제하지 않도록 고쳤다(PERFORMANCE-RESEARCH 5절 0번). 3단계(압축 Auto 실측 보정)는 다음 버전 범위로 남긴다.

## 사용 흐름

```text
탐색기에서 파일/폴더 선택 → 우클릭 Vyra ▸ 압축  → 진행률 창 → 옆에 <이름>.7z (이미 있으면 "<이름> (2).7z")
탐색기에서 압축 파일 선택 → 우클릭 Vyra ▸ 여기에 풀기 → 진행률 창 → 끝
```

- 여러 개를 선택하면 지금처럼 수집기(`singleinstance.cpp`)가 한 작업으로 묶는다.
- 묻는 창은 두 가지뿐이다: 풀 때 같은 이름 파일이 이미 있을 때(모두 바꾸기 / 기존 유지 / 취소), 그리고 오류 보고.
- 짧은 작업은 진행률 창이 뜨지 않는다(현재 동작 유지).

## 탐색기 메뉴 (추천안)

| 대상 | 항목 | 동작 |
|---|---|---|
| 파일·폴더 | **압축 (.7z)** | 7z, 기본 Zstd, 엔진 Auto |
| 파일·폴더 | **압축 (.zip)** | zip Deflate, zlib-ng 수준 2(빠른 수준, 동적 허프만) |
| .7z .zip .gz .tgz .lz4 | **여기에 풀기** | 최상위 항목이 하나면 바로, 아니면 압축 파일 이름의 폴더로(현재 smart) |
| 〃 | **폴더로 풀기** | 항상 `<이름>\` 폴더로 |
| 〃 | **테스트** | 무결성 검사 |

- **7z 기본 방식을 LZ4 → Zstd로 바꾼다.** 32코어에서 속도는 같고(2.57 vs 2.52 GiB/s, 해제 1.57 vs 1.40) 크기는 3분의 1 작다(18.3% vs 27.6%). 둘 다 공식 7-Zip에는 플러그인이 필요하므로 호환성 차이는 없다. 코어가 적은 PC의 CPU 경로에서는 LZ4가 빠르다(8코어 1.78 vs 1.29). 그래서 설정 창에서 LZ4로 바꿀 수 있게 한다.
- 메뉴 문구에서 "(GPU)"를 뺀다. 실제로 GPU를 쓰는지는 Auto가 정하고, 진행률 창의 엔진 표시로 보여 준다.
- 없애는 항목: 압축하기...(옵션 대화상자), 각 파일을 .gz / .lz4로 압축(CLI `vyra-cli gz|lz4`에는 남김), Vyra로 열기, 압축 풀기...(위치 고르기).
- "연결 프로그램" 등록(`OpenWithProgids`, `Vyra.Archive`, `Applications\Vyra.exe`)을 없앤다. 브라우저가 없으므로 더블클릭을 가로채지 않고, Windows 기본 zip 처리 등을 그대로 둔다.

## 화면

- **진행률 창**(유지, 정리): 제목(압축 중 / 푸는 중), 현재 파일, 진행 막대, 속도, 남은 시간, 압축률, 엔진, 취소. 끝나면 저절로 닫힌다.
- **`Vyra.exe`를 인자 없이 실행하면**: 작은 설정 창 하나.
  - 탐색기 메뉴 설치·제거(휴대용) 또는 "설치 프로그램이 관리 중" 표시
  - 7z 방식(Zstd / LZ4), 엔진(Auto / GPU / CPU), 언어
  - GPU 상태 한 줄, 버전
- 압축 파일을 인자로 주고 실행하면(이전 연결 프로그램 등록이 남아 있는 경우) "여기에 풀기"로 처리한다.

## 코드 변경

| 구분 | 파일 | 내용 |
|---|---|---|
| 삭제 | `src/app/mainwindow.*`, `archivemodel.*`, `dropview.*`, `compressdialog.*` | 브라우저, 목록 모델, 끌어놓기 뷰, 7-Zip식 옵션 대화상자 |
| 추가 | `src/app/settings.*` | `QSettings` ↔ `CompressOptions` (지금 `CompressDialog::savedOptions` / `defaultArchivePath`가 하던 일) |
| 추가 | `src/app/settingswindow.*` | 위의 작은 설정 창 |
| 수정 | `src/app/app.cpp` | 인자 없음 → 설정 창. 동사: `add-7z`, `add-zip`, `extract-here`, `extract-folder`, `test`. 이전 메뉴의 동사(`compress`, `add-gz`, `add-lz4`, `extract-dialog`, 경로만)는 가장 가까운 새 동작으로 받는다. `VYRA_SCREENSHOT`은 설정 창·진행률 창 캡처로 바꿔 유지(문서 스크린샷용) |
| 수정 | `src/app/actions.*` | `compressInteractive` 삭제, `extract`의 부분 선택(`selection`) 인자 삭제, 기본값은 `settings`에서 |
| 수정 | `src/platform/shellintegration.*` | 새 동사 목록, 연결 프로그램 등록 삭제(설치 시 예전 키 정리), `kLayout` 2 → 3(예전 휴대용 메뉴 자동 갱신) |
| 수정 | `installer/Product.wxs`, `resources/windows.rc` | 같은 동사·문자열 표(새 id 201–213: 탐색기가 문자열을 id별로 캐시하므로 재배치 대신 새 번호), 연결 프로그램 행 삭제 |
| 수정 | `translations/app_ko.ts`, `scripts/fill_ko_translations.py` | 문자열 정리 |
| 수정 | `CMakeLists.txt` | 앱 소스 목록 |
| 수정 | `README*.md`, `docs/DEVELOPMENT.md`, `docs/images/` | 브라우저 스크린샷을 진행률 창·설정 창으로 교체 |
| 유지 | `src/core`, `src/cli`, `jobrunner.*`, `progressdialog.*`, `singleinstance.*` | 코어·CLI는 그대로(이번 단계 기준) |

## 단계

1. **UI 정리(이 문서의 범위).** 위 표대로 바꾸고, 새 위치(E:)에 새 빌드 폴더로 빌드한 뒤 테스트를 돌린다. 메뉴는 휴대용 설치로 직접 확인한다.
2. **최속 해제(완료).** 파일별 재열기를 없애고 7z 큰 폴더의 파일 쓰기를 병렬화했다(연구 문서 5-1). 목표는 robocopy 기준 추정치인 24초 → 2–3초였고, 실측은 약 3–4초다. 7-Zip과 비교한 수치를 README에 실었다.
3. **최속 압축.** Auto를 기계별 실측 보정으로 바꾸고(5-2), GPU 파이프라인 상한을 올리고(5-3), nvCOMP 6.1을 시험한다(5-4).

## 결정이 필요한 것 (추천 기본값)

| 질문 | 추천 | 대안 |
|---|---|---|
| 한 번 클릭 7z의 방식 | Zstd | LZ4(가장 빠름, 크기 1.5배) |
| gz / lz4 파일별 압축 메뉴 | 메뉴에서 빼고 CLI에만 | 유지 |
| 인자 없이 실행 | 작은 설정 창 | 아무 창 없이 메뉴 설치만 |
| 연결 프로그램 등록 | 삭제 | 더블클릭 = 여기에 풀기 |
