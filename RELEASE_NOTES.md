# Vyra v0.3.0 Release Notes

## Highlights

- **Shell-first redesign (no archive browser)**
  - Removed the archive browser, compress option dialog, drop view, and `Open with` file associations.
  - One-click Windows Explorer context menu (`VyraLayout = 3`):
    - Files & folders: **Compress to .7z** (Zstd default, or LZ4 in Settings) and **Compress to .zip (opens anywhere)** (Deflate, fastest level).
    - Archives (`.7z`, `.zip`, `.gz`, `.tgz`, `.lz4`): **Extract Here** (smart single-root / named-folder destination), **Extract to Folder**, and **Test Archive**.
  - Launching `Vyra.exe` with no arguments opens a compact **Settings** window (Explorer integration status/toggle for portable copies, `.7z` method, engine Auto/GPU/CPU, and UI language).
  - Kept `--add-gz` / `--add-lz4` and `vyra-cli gz|lz4`, as well as legacy `--compress` / `--extract-dialog` aliases for smooth upgrades.

- **Much faster extraction (up to ~6× faster on many-file `.7z` archives)**
  - Eliminated per-file reopen overhead (`SetFileInformationByHandle` sets timestamps and attributes on the open write handle before close).
  - Pre-creates directory trees level-by-level in parallel and offloads small files (≤ 16 MiB) to 8 writer threads while decoding continues.
  - Measured on 4,043 files (2.0 GiB) to NVMe SSD with Defender real-time protection on: **21–29 s (v0.2) → 3.4–4.8 s (v0.3)** vs 7-Zip 26.02 at 24.5–25.7 s.

- **GPU decode pipeline & nvCOMP 6.1**
  - Upgraded GPU backend to **nvCOMP 6.1** (`nvcomp64_6.dll`, resolved dynamically from `NVCOMP_VER_MAJOR`; nvCOMP 5.x remains supported at build time).
  - Overlaps CUDA initialization with header parsing and multi-threaded pinned read-ahead (`BlockReader`), runs up to 3 concurrent GPU decode slots, computes piece CRC32 on the GPU during `t` (no host download of decoded bytes), and breaks LZ4 batches on chunk grid boundaries.
  - In integrity verification (`vyra-cli t`) on large archives (45.8 GiB, 358k files), GPU decode achieves **2.21×** (Zstd) and **1.96×** (LZ4) over 32-core CPU. *Auto* selects GPU decoding when big LZ4/Zstd blocks decode to ≥ 4 GiB.

- **GPU decode timeout & automatic CPU fallback**
  - Added a per-slot download wait watchdog (default 10 s, configurable via `VYRA_GPU_DECODE_TIMEOUT_MS`). If a GPU kernel hangs on corrupt input (such as malformed Zstd frames), Vyra disables the GPU for the remainder of the process, skips blocking CUDA calls (`cudaDeviceSynchronize`, `cudaFreeHost`, `cudaHostUnregister`), falls back to the CPU backend for that batch and remaining work, and exits cleanly without hanging CUDA teardown.

- **CI**
  - Added GitHub Actions Windows CPU build and test workflow (`.github/workflows/build.yml`).

---

## 주요 변경 사항 (한국어)

- **탐색기 중심 재설계**: 압축 파일 브라우저·옵션 창·연결 프로그램 등록을 없애고, 우클릭 한 번으로 압축(`.7z` 기본 Zstd / `.zip`)·풀기(여기에 풀기 / 폴더로 풀기)·테스트만 수행하며 진행률 창만 띄웁니다. `Vyra.exe`를 인자 없이 실행하면 작은 설정 창이 열립니다.
- **압축 해제 대폭 가속**: 파일별 재열기 제거(열린 핸들로 시각·속성 기록), 깊이별 병렬 폴더 생성, 16 MiB 이하 소형 파일 8스레드 병렬 쓰기를 적용해 4,043개 파일(2.0 GiB) `.7z` 해제를 **21–29초 → 3.4–4.8초**로 단축했습니다.
- **GPU 디코드 파이프라인 및 nvCOMP 6.1**: CUDA 초기화와 미리 읽기 중첩, 3슬롯 동시 디코드, 검사 시 GPU 내 CRC32 계산으로 대용량(45.8 GiB) `t` 검사에서 32코어 CPU 대비 **Zstd 2.21배 / LZ4 1.96배** 속도를 달성했습니다. (원본 4 GiB 이상 대형 LZ4/Zstd 블록에서 자동 선택)
- **GPU 해제 타임아웃 및 CPU 폴백**: 손상된 Zstd 프레임 등에서 nvCOMP 커널이 멈출 경우 10초(`VYRA_GPU_DECODE_TIMEOUT_MS`) 후 GPU를 비활성화하고, 막히는 CUDA 정리 호출을 건너뛴 채 CPU 백엔드로 해당 배치와 남은 작업을 이어서 처리합니다.

## Downloads

- **Windows Installer**: `Vyra-0.3.0-x64.msi` (per-user by default without admin rights, or `ALLUSERS=1` for all users)
- **Portable**: `Vyra-0.3.0-win64.zip`
