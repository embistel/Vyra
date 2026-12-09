# Vyra v0.3.0 Release Notes

## Highlights

- **Shell-first redesign (no archive browser)**
  - Removed the archive browser, compress option dialog, drop view, and `Open with` file associations.
  - One-click Windows Explorer context menu (`VyraLayout = 4`):
    - Files & folders: **Compress to .7z** (Zstd default, or LZ4 in Settings) and **Compress to .zip** (Deflate, zlib-ng level 2).
    - Archives (`.7z`, `.zip`, `.gz`, `.tgz`, `.lz4`): **Extract Here** (smart single-root / named-folder destination), **Extract to Folder**, and **Test Archive**.
  - Launching `Vyra.exe` with no arguments opens a compact **Settings** window (Explorer integration status/toggle for portable copies, `.7z` method, engine Auto/GPU/CPU, and UI language).
  - English by default, for the app and its menus; Korean can be chosen in Settings (a portable copy's menu follows it, the installer's menu stays English).
  - Kept `--add-gz` / `--add-lz4` and `vyra-cli gz|lz4`, as well as legacy `--compress` / `--extract-dialog` aliases for smooth upgrades.

- **No Qt: a native Win32 app**
  - The progress window, the settings window and the prompts are now plain Win32 (dialog templates, Common Controls 6, TaskDialog). Qt and its DLLs, plugins and translation files are gone from the package.
  - Same behavior and settings as before (`HKCU\Software\embistel\Vyra` is read as the Qt builds wrote it); Korean strings live in the code instead of a `.qm` file.

- **Much faster extraction (up to ~6× faster on many-file `.7z` archives)**
  - Eliminated per-file reopen overhead (`SetFileInformationByHandle` sets timestamps and attributes on the open write handle before close).
  - Pre-creates directory trees level-by-level in parallel and offloads small files (≤ 16 MiB) to 8 writer threads while decoding continues.
  - Measured on 4,043 files (2.0 GiB) to NVMe SSD with Defender real-time protection on: **21–29 s (v0.2) → 3.4–4.8 s (v0.3)** vs 7-Zip 26.02 at 24.5–25.7 s.

- **Smaller zip archives**
  - Deflate's default level (1) now uses zlib-ng level 2 instead of 1, which adds dynamic Huffman codes; level 0 keeps zlib-ng 1. Applies to `.zip`, `.gz` and the CLI default.
  - Qt `lib` folder (2.0 GiB): 24.5% → 20.2% of the original size, 2.17 → 1.89 GiB/s on 32 cores (1.11 → 0.83 GiB/s on 8 cores). 20 uncompressed 8-bit images (1.64 GB): 76.7% → 60.8%, 1.7 → 1.25 GiB/s.

- **GPU decode pipeline & nvCOMP 6.1**
  - Upgraded GPU backend to **nvCOMP 6.1** (`nvcomp64_6.dll`, resolved dynamically from `NVCOMP_VER_MAJOR`; nvCOMP 5.x remains supported at build time).
  - Overlaps CUDA initialization with header parsing and multi-threaded pinned read-ahead (`BlockReader`), runs up to 3 concurrent GPU decode slots, computes piece CRC32 on the GPU during `t` (no host download of decoded bytes), and breaks LZ4 batches on chunk grid boundaries.
  - In integrity verification (`vyra-cli t`) on large archives (45.8 GiB, 358k files), GPU decode achieves **2.21×** (Zstd) and **1.96×** (LZ4) over 32-core CPU. *Auto* selects GPU decoding when big LZ4/Zstd blocks decode to ≥ 4 GiB.

- **GPU decode timeout & automatic CPU fallback**
  - nvCOMP's Zstd decompression kernel can stop making progress on some corrupt input. Before this release, extracting or testing such an archive on the GPU never finished.
  - Each GPU decode batch now waits at most 10 s (`VYRA_GPU_DECODE_TIMEOUT_MS`). After a timeout, Vyra stops using the GPU for the rest of the process, decodes that batch and the remaining work on the CPU (which reports the corruption and extracts the intact files), and exits without CUDA teardown.
  - While batches may be in flight, Vyra no longer calls CUDA functions that wait for the whole device (`cudaFree`, `cudaFreeHost`, `cudaHostUnregister`, `cudaDeviceSynchronize`). Behind a stuck kernel, such a call never returns and blocks every other thread's CUDA calls. Memory is released only once the device is idle.
  - Verified on corrupt archives: every run that used to hang now ends with a data error (exit code 2) within about 13 s. GPU decode speed is unchanged or slightly better.

- **CI**
  - Added GitHub Actions Windows CPU build and test workflow (`.github/workflows/build.yml`).

---

## 주요 변경 사항 (한국어)

- **탐색기 중심 재설계**: 압축 파일 브라우저·옵션 창·연결 프로그램 등록을 없애고, 우클릭 한 번으로 압축(`.7z` 기본 Zstd / `.zip`)·풀기(여기에 풀기 / 폴더로 풀기)·테스트만 수행하며 진행률 창만 띄웁니다. `Vyra.exe`를 인자 없이 실행하면 작은 설정 창이 열립니다. 앱과 메뉴는 기본이 영어이고, 설정에서 한국어를 고를 수 있습니다(휴대용 사본의 메뉴는 따라 바뀌고, 설치 프로그램의 메뉴는 영어로 남습니다).
- **Qt 제거, 네이티브 Win32 앱**: 진행률 창·설정 창·확인 창을 Win32(대화 상자 템플릿, 공용 컨트롤 6, TaskDialog)로 다시 만들어 Qt DLL·플러그인·번역 파일이 패키지에서 빠졌습니다. 동작과 설정(`HKCU\Software\embistel\Vyra`)은 그대로이고, 한국어 문자열은 `.qm` 파일 대신 코드에 들어 있습니다.
- **압축 해제 대폭 가속**: 파일별 재열기 제거(열린 핸들로 시각·속성 기록), 깊이별 병렬 폴더 생성, 16 MiB 이하 소형 파일 8스레드 병렬 쓰기를 적용해 4,043개 파일(2.0 GiB) `.7z` 해제를 **21–29초 → 3.4–4.8초**로 단축했습니다.
- **zip 압축률 개선**: Deflate 기본 수준(1)이 zlib-ng 수준 1 대신 2를 씁니다(동적 허프만 부호. 수준 0은 zlib-ng 1 그대로). `.zip`·`.gz`와 CLI 기본값에 적용됩니다. Qt `lib` 폴더(2.0 GiB)에서 원본 대비 24.5% → 20.2%, 32코어 속도 2.17 → 1.89 GiB/s(8코어 1.11 → 0.83), 압축하지 않은 8비트 이미지 20개(1.64 GB)에서 76.7% → 60.8%, 1.7 → 1.25 GiB/s입니다.
- **GPU 디코드 파이프라인 및 nvCOMP 6.1**: CUDA 초기화와 미리 읽기 중첩, 3슬롯 동시 디코드, 검사 시 GPU 내 CRC32 계산으로 대용량(45.8 GiB) `t` 검사에서 32코어 CPU 대비 **Zstd 2.21배 / LZ4 1.96배** 속도를 달성했습니다. (원본 4 GiB 이상 대형 LZ4/Zstd 블록에서 자동 선택)
- **손상 파일에서 GPU 해제가 멈추던 문제 수정**: 일부 손상된 Zstd 데이터에서는 nvCOMP 해제 커널이 끝나지 않아, 이전에는 풀기·검사가 영원히 끝나지 않았습니다.
  - 이제 배치마다 최대 10초(`VYRA_GPU_DECODE_TIMEOUT_MS`)만 기다립니다. 넘기면 그 프로세스에서 GPU를 더 쓰지 않고, 해당 배치와 남은 작업을 CPU로 처리합니다(손상 위치를 알리고 나머지 파일은 풉니다).
  - 배치가 진행 중일 수 있는 동안에는 장치 전체를 기다리는 CUDA 호출(`cudaFree`·`cudaFreeHost`·`cudaHostUnregister`·`cudaDeviceSynchronize`)을 하지 않고, 메모리 해제는 장치가 쉴 때만 합니다. 멈춘 커널 뒤에서 이런 호출이 다른 스레드까지 막던 문제입니다.
  - 손상 파일 시험에서 멈추던 경우가 모두 약 13초 안에 데이터 오류(종료 코드 2)로 끝났습니다. GPU 해제 속도는 그대로이거나 조금 빨라졌습니다.

## Downloads

- **Windows Installer**: `Vyra-0.3.0-x64.msi` (per-user by default without admin rights, or `ALLUSERS=1` for all users)
- **Portable**: `Vyra-0.3.0-win64.zip`
