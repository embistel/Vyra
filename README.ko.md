# Vyra

**Windows 탐색기 메뉴에서 바로 하는 고속 압축·해제.** 파일이나 폴더를 골라 우클릭하면 옆에 `.7z`나 `.zip`이 생기고, 압축 파일을 우클릭하면 풀거나 테스트합니다. 압축은 GPU(NVIDIA nvCOMP)나 CPU 전체 코어 중 그 PC와 데이터에 더 빠른 쪽에서 하고, 결과물은 **표준 형식 그대로**라서 어느 PC에서나 7-Zip·Windows 탐색기·gzip 등으로 풀 수 있습니다. 압축 파일 탐색 창이나 옵션 대화상자는 없고, 작업 중에만 진행률 창이 뜹니다.

[English](README.md)

![진행률 창](docs/images/progress.ko.png)

## 주요 기능

- **한 번 클릭하는 탐색기 메뉴 (관리자 권한 불필요)**:
  - 파일·폴더 → *Vyra ▸ 7z로 압축 / ZIP으로 압축*. 선택한 항목 옆에 그 이름으로 만듭니다(`<이름>.7z`, 이미 있으면 `<이름> (2).7z`). 여러 개를 선택하면 그 폴더 이름의 압축 파일 하나로 묶습니다.
  - `.7z`, `.zip`, `.gz`, `.tgz`, `.lz4` → *Vyra 압축 풀기 ▸ 여기에 풀기 / 폴더를 만들어 풀기 / 압축 파일 테스트*.
  - 입력할 것이 없습니다: `.7z`는 Zstd(설정 창에서 LZ4로 변경 가능)의 가장 빠른 수준, `.zip`은 Deflate의 zlib-ng 수준 2(동적 허프만 부호를 쓰는 빠른 수준)입니다. 풀 때 같은 파일이 이미 있으면 한 번 묻고(모두 바꾸기 / 기존 유지 / 취소), 오류가 나면 알려 줍니다.
  - 같은 `Vyra.exe`의 이전 버전이 설치한 메뉴는 다음 실행 때 자동으로 갱신됩니다.
- **스마트 "여기에 풀기"**: 최상위 항목이 하나면 그 자리에, 여러 개면 압축 파일 이름의 폴더를 만들어 풉니다. *폴더를 만들어 풀기*는 항상 `<이름>\` 폴더를 만듭니다.
- **GPU·CPU 엔진**: GPU의 nvCOMP 6.1과 전 코어 CPU(zlib-ng / LZ4 / Zstd)가 같은 형식(Deflate · LZ4 · Zstd, 64 KiB 청크 단위)을 만들고, *자동*이 그 PC와 데이터에 더 빠른 쪽을 고릅니다. GPU가 없으면 모두 CPU로 처리합니다.
- **표준 형식 출력**
  | 만든 형식 | 열 수 있는 프로그램 |
  |---|---|
  | `.zip` (Deflate / 저장) | Windows 탐색기, 7-Zip, 반디집 등 모든 ZIP 프로그램 |
  | `.7z` Deflate / 저장 (`vyra-cli`) | **공식 7-Zip**, NanaZip 등 |
  | `.7z` LZ4 / Zstd | NanaZip, 7-Zip-zstd, 공식 7-Zip + [코덱 플러그인](https://github.com/mcmilk/7-Zip-zstd/releases)(`Codecs\lz4.dll`, `zstd.dll`) |
  | `.gz` (gzip, 파일마다 하나, `vyra-cli`) | 7-Zip, 반디집, WinRAR, gzip과 모든 Unix 도구, Python |
  | `.lz4` (LZ4 프레임, 파일마다 하나, `vyra-cli`) | `lz4` 도구, 7-Zip-zstd, NanaZip, python-lz4 |

  > 공식 7-Zip은 LZ4/Zstd 방식을 기본 내장하지 않습니다. "어느 PC에서나 7-Zip으로" 풀려야 한다면 **ZIP으로 압축**을 쓰거나, `vyra-cli`에서 `-m deflate`(7z) 또는 `gz`를 쓰세요 (설정 창에도 안내가 있습니다). 코덱 플러그인은 `.7z` 안의 LZ4/Zstd만 추가하므로, 단독 `.lz4` 파일은 7-Zip-zstd, NanaZip, `lz4` 도구로 엽니다.
- **해제/테스트**: Vyra가 만든 파일뿐 아니라 일반 7-Zip 압축 파일(LZMA, LZMA2, BCJ, 압축된 헤더), 일반 ZIP(Deflate, Zstd), 모든 gzip 파일(여러 멤버, `.tgz` → `.tar`), 모든 LZ4 프레임 파일(연결 블록, 블록/콘텐츠 체크섬)도 풀 수 있습니다. LZ4/Zstd는 블록 단위 병렬(GPU 또는 CPU)로 풉니다. 모든 CRC와 체크섬을 검증합니다. Vyra가 만든 `.lz4`에는 체크섬이 없으므로(`lz4 --no-frame-crc`와 같음) 테스트는 기록된 크기대로 풀리는지를 확인합니다.
- **압축 파일 탐색기 없음**: Vyra는 압축 파일을 열어 보거나 고치지 않습니다. 안을 보거나 파일 하나만 꺼내려면 탐색기, 7-Zip, NanaZip을 쓰세요.
- 진행률 창(속도·남은 시간·압축률·엔진), 한국어/영어 UI, CLI(`vyra-cli`, 파일별 `.gz` / `.lz4`도 만듦).

## 동작 원리

```text
파일 읽기(복사 / 매핑, 높은 우선순위) ─▶ 배치 ─▶ CPU: 청크마다 CRC32 + 압축 (모든 코어)
                                              └▶ GPU: 업로드 → nvCOMP → CRC32·프레이밍·패킹도 GPU에서 ─▶ 순서대로 직접 I/O 기록
```

- **엔진 선택**: *자동*은 입력 앞부분 1 MiB를 CPU 1스레드로 압축해 전체 코어의 처리량을 추정합니다. 코어가 많은 CPU에서는 빠른 코덱(LZ4, Zstd, Deflate 수준 1)이 PCIe를 오가는 GPU보다 CPU에서 더 빠르고, 그렇지 않으면 GPU 경로를 씁니다. GPU를 쓸 때는 CUDA 시작(약 0.5초) 동안 CPU가 먼저 압축합니다(하이브리드. 코어가 4개 이하면 시작 동안만). 256 MiB 미만 작업은 항상 CPU로 처리합니다. 해제는 7z의 LZ4/Zstd 큰 블록이 풀면 4 GiB 이상일 때 GPU로, 그 밖은 CPU로 합니다.
- **GPU 경로**: CUDA 스트림 3개(업로드·압축·다운로드)에 배치 최대 4개를 동시에 흘립니다. CRC32, Deflate 결합, LZ4 프레이밍, 패킹을 GPU에서 끝내고 결과를 page-locked 호스트 메모리에 바로 씁니다.
- **입출력**: 아카이브는 직접 I/O(쓰기 4개 동시)로 기록합니다. 큰 입력 파일은 일부는 메모리 매핑, 일부는 파일 캐시 복사로 읽습니다. 둘을 섞는 편이 한쪽만 쓰는 것보다 빠릅니다.

- **Deflate (zip / 7z)**: nvCOMP는 64 KiB 청크마다 `BFINAL=1`인 완결된 Deflate 스트림을 냅니다. Vyra는 각 청크의 마지막 블록 끝 비트 위치를 찾아 `BFINAL`을 지우고 빈 stored 블록(sync-flush 마커, `00 00 FF FF`)으로 바이트 정렬해 이어 붙입니다. 결과는 **하나의 정상적인 Deflate 스트림**이라 어떤 압축 해제기도 그대로 풉니다 (pigz와 같은 방식).
- **LZ4 (7z)**: nvCOMP가 만든 raw LZ4 블록을 표준 **LZ4 Frame**(독립 블록, 64 KiB 블록)으로 감쌉니다. 압축이 안 되는 블록은 비압축 블록으로 저장합니다.
- **Zstd (7z)**: 청크마다 완결된 Zstd 프레임이 이어진 스트림(Zstd 표준이 허용하는 다중 프레임)입니다.
- 7z 메서드 ID는 7-Zip-zstd가 등록한 값(LZ4 `04F71104`, Zstd `04F71101`)을 사용합니다.
- 큰 입력은 솔리드 블록(기본 4 GiB) 단위로 나눠 7z 폴더를 만들고, zip은 ZIP64를 자동 사용합니다.
- **gz / lz4 파일**은 파일 하나씩을 담아 원본 옆에 씁니다(`gzip -k`처럼). 출력이 이미 있거나 이미 `.gz`/`.tgz`/`.lz4`인 파일은 경고 후 건너뜁니다. `.gz`는 gzip 멤버 하나입니다: 이름(ASCII 이름일 때)과 시각, 64비트 원본 크기를 담은 extra 필드 `Vy`가 있는 헤더, 결합된 Deflate 스트림, CRC32와 크기. `.lz4`는 독립 블록과 콘텐츠 크기를 담은 LZ4 프레임 하나입니다.

## 성능 (실측, 압축은 v0.2)

테스트 PC: Xeon E5-2698 v3 2개(32코어, 2014년, 메모리 채널 3개만 장착), RTX 3090 (PCIe 3.0 x16), WD SN770 NVMe SSD, Windows 10.
방법: 모든 도구가 같은 입력을 파일 캐시에서 읽어 NVMe SSD에 실제 아카이브를 씁니다. 시간은 명령 전체(프로세스 시작부터 종료까지)이며, 5라운드 교차 실행의 중앙값입니다(`7z.exe`와 `vyra-cli.exe`를 번갈아 실행해 같은 배경 부하를 받음).

**4.0 GiB 단일 파일** (Qt `.lib` 파일을 이어 붙인 것)

| 도구 / 설정 | 시간 | 속도 | 압축 후 크기 | 7-Zip 최고속 대비 |
|---|---|---|---|---|
| 7-Zip 26.02 `7z -mx1` (가장 빠른 설정, 32스레드) | 6.81 s | 0.58 GiB/s | 12.2% | 1배 |
| **Vyra `.7z` LZ4 (`vyra-cli` 기본값)** | **1.31 s** | **3.01 GiB/s** | 27.6% | **5.2배** |
| Vyra `.7z` Zstd (탐색기 메뉴 기본값) | 1.35 s | 2.92 GiB/s | 18.2% | 5.0배 |
| Vyra `.zip` (Deflate) | 1.48 s | 2.68 GiB/s | 24.4% | 4.6배 |
| Vyra `.7z` LZ4, GPU 강제(`--gpu`) | 1.76 s | 2.24 GiB/s | 28.9% | 3.9배 |

같은 파일에서 7-Zip의 다른 설정(1회 측정): `7z` 기본값(LZMA2 -mx5) 97.6초, `zip -mx1` 80.0초(파일 하나는 스레드 하나로 압축), `zip` 기본값 550초. 이들과 비교하면 Vyra가 50–70배 빠릅니다.

**파일 4,043개, 2.0 GiB 폴더** (Qt `lib` 폴더, 캐시에 있는 상태): 7-Zip `7z -mx1` 7.03초, Vyra `.7z` LZ4 1.25초(**5.6배**), Zstd 1.12초(6.3배), `.zip` 1.48초(4.8배).

위의 `.zip` 수치는 zlib-ng 수준 1입니다. 0.3.0부터 `.zip`은 동적 허프만 부호를 쓰는 수준 2를 씁니다. 압축 파일이 작아지는 대신 조금 느려집니다(`vyra-cli bench`, 5라운드 교차 실행의 중앙값):

| `.zip` (Deflate) | zlib-ng 1 (이전) | zlib-ng 2 (현재) |
|---|---|---|
| Qt `lib` 폴더, 32코어 | 2.17 GiB/s, 24.5% | 1.89 GiB/s, 20.2% |
| Qt `lib` 폴더, 8코어 | 1.11 GiB/s, 24.5% | 0.83 GiB/s, 20.2% |
| 압축하지 않은 8비트 이미지 20개(1.64 GB), 32코어 | 1.7 GiB/s, 76.7% | 1.25 GiB/s, 60.8% |

- **어느 엔진이 일하나?** 이 32코어 PC에서는 *자동*이 이 코덱들에 CPU 경로를 고릅니다. 새 프로세스에서 GPU 경로는 CUDA 시작에 약 0.45초를 먼저 쓰고, 모든 데이터가 PCIe 3.0을 두 번 지나기 때문입니다. GPU 엔진 단독으로는 여기서 2.4–2.9 GiB/s(데워진 상태, 출력 버림)를 냅니다. 코어가 적은 CPU에서는 GPU가 더 빠르고, 그 경우 자동이 GPU를 고릅니다(CUDA 시작 동안에는 CPU가 먼저 압축).
- 속도는 코덱만큼 입출력 경로에서 나옵니다: 아카이브 직접 I/O 기록(캐시 경유 0.85 GB/s 대비 2.6 GB/s), 입력은 일부 메모리 매핑·일부 복사로 높은 우선순위 스레드가 읽기, CRC32를 압축과 같은 패스에서 계산, 종료 시 정리 생략.
- 압축 후 크기는 7-Zip LZMA2보다 큽니다(27.6% / 18.2% 대 12.2%). 속도를 위해 압축률을 양보한 설계입니다. 탐색기 메뉴의 기본값인 Zstd는 같은 속도에서 LZ4보다 약 3분의 1 작습니다.
- 같은 PC의 다른 프로그램 부하가 있는 상태에서 측정했습니다. LZ4의 라운드별 배율은 4.7–5.6배였습니다.

**gz와 lz4, 4.45 GiB 단일 파일** (위 파일 + 그 앞 512 MiB, gzip 크기 필드가 4 GiB를 넘어 한 바퀴 돎. 각 2회, 7-Zip은 1회):

| 도구 / 설정 | 시간 | 속도 | 압축 후 크기 |
|---|---|---|---|
| 7-Zip 26.02 `7z a -tgzip -mx1` (7-Zip의 gzip은 단일 스레드) | 99.95 s | 0.045 GiB/s | 17.8% |
| **Vyra `.gz`** (자동 → CPU) | **2.04–2.32 s** | **1.9–2.2 GiB/s** | 24.8% |
| Vyra `.gz`, GPU 강제 | 3.53–4.31 s | 1.0–1.3 GiB/s | 25.1–25.2% |
| **Vyra `.lz4`** (자동 → CPU) | **1.69–1.75 s** | **2.5–2.6 GiB/s** | 28.1% |

Vyra의 gzip은 7-Zip보다 **43–49배** 빠릅니다. 7-Zip은 더 느린 Deflate 탐색으로 더 작게 만듭니다. 풀 때는 `.gz`는 직렬로 약 550 MiB/s(gzip에는 블록 색인이 없음), `.lz4`는 병렬로 해제 약 2.5 GiB/s, 파일로 풀기 약 1.4 GiB/s입니다.

**같은 파일 4,043개, 2.0 GiB 폴더 풀기** (v0.3. 압축 파일은 캐시에 있고 출력은 NVMe SSD, Defender 실시간 보호 켜짐. 두 라운드 각 3회 중앙값, 도구를 번갈아 실행. 측정 중 다른 프로그램이 CPU 약 14코어를 계속 써서 한가한 PC보다 절대값이 큽니다):

| 도구 / 압축 파일 | 라운드 1 | 라운드 2 |
|---|---|---|
| 7-Zip 26.02 `x` `.zip` / `.7z` Deflate | 25.7초 / 24.5초 | — |
| Vyra v0.2 `.7z` Zstd | 21.2초 | 29.4초 |
| **Vyra 0.3 `.7z` Zstd** | **3.8초** | **4.2초** |
| Vyra 0.3 `.7z` LZ4 | 3.4초 | 4.8초 |
| Vyra 0.3 `.zip` | 5.8초 | 6.1초 |

- 시간을 쓰는 것은 디코딩이 아닙니다. 쓰지 않고 풀어서 검사만 하면 약 1.3초입니다. 이 PC에서는 파일 하나를 만드는 데 크기와 무관하게 약 2–3 ms가 들고(실시간 검사), 7-Zip은 파일을 하나씩 만듭니다. Vyra 0.3은 쓰던 핸들로 수정 시각을 넣어 다시 열지 않고, 폴더를 미리(트리 단계별로 병렬로) 만들고, 작은 파일은 디코더가 계속 진행하는 동안 쓰기 스레드 8개가 씁니다.
- 하드 디스크로 풀기: 21.0초 → 14.6초(디스크 쓰기 속도가 상한). 탐색기 메뉴로 실행하면 여러 선택을 한 작업으로 모으는 대기 약 0.6초가 더해집니다.

## 설치

- **설치 프로그램 `Vyra-<버전>-x64.msi`**:
  - 더블클릭하면 관리자 권한 없이 현재 사용자용으로 `%LOCALAPPDATA%\Programs\Vyra`에 설치됩니다.
  - 시작 메뉴와 탐색기 메뉴가 추가되고, *설정 ▸ 앱*에서 제거합니다.
  - 모든 사용자용으로 설치하려면 관리자 명령 프롬프트에서 `msiexec /i Vyra-<버전>-x64.msi ALLUSERS=1`을 실행하세요. Program Files에 설치되고 모든 사용자에게 메뉴가 생깁니다.
  - 설치 프로그램이 만든 메뉴는 영어입니다. 휴대용 사본의 메뉴는 설정 창에서 고른 언어를 따릅니다(기본 영어).
  - 아직 코드 서명이 없어서, 실행 전에 Windows SmartScreen 경고가 나옵니다.
- **휴대용 `Vyra-<버전>-win64.zip`**: 아무 곳에나 풀고 `Vyra.exe`를 실행해 **탐색기 메뉴에 추가**를 누릅니다(또는 `Vyra.exe --install-shell`). 같은 창에서 메뉴를 갱신하거나 제거합니다. Vyra를 다른 폴더로 옮겼을 때도 여기서 갱신하세요.
- Windows 11에서는 "더 많은 옵션 표시" 아래에 메뉴가 나타납니다.

## 사용법

### 탐색기
파일·폴더를 우클릭해 *Vyra ▸ 7z로 압축 / ZIP으로 압축*, 압축 파일을 우클릭해 *Vyra 압축 풀기*를 고릅니다. 금방 끝나는 작업은 진행률 창 없이 끝납니다.

### 설정 창
`Vyra.exe`를 인자 없이 실행하면 작은 설정 창이 뜹니다: 탐색기 메뉴 상태(휴대용 사본은 추가·갱신·제거. 설치 프로그램이 만든 메뉴는 Windows Installer 소관이라 상태만 보여 줌), `.7z` 방식(Zstd 또는 LZ4), 엔진(자동 / GPU / CPU), 언어. 방식과 엔진은 다음 작업부터, 언어는 다음 실행부터 적용됩니다.

![설정 창](docs/images/settings-window.ko.png)

`Vyra.exe`(또는 바로 가기)에 파일·폴더를 끌어다 놓으면 `.7z`로 압축하고, 압축 파일을 놓으면 그 옆에 풉니다. 스크립트에서는 메뉴 동작을 바로 부를 수 있습니다: `Vyra.exe --add-7z | --add-zip | --extract-here | --extract-folder | --test | --add-gz | --add-lz4 <경로...>`, `--install-shell`, `--uninstall-shell`.

### CLI
```powershell
vyra-cli a backup.7z D:\Photos D:\Docs          # 7z + LZ4 (CLI 기본값)
vyra-cli a backup.7z D:\Data -m zstd             # 7z + Zstd
vyra-cli a share.zip D:\Data                     # zip + Deflate (어디서나 열림)
vyra-cli a backup.7z D:\Data -m deflate          # 공식 7-Zip 호환 7z
vyra-cli gz D:\Logs                              # 모든 파일 -> 옆에 file.gz (gzip -k -r)
vyra-cli lz4 D:\Dumps\big.bin                    # -> big.bin.lz4
vyra-cli a data.tar.gz data.tar                  # 파일 하나를 지정한 .gz / .tgz / .lz4로
vyra-cli x backup.7z -o D:\Restore               # 풀기 (일부만: 경로 나열)
vyra-cli t backup.7z                             # 무결성 테스트
vyra-cli l backup.7z                             # 목록
vyra-cli info                                    # GPU 상태
vyra-cli bench D:\Data                           # 디스크 제외 처리량 측정
```
옵션: `-m lz4|zstd|deflate|store`, `-l 0-5`, `--gpu`/`--cpu`, `--chunk 64k`, `--batch 64m`, `--solid 4g|off`, `-t <스레드>`, `--keep`(기존 파일 유지).

## 빌드

필요: Visual Studio 2022 (C++), CUDA Toolkit 12.x/13.x, Python 3 (nvCOMP 설치·테스트용), CMake 3.24+. NVIDIA GPU는 Turing(7.5) 이상. 앱은 UI 프레임워크 없이 Windows 기본 기능(Win32, 공용 컨트롤)만으로 창을 그립니다.

```powershell
.\scripts\build.ps1 -InstallDependencies -Test   # nvCOMP 6.1을 .deps에 설치하고 빌드 + 테스트
.\scripts\build.ps1 -Test                        # 이후 빌드
.\scripts\build.ps1 -NoCuda -Test                # GPU 없이 CPU 전용 빌드
.\scripts\package.ps1                            # out\Vyra-<버전>-win64.zip (nvCOMP, VC 런타임 포함)
.\scripts\build-msi.ps1                          # out\Vyra-<버전>-x64.msi (WiX 5.0.2 자동 설치, SHA-512 확인)
```

zlib-ng · LZ4 · Zstandard · LZMA SDK는 CMake가 자동으로 받아 정적으로 링크합니다. `nvcomp64_6.dll`은 지연 로드되므로 DLL이나 NVIDIA 드라이버가 없어도 프로그램은 CPU 모드로 실행됩니다.

테스트: `vyra_tests`(형식 × 방식 × CPU / GPU / CPU+GPU 혼합 × 배치 크기 왕복, gz / lz4 파일별 출력과 건너뛰기 규칙, 이어 붙인 gzip, GPU 프레이밍과 Deflate 끝 비트 빠른 경로 교차 검증, Deflate 결합, 경로 안전성, 취소)와 `interop_test.py`(Python zipfile / gzip / tarfile, 표준 라이브러리만 쓰는 엄격한 LZ4 프레임 디코더, 공식 7-Zip과 양방향 호환). 자세한 구조는 [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

## 로드맵

- **PC별 실측으로 자동 엔진 보정**과 더 빠른 GPU 경로: [docs/REDESIGN-0.3.md](docs/REDESIGN-0.3.md), [docs/PERFORMANCE-RESEARCH.md](docs/PERFORMANCE-RESEARCH.md) 참고
- GPU 엔진: 작업 사이에 CUDA 컨텍스트와 버퍼 유지(한 번 실행하는 작업에서 GPU의 가장 큰 불리함은 시작 비용), page-lock 비용 없이 큰 배치
- **Intel / AMD 내장 그래픽 가속**: `Backend` 인터페이스에 Vulkan compute 또는 oneAPI/OpenCL 백엔드 추가
- MSI·실행 파일 코드 서명, Windows 11 최상위 메뉴(IExplorerCommand, 서명된 패키지 필요)
- Vyra가 만든 Deflate 압축과 `.gz`의 GPU 병렬 해제(청크 인덱스), 암호화(AES-256), 분할 압축
- `.lz4` 콘텐츠 체크섬 옵션(순차 xxHash 계산 필요)

## 라이선스

Vyra는 MIT 라이선스입니다. 함께 배포되는 서드파티 구성 요소(특히 NVIDIA nvCOMP 바이너리는 NVIDIA 라이선스)는 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)를 참고하세요.
