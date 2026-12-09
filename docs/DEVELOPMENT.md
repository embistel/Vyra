# 개발자 안내서

## 구조

| 경로 | 내용 |
|---|---|
| `src/core` | UI와 무관한 C++17 코어: 백엔드, 압축 파이프라인, zip/7z/gz/lz4 리더·라이터, 스트리밍 디코더 |
| `src/core/gpubackend.cu` | nvCOMP 배치 백엔드 (Deflate / LZ4 / Zstd, CUDA) |
| `src/cli` | `vyra-cli` (7-Zip `7z` 명령과 비슷한 a / x / t / l / info / bench, 파일별 gz / lz4) |
| `src/app` | Win32 앱: 탐색기 동사 처리(`app.cpp`), 진행률 창, 설정 창, 설정 값(`settings.cpp`, 레지스트리), 다중 선택 수집기, UI 문자열(`text.cpp`), 공용 창 도우미(`winui.cpp`). 창 배치는 `resources/windows.rc`의 대화 상자 템플릿. 압축 파일 탐색 창은 없음 |
| `src/platform` | Windows 탐색기 통합 (HKCU 레지스트리) |
| `tests` | `core_test.cpp`(왕복 테스트), `interop_test.py`(7-Zip·Python 호환, 엄격한 LZ4 프레임 디코더), `backend_bench.cpp` |
| `scripts` | 빌드, 패키징, 아이콘 생성 |

## 백엔드 인터페이스

`core/backend.h`의 `Backend`는 독립 청크 묶음을 한 번에 압축/해제합니다.

```cpp
virtual void compress(Method, int level, const uint8_t *input, const std::vector<Span> &chunks, ChunkOutput &out);
virtual void compressChecked(...);  // + 입력 범위 CRC32 (CPU는 청크마다 CRC와 압축을 한 번에)
virtual bool compressFramed(...);   // + 컨테이너 프레이밍과 CRC를 백엔드 안에서 (GPU)
virtual std::size_t prepareCompress(Method, int level, size_t chunk, size_t batch); // 작업 전 할당
virtual int concurrency() const;    // 동시에 받을 수 있는 호출 수 (GPU 슬롯 수)
virtual bool registerHost(void *, size_t); // 이미 쓴 메모리를 page-lock (GPU)
```

- `CpuBackend`: 스레드 풀에서 청크별로 zlib-ng / LZ4 / Zstd. Deflate 청크는 `Z_SYNC_FLUSH`로 끝냅니다 (`DeflateShape::SyncFlushed`). 출력은 최악 크기 슬롯에 그대로 두고(`ChunkOutput::sizes`) 이어 붙이지 않습니다. 소비하는 쪽(프레이밍, 라이터)이 어차피 복사하기 때문입니다.
- `GpuBackend`: 아래 "GPU 파이프라인" 참조. 프로세스당 장치별로 하나만 만들어 작업 사이에 CUDA 컨텍스트, 장치 버퍼, pinned 블록을 재사용합니다.
- **Intel/AMD 내장 GPU 백엔드 추가 방법**: 같은 인터페이스를 Vulkan compute 또는 oneAPI/OpenCL로 구현하고 `selectBackend()`에 연결하면 파이프라인·형식 코드는 그대로 씁니다. 출력은 청크마다 표준 raw Deflate / LZ4 block / Zstd frame이면 됩니다.

## 압축 파이프라인 (`core/archive.cpp`)

1. **스캔**: 입력 경로를 순회해 항목 목록과 전체 크기를 만듭니다. 출력 파일 자신은 건너뜁니다.
2. **엔진 선택 (Auto)**: 256 MiB 미만 작업은 CPU(CUDA 시작 0.5초가 더 큼). 그 밖에는 가장 큰 파일의 앞 1 MiB를 CPU 1스레드로 압축해 `속도 × 스레드 수 × 0.7`을 GPU 경로의 실제 처리량(약 2 GiB/s, 시작·전송·기록 포함)과 비교합니다. GPU를 쓰면 CUDA 초기화를 백그라운드 스레드에서 바로 시작합니다.
3. **스트림 배정**: zip은 비어 있지 않은 파일마다 스트림 하나, 7z는 솔리드 블록 크기까지 파일을 모아 폴더 하나, gz / lz4는 파일마다 출력 파일 하나. `compressEachFile`은 각 파일 옆에 `<파일>.gz|.lz4`를 정하고, 출력이 이미 있거나 이미 `.gz`/`.tgz`/`.lz4`인 파일은 경고로 남기고 건너뜁니다(`planSingleFileOutputs`). `createArchive`에 gz / lz4를 주면 지정한 경로에 파일 하나만 받습니다.
4. **리더 스레드**: 배치(GPU 64 MiB, CPU 32 MiB)에 파일 조각을 배치하고 청크(기본 64 KiB)를 자릅니다. 읽기는 I/O 풀(8스레드)에서 4 MiB 조각으로 병렬 수행하며, 리더와 I/O 스레드는 압축보다 높은 우선순위로 돕니다(읽기가 대개 병목).
   - GPU 작업은 배치 두 개를 동시에 읽습니다(읽기 레인 2개가 같은 I/O 풀을 씀). 한 배치의 마지막 조각을 기다리는 동안 I/O 스레드가 다음 배치를 읽어, 8코어에서 2–6% 빨랐습니다. 배치는 순서 없이 압축 단계로 가고 기록 단계가 순서를 되돌립니다. 파일 매핑을 쓰는 CPU 작업은 한 번에 하나입니다.
   - LZ4 배치는 그 스트림의 64 KiB 청크 격자에서 끝납니다. 배치 중간에서 시작한 7z 폴더도 프레임의 마지막 블록만 짧아서, 해제할 때 CRC 조각을 미리 놓을 수 있습니다.
   - 입력 버퍼는 일반 페이지라 GPU 준비 전에도 읽기를 시작합니다(최대 1.5 GiB 선행). GPU가 준비되면 리더가 버퍼를 **채우기 직전에** `cudaHostRegister`합니다. 쓰는 중인 메모리를 등록하면 업로드된 데이터가 깨질 수 있습니다(실제로 겪은 버그).
   - CPU 작업에서 한 파일의 연속 구간인 배치는 일부(60%)를 복사 대신 파일 매핑으로 처리합니다. 매핑은 프로세스 페이지 테이블에서, 복사는 파일 캐시에서 직렬화되므로 섞을 때 가장 빠릅니다. 매핑한 페이지는 I/O 스레드가 미리 건드리고(`PrefetchVirtualMemory`는 작업 집합에 매핑하지 않아 효과가 없었음), 해제는 별도 스레드가 합니다(32 MiB당 약 10 ms).
5. **코덱 워커**: GPU는 슬롯 수만큼, CPU는 2개. GPU 작업에서는 CPU 워커가 즉시 시작해 CUDA 초기화 동안 압축하고(하이브리드), GPU 워커가 준비되면 합류합니다. 엔진이 섞여도 출력은 유효합니다(LZ4 블록 독립, Deflate 바이트 정렬 비종결 블록, Zstd 다중 프레임).
6. **후처리 단계**: CPU 배치의 Deflate 결합 / LZ4 프레이밍. GPU 배치는 이미 장치에서 프레이밍되어 그대로 지나갑니다.
7. **라이터**: 배치 순서를 복원(sequence 번호)해 zip 로컬 헤더/데이터 또는 7z 팩 스트림을 기록합니다. 출력은 직접 I/O(`FILE_FLAG_NO_BUFFERING`, 16 MiB 정렬 블록을 쓰기 스레드 4개가 병렬 기록)로 씁니다. NVMe에서 캐시 경유 쓰기(0.85 GB/s)의 약 3배입니다. 헤더 패치(`writeAt`)는 닫을 때 일반 핸들로 적용합니다. 임시 파일 `*.vyra-partial`에 쓴 뒤 이름을 바꾸므로 실패·취소 시 기존 파일이 손상되지 않습니다. gz / lz4는 `writerLoopPerFile`이 파일마다 같은 방식(임시 파일 → 헤더, 데이터, 트레일러 → 이름 변경, 수정 시각 복사)으로 씁니다. 취소·실패 시 이미 끝난 출력은 남고(gzip과 같음), 쓰던 파일의 임시 파일은 지웁니다.

CLI는 작업과 출력이 끝나면 `TerminateProcess`로 바로 끝냅니다. CUDA 컨텍스트, page-locked 메모리, DLL 정리를 건너뛰어 실행당 수백 ms를 아낍니다(`VYRA_CLEAN_EXIT`이면 정상 종료, 프로파일러용).

## GPU 파이프라인 (`core/gpubackend.cu`)

- **슬롯**: 배치 하나에 필요한 장치 버퍼(입력, nvCOMP 출력, 패킹 결과, 임시, 메타데이터)와 pinned 메타데이터 블록, 이벤트. 장치 여유 메모리에 맞춰 최대 4개를 쓰고, 하나도 안 들어가면 Auto는 CPU로 갑니다.
- **스트림 3개**: 업로드, 압축, 다운로드. 코덱 스레드마다 슬롯 하나를 빌려 업로드 → 압축(nvCOMP) → CRC32(`nvcompBatchedCRC32Async`) → Deflate 끝 비트 찾기 → 크기·오프셋 prefix sum → 패킹/프레이밍을 모두 장치에서 실행합니다. 호스트는 결과 블록 한 번만 받습니다.
- **패킹**: 결과가 호출자의 pinned 출력 버퍼에 들어가면 패킹 커널이 다운로드 스트림에서 PCIe로 직접 씁니다(zero-copy). 압축 스트림은 그동안 다음 배치를 처리하고, 복사 엔진 대기열(업로드 뒤 줄서기)도 거치지 않습니다.
- **Deflate 끝 비트**: nvCOMP 청크는 정확히 `ceil(끝비트/8)` 바이트입니다. 동적 블록 헤더에서 EOB 부호를 구한 뒤 마지막 바이트의 후보 8곳 중 "EOB 부호 + 0 패딩"에 맞는 곳이 정확히 하나면 그 위치를 씁니다. 아니면 전체 허프만 순회. `VYRA_VERIFY_DEFLATE_SCAN=1`이면 모든 결과를 전체 순회로 교차 검증합니다(테스트는 항상 켬).
- 입력 버퍼는 업로드가 끝나는 즉시 호출자에게 돌려줍니다(`CompressExtras::inputReleased`).

GPU 관련 실측 메모 (Windows, GeForce = WDDM 드라이버, HAGS 꺼짐):

- `cudaFree`/`cudaFreeHost`는 장치 전체를 동기화합니다. 작업 전에 `prepareCompress`로 모두 할당하고, 실행 중 할당은 0이어야 합니다(`VYRA_PROFILE`이 개수를 출력).
- WDDM은 명령을 모아서 제출합니다. 큐에 넣은 직후 `cudaStreamQuery`로 즉시 제출시킵니다.
- `cudaSetDevice()`가 다른 스레드의 `cudaStreamSynchronize()`가 끝날 때까지 대기합니다. 장치 선택은 스레드당 한 번만 하고, 대기는 blocking-sync 이벤트로 합니다.
- CUDA 시작(cuInit + 컨텍스트) 약 0.45초, `cudaMallocHost` 384 MiB 약 0.2초, 이미 쓴 384 MiB의 `cudaHostRegister`는 7 ms. 파일 매핑 뷰는 등록할 수 없습니다.
- 작은 배치(64 MiB = 청크 1,024개)에서는 nvCOMP LZ4 커널이 GPU를 다 채우지 못합니다(5 GB/s, 256 MiB에서는 7.8 GB/s). 대신 pinned 메모리와 시작·종료 비용이 줄어 실제 실행에서는 64 MiB가 낫습니다.

버퍼(`ByteBuffer`, `HostBuffer`)와 배치 객체는 재사용하며 0으로 채우지 않습니다. 수백 MiB 단위에서는 초기화와 페이지 폴트가 눈에 띄게 느리기 때문입니다.

### Deflate 결합 (`core/deflatestream.cpp`)

nvCOMP의 청크는 각각 완결된 raw Deflate 스트림입니다. ZIP 항목과 7z Deflate 폴더는 하나의 스트림이어야 하므로:

1. `scanDeflate()`가 출력을 만들지 않고 블록을 따라가며(허프만 테이블 + 긴 코드 fallback) 마지막 블록의 `BFINAL` 비트 위치와 EOB 끝 비트 위치를 찾습니다.
2. 스트림의 마지막 청크가 아니면 `BFINAL`을 지우고, 끝 바이트의 패딩 비트를 0으로 만든 뒤 빈 stored 블록을 붙입니다. 헤더 3비트가 남은 패딩에 들어가면 `00 00 FF FF`, 아니면 `00` 한 바이트를 더 붙입니다.
3. CPU 백엔드 청크는 이미 sync-flush로 끝나므로 스트림의 마지막에만 최종 빈 고정 블록 `03 00`을 붙입니다.

배치 경계에서 백엔드가 달라도(예: 스트림 앞부분은 GPU, 뒷부분은 CPU) 결과는 유효합니다.

### LZ4 / Zstd

- LZ4: 스트림 시작 청크 앞에 프레임 헤더(`FLG=0x60` 독립 블록, BD=64 KiB), 블록마다 4바이트 크기(압축이 안 되면 최상위 비트를 세우고 원본 저장), 스트림 끝에 EndMark. `.lz4` 파일은 라이터가 콘텐츠 크기를 담은 헤더(`FLG=0x68`, BD는 청크 크기에 맞는 64 KiB / 256 KiB / 1 MiB / 4 MiB)를 직접 씁니다.
- Zstd: nvCOMP/libzstd가 청크마다 완결된 프레임(콘텐츠 크기 포함)을 만듭니다.
- 해제 시 `FrameParser`가 프레임/블록 경계를 나눠 배치 단위로 병렬 해제합니다. LZ4 헤더 체크섬은 직접 확인합니다. 연결 블록 LZ4, 블록/콘텐츠 체크섬이 있는 LZ4 프레임(`lz4` 도구는 기본으로 콘텐츠 체크섬을 씀), 콘텐츠 크기가 없는 Zstd 프레임을 만나면 그 지점부터 스트리밍 디코더(liblz4 / libzstd, 체크섬 검증)로 전환합니다.

## 형식 세부

- **ZIP**: UTF-8 이름(플래그 11), 크기를 아는 상태로 로컬 헤더를 쓰고 데이터 후에 CRC/크기를 덮어써서 데이터 디스크립터를 쓰지 않습니다. 4 GiB에 가까운 파일은 로컬 헤더에 ZIP64 extra를 미리 둡니다. 중앙 디렉터리에 NTFS 시간(0x000A). 읽을 때는 OEM 코드 페이지 이름(CP949 등), Info-ZIP 유니코드 경로(0x7075), ZIP64를 지원합니다.
- **7z**: 헤더는 압축하지 않은 일반 헤더(kHeader)로 씁니다. 폴더당 코더 1개, SubStreamsInfo에 파일별 크기·CRC, FilesInfo에 이름·수정 시각·속성·빈 스트림/빈 파일 비트. 읽을 때는 압축 헤더(kEncodedHeader), LZMA/LZMA2, BCJ 체인을 지원합니다.
- 메서드 ID: Copy `00`, Deflate `040108`, LZMA `030101`, LZMA2 `21`, BCJ `03030103`, LZ4 `04F71104`, Zstd `04F71101`. LZ4/Zstd 속성은 7-Zip-zstd 규약의 5바이트 `{ver major, ver minor, level, 0, 0}`.
- **gz** (RFC 1952): 멤버 하나. 헤더 `1F 8B 08`, FLG = FEXTRA(+ 이름이 ASCII면 FNAME), MTIME, XFL 0, OS 11(NTFS), extra 하위 필드 `Vy`(길이 8, 64비트 원본 크기. 4 GiB를 넘는 파일도 목록에 정확한 크기). 본문은 결합된 Deflate 스트림(빈 파일은 `03 00`), 끝에 CRC32와 ISIZE. 읽을 때는 여러 멤버(`cat a.gz b.gz`)와 끝의 0 패딩을 허용하고 멤버마다 CRC32·크기를 검증합니다. 헤더의 이름이 압축 파일 자신의 이름과 같으면(Python tarfile이 만든 `x.tgz`) 압축 파일 이름에서 확장자를 뗀 이름(`.tgz`는 `.tar`)을 씁니다. 목록의 크기·CRC는 단일 멤버 파일 기준입니다.
- **lz4**: LZ4 프레임 하나(독립 블록, 콘텐츠 크기, 체크섬 없음). 이름은 저장하지 않으므로 압축 파일 이름에서 `.lz4`를 뗀 이름으로 풉니다.

## 해제

- ZIP: 항목별로 스레드 풀에서 병렬(큰 항목 먼저). Store / Deflate / Zstd(93).
- 7z: 작은 폴더는 병렬, 큰 폴더는 하나씩 처리하면서 내부를 배치 병렬 해제. GPU 백엔드는 잠금 프록시로 직렬화합니다.
- gz: zlib-ng inflate로 직렬(멤버 경계를 모르면 나눌 수 없음). lz4: CPU 배치 병렬.
- 엔진: 자동은 7z의 큰 LZ4/Zstd 폴더가 풀면 4 GiB 이상일 때 GPU로 풉니다(`kAutoGpuDecodeBytes`, `m_gpuDecode`). 헤더를 읽기 전에 압축 파일이 그 30%(1.2 GiB) 이상이면 CUDA를 미리 시작하고, 헤더를 읽은 뒤 정합니다. CPU로 정하면 미리 시작한 비용이 약 0.07초 듭니다. 그 밖(작은 7z, zip, `.lz4`, `.gz`)은 CPU입니다. `--gpu`/`--cpu`는 크기와 관계없이 따릅니다. GPU 해제는 7z 큰 폴더에서 다음처럼 겹쳐 돕니다(실측은 [PERFORMANCE-RESEARCH.md](PERFORMANCE-RESEARCH.md) 3절):
  - CUDA 시작은 `extractSevenZ` 시작과 동시에 다른 스레드에서 합니다. 헤더를 읽고 나면 그 스레드가 `Backend::prepareDecompress`로 슬롯 버퍼를 잡고 커널을 데웁니다(유효한 작은 프레임을 한 번 디코드). 그동안 `BlockReader`가 큰 폴더들을 미리 읽습니다.
  - `BlockReader`: 큰 폴더 전부를 범위 목록으로 받아, 스레드 여러 개(`VYRA_READERS`, 기본 8)가 블록(LZ4/Zstd 64 MiB)을 조각으로 나눠 파일 순서대로 읽습니다. 앞서 읽는 양은 블록 8개이고, GPU일 때는 물리 메모리의 1/16(최대 1 GiB)입니다. 블록 메모리는 백엔드에 등록(page-lock)되고, 다 읽은 뒤 쉬는 스레드가 남는 버퍼를 풀어 끝날 때 해제 비용이 몰리지 않게 합니다.
  - `ChunkedDecoder::feedShared`: 블록을 복사 없이 입력으로 씁니다. 앞 블록에서 해석하지 못한 끝부분은 블록 앞의 4 MiB 여유 공간으로 옮기고, 넘치면 `feed`(복사)로 갑니다. GPU는 작업 3개를 동시에 돌립니다(`VYRA_DECODE_WORKERS`, 1–4).
  - 검사(`t`)에서는 디코드 결과를 GPU에 두고 항목별 CRC32 조각만 받습니다(`decompressChecked`, `DecompressExtras::discardOutput`). 조각은 작업을 넣을 때 예상 크기로 정하고 받을 때 확인합니다. 틀린 작업은 호스트로 다시 디코드하고, 다음 작업부터는 실제 위치로 맞춰 계속 예측합니다(맞는 위치에서 놓은 작업이 세 번 연속 틀리면 예측을 그만둠).
  - LZ4 예측이 맞으려면 프레임의 마지막 블록만 짧아야 합니다. 그래서 압축할 때 LZ4 배치는 그 스트림의 청크 격자에서 끝납니다(`readerLoop`의 `gridBatches`).
- 쓰기: CRC가 없는 항목(`.lz4`, 멤버마다 검증하는 `.gz`)은 CRC를 계산하지 않습니다. 큰 7z 폴더(하나씩 처리)의 64 MiB 이상 파일은 직접 I/O로 씁니다. 병렬로 처리하는 작은 폴더는 버퍼(직접 I/O 쓰기는 파일마다 96 MiB 버퍼와 스레드 4개).
- **파일마다 드는 비용**: 이 PC(Defender 실시간 보호 켜짐)에서 파일이나 폴더를 하나 만드는 데 약 2–3 ms가 듭니다. 크기와 거의 무관합니다. 그래서 파일이 많은 압축 파일은 디코드가 아니라 이 비용이 좌우합니다. 줄이는 방법 네 가지:
  - 수정 시각과 속성은 쓰던 핸들로, 마지막 쓰기 뒤 닫기 전에 넣습니다(`OutFile::close(&FileMetadata)`, `SetFileInformationByHandle(FileBasicInfo)`). 예전에는 닫은 뒤 `applyFileMetadata`가 파일을 다시 열었는데, 이것이 비용을 두 배로 만들었습니다.
  - 파일마다 하던 `create_directories`·`exists`를 없앴습니다. 받을 폴더를 미리 모아(`createFolders`) 깊이별로 나눠 스레드 여러 개가 만들고(부모 먼저), 파일 열기가 실패할 때만 폴더를 만들거나 읽기 전용·숨김 속성을 풀고(`makeOverwritable`) 한 번 더 엽니다.
  - 7z 큰 폴더는 하나의 스트림이라 파일을 차례로 받습니다. 16 MiB 이하 파일은 메모리에 모아 쓰기 스레드(`FileWriters`, 기본 8개, `VYRA_WRITERS`로 조정, 0이면 끔)에 넘기고 디코더는 계속 진행합니다. 대기열 메모리는 256 MiB로 제한합니다. 같은 경로가 두 번 나오는 압축 파일(대소문자 무시, `pathKey`)은 순서를 지키려고 끕니다. 취소하면 대기 중인 파일은 버리고, 폴더 시각은 모든 쓰기가 끝난 뒤 넣습니다.
  - zip은 항목별로 모든 스레드에서 풀되, 16 MiB 이하 항목은 동시에 쓰기 스레드 수만큼만 처리하고(`SmallFileGate`) 메모리에 풀어 `writeWholeFile`로 씁니다(stdio 버퍼 없이 핸들 하나로 쓰기와 메타데이터). 같은 경로가 두 번 나오면 압축 파일 순서대로 하나씩 풉니다(덮어쓰기면 뒤의 것, 기존 유지면 앞의 것이 남음).
  - 쓰기 스레드는 8개가 이 PC에서 가장 빨랐습니다. 16·32개는 오히려 느렸습니다(파일 시스템·검사 경합으로 보임).
- 디코드와 쓰기 겹치기(`ChunkedDecoder`에서 다음 묶음을 도우미 스레드로 디코드)는 시험했지만 이 PC에서 차이가 측정되지 않아 넣지 않았습니다. 메모리 채널이 3개뿐이라 디코드와 CRC가 대역폭을 다툽니다.
- 폴더 시각: 예전에는 `finishDirectories`가 디렉터리 플래그 없이 폴더를 열어 실패했고, 폴더 시각이 복원되지 않았습니다(고침).
- 경로 안전성: `..` 포함 항목은 건너뛰고, 드라이브 문자·Windows 금지 문자는 `_`로 바꿉니다 (`safeRelativePath`).

## 탐색기 통합

`HKCU\Software\Classes` 아래 (메뉴 구성 4):

- `*\shell\Vyra`, `Directory\shell\Vyra`: `MUIVerb`, `Icon`, `SubCommands=""` + `shell\10add7z|20addzip\command` (`--add-7z`, `--add-zip`)
- `SystemFileAssociations\.7z|.zip|.gz|.tgz|.lz4\shell\VyraExtract`: `shell\10here|20folder|30test\command` (`--extract-here`, `--extract-folder`, `--test`)
- "연결 프로그램" 등록은 없습니다. 구성 1–2가 쓰던 `OpenWithProgids\Vyra.Archive` 값, `Vyra.Archive`, `Applications\Vyra.exe`는 설치·제거 때 지웁니다(`kOwnedKeys`). 파일별 `.gz` / `.lz4` 압축은 메뉴에서 빠졌고 `--add-gz` / `--add-lz4`와 `vyra-cli gz|lz4`로 남았습니다.
- 설치 프로그램은 같은 키를 HKMU에 씁니다(아래 "설치 프로그램" 참고). 아래 자동 갱신과 설정 창의 메뉴 버튼은 휴대용 사본이 쓴 사용자별 메뉴에만 적용됩니다.
- `*\shell\Vyra`의 `VyraLayout` 값이 메뉴 구성의 버전입니다(현재 4: 구성 3에서 .zip 메뉴 글자를 줄임). 실행한 exe가 등록된 exe(첫 압축 동사의 명령에서 읽음, `registeredExecutable()`)와 같고 값이 다르면(이전 버전 설치) 다시 설치합니다. 작업을 맡는 프로세스(설정 창, 또는 다중 선택 수집이 끝난 수집자)만 하므로, 다중 선택으로 프로세스가 여러 개 떠도 한 번만 씁니다. 다른 위치의 Vyra(예: 빌드 폴더)는 남의 통합을 바꾸지 않습니다. 동사·형식을 바꾸면 `kLayout`을 올리세요.

정적 동사는 선택한 파일마다 프로세스를 하나씩 띄웁니다. `singleinstance.cpp`의 수집기가 첫 프로세스를 수집자로 정하고(사용자·동사별 뮤텍스 `Local\Vyra-collect-<SID>-<동사>`) 나머지 경로를 이름 있는 파이프(`\\.\pipe\Vyra-collect-<SID>-<동사>`, 현재 사용자만 접근, 원격 연결 거부)로 받은 뒤 600 ms 동안 새 요청이 없으면(최대 8초) 하나의 작업으로 실행합니다. 보내는 쪽은 `FlushFileBuffers`로 수집자가 다 읽었는지 확인하고, 수집자가 읽지 않고 닫았으면(수집을 막 끝낸 경우) 자기 경로를 직접 처리합니다.

`app.cpp`의 동사 처리:

- 동사는 대화상자 없이 `Settings::compressOptions()`(7z는 설정의 Zstd/LZ4, zip·gz는 Deflate, 수준 1, 설정의 엔진)로 압축하고, 출력 이름은 `Settings::archivePathFor()`(`<이름>.7z`, 있으면 `<이름> (2).7z`, 여러 개면 부모 폴더 이름)로 정합니다. 해제는 같은 이름 파일이 있으면 한 번만 묻습니다(`confirmOverwrite`).
- 구성 1–2 메뉴의 동사는 숨은 옵션으로 받습니다: `--compress` → `--add-7z`, `--extract-dialog` → `--extract-folder`. MSI 메뉴는 새 MSI가 설치될 때까지 예전 동사를 부르기 때문입니다.
- 동사 없이 경로만 받으면(exe에 끌어다 놓기, 예전 "연결 프로그램") 모두 압축 파일이면 여기에 풀기, 아니면 `.7z`로 압축합니다.
- 동사가 끝나면 `TerminateProcess`로 바로 끝냅니다(CLI와 같은 이유). 설정은 바꿀 때 레지스트리에 바로 쓰므로 따로 기록할 것이 없습니다.
- 인자가 없으면 설정 창(`settingswindow.cpp`)을 띄웁니다. 설정은 `HKCU\Software\embistel\Vyra`의 `quick\method7z`, `quick\engine`(DWORD), `ui\language`(문자열)에 저장합니다. Qt 판(QSettings)이 쓴 값도 그대로 읽습니다(숫자는 DWORD나 문자열). 0.2의 옵션 대화상자는 7z 방식을 LZ4로 저장해 두었기 때문에, 한 번 클릭용 기본값은 새 키를 씁니다.

## 설치 프로그램 (MSI)

`scripts/build-msi.ps1`이 `package.ps1`로 파일을 모은 뒤 `installer/Product.wxs`로 `out/Vyra-<버전>-x64.msi`를 만들고 ICE 검증까지 합니다.

- **WiX 5.0.2**: LMDB Archiver와 같은 메이저 버전이고 라이선스는 MS-RL입니다.
  - nuget.org에서 `build/tools`로 받은 다음, nuget.org 카탈로그의 SHA-512와 비교해서 맞을 때만 씁니다.
  - .NET SDK는 필요 없습니다. 패키지에 `rollForward: Major`가 있어서 .NET 6 이상 런타임이면 실행됩니다.
- **설치 범위**: `Scope="perUserOrMachine"`.
  - 기본은 현재 사용자용입니다(`ALLUSERS=2`, `MSIINSTALLPERUSER=1`). 관리자 권한 없이 `%LOCALAPPDATA%\Programs\Vyra`에 설치됩니다.
  - `ALLUSERS=1`이면 모든 사용자용으로 Program Files에 설치되고 관리자 권한이 필요합니다.
  - 레지스트리 루트는 HKMU라서, 사용자용 설치는 HKCU에, 모든 사용자용 설치는 HKLM에 씁니다.
- **같은 버전 다시 설치**: 다시 빌드해도 버전이 같으므로 `MajorUpgrade AllowSameVersionUpgrades="yes"`로 설치된 것을 교체합니다. 그래서 ICE61 경고는 예상된 것입니다.
- **메뉴**:
  - `ShellIntegration::install`과 같은 키와 명령을 쓰고, `VyraLayout=4`와 `VyraInstaller=msi`를 함께 씁니다.
  - 글자는 간접 문자열 `@Vyra.exe,-<id>`이고, `resources/windows.rc`의 문자열 표(221–222 압축, 230 풀기 메뉴 이름, 231–233 풀기·테스트)에서 옵니다.
  - 표는 영어 하나이고 언어 중립(neutral)으로 둡니다. 앱의 기본 언어가 영어이고, 설치 프로그램의 메뉴는 설정 창에서 고른 언어를 따를 수 없기 때문입니다(휴대용 사본의 메뉴는 따릅니다). 0.3.0까지는 영어(en-US)와 한국어 표를 두고 Windows 표시 언어로 골랐습니다.
  - 탐색기는 이 문자열을 id별로 캐시(MuiCache)합니다. 글자를 바꿀 때는 id도 새로 정하세요. 그래서 구성 3은 0.2의 101–120 대신 201번대를, 구성 4는 221번대를 씁니다.
- **소유권**:
  - `VyraInstaller=msi`가 있거나 HKLM에 메뉴가 있으면 `ShellIntegration::isInstallerManaged()`가 참입니다.
  - 이때 앱은 메뉴를 쓰거나 지우지 않습니다. 설정 창의 메뉴 버튼, `--install-shell`/`--uninstall-shell`, 언어 변경 시 갱신, 자동 갱신 모두 해당됩니다.
  - 모든 사용자용 MSI 메뉴를 휴대용 사본의 사용자별 메뉴가 가리는 경우(같은 이름이면 HKCU가 이김)는 설정 창에서 그 사용자별 메뉴만 제거하도록 안내합니다.
- **시험 방법**: 사용자용 설치는 관리자 권한이 필요 없어 이 PC에서 끝까지 시험했습니다(0.2는 메뉴 구성 2, 0.3.0은 구성 3 MSI로 2026-12-08에 다시).
  - `msiexec /i ... /qn`으로 설치하고 파일, 레지스트리, 시작 메뉴, 메뉴 글자 해석을 확인했습니다.
  - 구성 3: `.7z`·`.zip`·`.gz`·`.tgz`·`.lz4` 모두에 `VyraExtract` 키가 들어가고, 201–213번 간접 글자가 한국어로 해석됩니다. 프로그램 추가/제거 항목(`HKLM\...\Uninstall\{제품 코드}`)은 사용자별 설치인데도 `HKLM`에 기록됐습니다(메뉴와 제품 등록은 `HKCU`). 제거하면 함께 지워집니다.
  - 설치된 exe로 탐색기 명령을 실행했습니다. 다중 선택 동시 실행도 포함합니다(구성 3에서는 경로 4개를 준 `--add-zip` 한 번, `--add-7z`·`--extract-here`·`--extract-folder`).
  - 같은 버전을 다시 설치해서 제품 등록이 하나만 남는지 확인했습니다.
  - `msiexec /x ... /qn`으로 제거한 뒤 아무것도 남지 않는지 확인했습니다.
  - 모든 사용자용 설치(UAC)는 직접 시험해야 합니다.

## 진단 도구

- `VYRA_PROFILE=1`: 프로세스 시작 기준 시각표, 단계별 시간(읽기/압축/후처리/기록), Auto 판단, GPU 슬롯·호출 통계를 stderr에 출력. `VYRA_PROFILE=2`는 배치별·GPU 호출별 타임라인도 출력. 해제에서는 헤더 읽기·폴더 생성·디코드 끝·쓰기 끝·폴더 시각의 시각과, 디코더 스레드가 큰 파일 쓰기와 쓰기 대기열에서 보낸 시간을 출력
- `VYRA_WRITERS=<n>`: 해제 쓰기 스레드 수(기본 8). 0이면 7z는 디코더가 직접 쓰고, zip은 작은 항목을 하나씩 씀
- `VYRA_AUTO=cpu|gpu`: Auto 엔진 판단을 고정, `VYRA_HYBRID=0..3`: 하이브리드 모드(0 끔, 1 GPU 준비 전까지만 CPU(스레드 4개 이하의 기본), 2 기본, 3 테스트용 혼합)
- `VYRA_READERS=<n>`: 7z 큰 폴더 미리 읽기 스레드 수(기본 8), `VYRA_DECODE_WORKERS=1..4`: GPU 동시 디코드 작업 수(기본 GPU 3, CPU 1), `VYRA_GPU_DECODE_TIMEOUT_MS=<ms>`: GPU 해제 배치 대기 제한 시간(기본 10000 ms; 넘기면 GPU를 비활성화하고 CPU로 대체한 뒤 CUDA 정리 없이 종료)
- `vyra-cli bench <경로>`: 파일 캐시에서 읽고 출력은 버려 파이프라인만 측정 (AUTO/GPU/CPU)
- `vyra_backend_bench <파일> [스레드] [MiB]`: I/O 없이 백엔드만 측정
- `VYRA_SCREENSHOT=<폴더>`: 인자 없이 실행하면 설정 창을 `settings-window.png`로 저장하고 종료, 동사를 실행하면 진행률 창을 3분의 1 지점에서 `progress.png`로 저장(창이 뜰 만큼 큰 입력 필요). 창은 화면에 잠깐 나타납니다(`PrintWindow`로 캡처해 WIC로 PNG 저장).

## UI 문자열

UI 원문은 영어이고, 한국어는 코드 안의 쌍으로 둡니다: `T(L"Close", L"닫기")`(`src/app/text.h`). 번역 파일이나 빌드 단계는 없습니다. `%1`, `%2`, ...는 `Text::arg()`가 채웁니다. 대화 상자 템플릿(`resources/windows.rc`)은 배치만 정하고, 글자는 실행할 때 고른 언어로 넣습니다.

언어는 영어가 기본이고, 설정 창에서 한국어를 고를 수 있습니다. 0.3.0의 `auto`(Windows 표시 언어를 따름) 값은 영어로 읽습니다. 확인·취소 같은 대화 상자 버튼도 직접 지정하므로(TaskDialog 사용자 버튼) 언어를 따라갑니다.

## 호환성 원칙

- C++17, Win32 API(Windows 10 이상, 공용 컨트롤 6: `resources/vyra.manifest`), CUDA 12/13 + nvCOMP 5 이상(6.1 권장)
- 코어와 CLI는 CUDA 없이도 빌드(`VYRA_WITH_CUDA=OFF`)되며 Linux 경로도 고려해 작성
- nvCOMP DLL은 지연 로드: DLL·드라이버·GPU가 없으면 CPU 백엔드로 자동 전환
