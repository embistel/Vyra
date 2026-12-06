# 성능 연구: GPU는 언제 빠른가, 어디가 실제 병목인가 (2026-12-03)

v0.2 바이너리(nvCOMP 5.3)로 이 개발 PC에서 측정했다. 결론부터:

1. **이 PC에서 표준 형식 압축은 GPU가 CPU를 이길 수 없다.** 입력 읽기 상한(약 3.2 GiB/s)에 CPU 경로가 이미 붙어 있고(2.2–2.6 GiB/s), GPU 경로는 자체 상한이 약 2 GiB/s다.
2. **코어가 적으면 GPU가 이긴다. 하지만 Auto는 GPU를 고르지 않는다.** 이 Xeon의 8코어·4코어만 쓰게 하면 Zstd/Deflate에서 GPU가 1.5–2.6배 빠른데도 Auto는 CPU를 고른다. 판단식이 GPU를 실제로 재지 않기 때문이다.
3. **압축 해제의 병목은 디코딩이 아니라 파일 생성·쓰기다.** 파일 4,043개를 풀 때 7-Zip 20.7초, Vyra 7z 24.2초(디코드 자체는 1.4초)이고, Vyra zip은 항목별 병렬이라 5.9초다. robocopy로 같은 트리를 복사하면 1스레드 9.4초, 32스레드 1.8초다. 파일별 비용을 줄이고 병렬로 쓰면 7-Zip보다 크게 빨라질 여지가 있다(목표치는 추정). GPU와는 무관하다.

## 측정 환경

- 2× Xeon E5-2698 v3 (32코어, HT 꺼짐, 2.3 GHz, 메모리 채널 3개만 장착), RTX 3090 (PCIe 3.0 x16, WDDM), Windows 10, Defender 실시간 보호 켜짐
- 디스크: C: NVMe SN770, D: SATA SSD(MX500), E: 12 TB HDD(저장소가 지금 여기 있음)
- 데이터: `D:\Qt\6.11.1\msvc2022_64\lib` (파일 4,043개, 2.0 GiB). 압축 측정은 `vyra-cli bench`(파일 캐시에서 읽고 출력은 버림, 3회 중앙값)
- 코어 제한은 프로세스 affinity + `-t`로 흉내냈다. 2.3 GHz Haswell 코어라 최신 8코어 PC보다 코어당 성능이 낮고, 메모리 대역폭은 32코어 시스템 그대로다. "8코어 PC에서 GPU가 이긴다"로 일반화하면 안 된다.

## 1. 압축 (32코어, GiB/s, 괄호는 압축률)

| | LZ4 | Zstd | Deflate (zip) |
|---|---|---|---|
| CPU (= Auto) | 2.52 (27.6%) | 2.57 (18.3%) | 2.17 (24.5%) |
| GPU + CPU 하이브리드 | 1.65 (30.4%) | 2.13 (17.9%) | 2.05 (25.5%) |
| GPU 단독 | 2.07 (31.1%) | 1.76 (17.8%) | 1.87 (25.7%) |
| 백엔드만, 메모리 내: CPU 32스레드 | 11.1 | 8.2 | 7.1 |
| 백엔드만, 메모리 내: GPU 동시 4호출(PCIe 포함) | 5.1 | 3.5 | 4.4 |

- 코덱만 보면 CPU가 GPU의 2–3배다. 그런데 전체 파이프라인은 둘 다 2–2.5 GiB/s로, **코덱이 아니라 I/O가 상한**이다.
- `VYRA_PROFILE=1` 기준 CPU LZ4: 스캔 0.10초 + 파이프라인 0.70초이고, 그중 읽기가 0.62초다(약 3.2 GiB/s). 코덱이 무한히 빨라도 이 데이터·이 PC에서는 약 2.9 GiB/s가 끝이다.
- GPU 단독 파이프라인은 0.86초다. 어느 한 단계가 꽉 찬 것은 아니어서(리더는 빈 버퍼를 0.15초, 코덱 워커는 입력을 합계 1.58초 기다림) 상한 약 2 GiB/s의 원인은 아직 확정하지 못했다. 단서: 입력 버퍼가 6개(CPU는 8개)이고, 파일 매핑 읽기를 못 쓴다(등록된 pinned 버퍼로만 읽음).
- GPU LZ4는 압축률도 나쁘다(31% vs 27.6%).

### Deflate 레벨별 (CPU zlib-ng 레벨 {1,1,2,4,6,9}, GPU nvCOMP algorithm {1,1,2,2,4,5})

| Vyra 레벨 | CPU | GPU |
|---|---|---|
| 0 | 2.21 (24.5%) | 1.88 (25.7%) |
| 2 | 2.16 (20.2%) | 1.36 (19.8%) |
| 3 | 1.67 (18.2%) | 1.39 (19.8%) |
| 4 | 1.41 (17.5%) | **0.07** (19.2%) |
| 5 | 0.65 (17.3%) | **0.13** (17.2%) |

- "GPU로 같은 속도에 더 높은 압축률"이라는 가설은 이 PC에서 **기각**이다. 모든 레벨에서 CPU가 속도와 압축률 둘 다 같거나 낫다.
- algorithm 4/5의 극단적 저속은 nvCOMP 6.1.0의 버그 수정("algorithms 4 and 5 ... synchronizing the stream")과 관련 있을 수 있다. 6.1로 올려 다시 재볼 가치가 있다(미검증).
- nvCOMP의 Zstd·LZ4 압축에는 레벨 옵션 자체가 없다(Zstd ≈ zstd -1 압축률). 표준 형식에서 GPU의 압축률 손잡이는 Deflate algorithm뿐이다.

## 2. 코어가 적을 때 (affinity로 제한, GiB/s)

| | LZ4 | Zstd | Deflate |
|---|---|---|---|
| 8코어 CPU | 1.78 | 1.29 | 1.10 |
| 8코어 GPU 단독 | 1.96 | 1.83 | 1.98 |
| 8코어 GPU+CPU | 1.92 | 1.93 | 1.98 |
| 4코어 CPU | 1.16 | 0.84 | 0.69 |
| 4코어 GPU 단독 | 1.92 | 1.54 | 1.78 |
| 4코어 GPU+CPU | 1.72 | 1.76 | 1.64 |

- 8코어: Zstd 1.5배, Deflate 1.8배 GPU 우세. 4코어: 1.65–2.6배 GPU 우세.
- 그런데 Auto(`archive.cpp`의 `gpuLikelyFaster`)는 "CPU 1스레드 코덱 속도 × 스레드 수 × 0.7"(코덱만)을 "GPU 경로 고정값 2.0 GiB/s"(파이프라인 전체)와 비교한다. 서로 다른 것을 비교한다.
  - 실측: 8코어로 제한한 Zstd에서 Auto는 CPU를 3.35–4.39 GiB/s로 추정해 CPU를 골랐다. 실제 CPU는 1.25 GiB/s, GPU+CPU는 1.76 GiB/s였다(`VYRA_PROFILE=1`의 `[auto]` 줄).
  - 식으로 계산하면 이 PC의 코어 속도에서 LZ4는 1스레드, Zstd/Deflate는 3스레드 이하일 때만 GPU를 고른다. 즉 사실상 항상 CPU다.
- 4코어에서는 하이브리드가 GPU 단독보다 느리다. CPU 코덱 워커가 리더·라이터의 코어를 뺏는다.

## 3. 압축 해제

### 디코드 + CRC 검사 (`vyra-cli t`, 셸에서 실행하듯 프로세스 시작 포함, 파일 쓰기 없음, GiB/s)

| | LZ4 7z | Zstd 7z | Deflate 7z |
|---|---|---|---|
| 32코어 CPU / GPU | 1.40 / 0.80 | 1.57 / 0.68 | 0.66 / 0.67 |
| 8코어 CPU / GPU | 1.68 / 0.96 | 1.61 / 1.02 | 0.58 / 0.60 |
| 4코어 CPU / GPU | 1.75 / 0.98 | 1.31 / 0.99 | 0.65 / 0.64 |

- 코어 수와 무관하게 약 1.5 GiB/s에서 멈춘다. 큰 7z 폴더 하나를 읽기 → 배치 디코드(병렬) → `consume`(파일별 CRC·쓰기, 직렬)로 겹치지 않고 차례로 처리하기 때문이다(`decodeFolder`).
- Deflate는 청크 경계 정보가 없어 inflate 하나가 직렬로 돈다(약 0.65 GiB/s).
- 고체(solid) 크기는 압축률에 영향이 없다: 4 GiB / 64 MiB / 끔 = 562.2 / 562.3 / 564.5 MiB. 청크가 64 KiB 독립이라서다. 그런데 지금 코드는 작은 폴더가 오히려 느리다(1.44 / 1.20 / 0.63 GiB/s). 폴더마다 드는 준비 비용 탓으로 보인다.

### 실제 풀기 (C: NVMe로, 파일 4,043개, 3회 중앙값)

| | 시간 |
|---|---|
| 7-Zip 26.02 `x` q.zip | 20.65초 |
| 7-Zip `x` q-defl.7z | 21.92초 |
| Vyra `x` 7z LZ4 | 24.16초 |
| Vyra `x` zip | 5.88초 (항목별 병렬) |
| robocopy `/MT:1` (같은 트리 복사) | 9.40초 |
| robocopy `/MT:32` | **1.81초** |

- 파일을 하나씩 만들면 이 PC에서는 파일당 약 2.3 ms가 든다(robocopy `/MT:1` 9.4초, Defender 실시간 검사로 추정하지만 원인은 미검증). 7-Zip은 파일을 하나씩 써서 20초대다.
- Vyra 7z(24.2초)는 같은 직렬 복사(9.4초)보다도 약 15초 느리다. 디코드는 1.4초뿐이므로 나머지는 Vyra 자신의 파일별 비용이다. 유력한 용의자: `FileSink::finish()`가 파일을 닫은 뒤 `applyFileMetadata()`가 수정 시각을 넣으려고 **다시 열고 닫는다**. 파일마다 열기·닫기가 두 번이라 검사도 두 번 걸릴 수 있다. 파일마다 `create_directories`·`exists` 확인도 한다. (미검증)
- 개선은 두 단계다. (1) 쓰던 핸들로 시각을 넣고 닫기, 디렉터리 확인 캐시 → 직렬 복사 수준(약 10초)까지. (2) 파일 생성·쓰기·닫기를 여러 스레드로 → robocopy `/MT:32`(1.8초)에 가깝게. 목표 2–3초는 robocopy에서 **추정한 값**이며 아직 잰 것이 아니다. CPU 작업이고 GPU와 무관하다.
- Vyra zip 풀기(5.9초)는 항목별 병렬이라 이미 7-Zip의 3.5배다. 같은 재열기 비용이 있으므로 여기도 줄일 여지가 있다.

## 4. 외부 조사 요약

- 공개된 자료 중 **호스트 메모리 입출력 + 표준 형식**에서 GPU가 다코어 CPU를 끝까지(end to end) 이긴 사례는 찾지 못했다. RTX 4090 + i9-12900K + nvCOMP 5.3에서도 CPU `zstd -T0 -1`이 더 빨랐다(Silesia 0.234초 vs GPU 0.418초) — https://github.com/mite51/nvCOMP_Project/blob/main/bench/SESSION_SUMMARY.md
- GPU가 이기는 경우는 데이터가 이미 GPU에 있거나(분산 학습 통신), 출력이 VRAM에 남거나(DirectStorage), 전용 하드웨어가 있을 때다 — https://developer.nvidia.com/blog/optimizing-data-transfer-using-lossless-compression-with-nvcomp
- nvCOMP 하드웨어 압축 해제 엔진은 B200/B300/GB200/GB300 전용이다(Deflate·LZ4·Snappy). RTX 계열에는 없다 — https://docs.nvidia.com/cuda/nvcomp/decompression_engine_faq.html
- DirectStorage는 목적지가 시스템 메모리면 CPU가 압축을 푼다 — https://devblogs.microsoft.com/directx/directstorage-1-1-now-available/
- 최신 nvCOMP는 6.1.0이다(PyPI `nvidia-libnvcomp-cu13` 6.1.0.15). 6.0의 깨지는 변경은 작다: `...GetTempSizeAsync` → `...GetTempSize`(스트림 인자 추가), 압축 해제의 청크별 실제 크기·상태 배열 필수 — https://docs.nvidia.com/cuda/nvcomp/release_notes.html
- gzip 병렬 해제: rapidgzip은 인덱스가 있으면 24스레드에서 5.75 GB/s(gzip의 19배), 없으면 2.04 GB/s다. BGZF처럼 64 KiB 블록마다 gzip 멤버를 나누면 표준 gzip을 유지하면서 병렬 해제가 가능하다 — https://github.com/mxmlnkn/rapidgzip , https://www.htslib.org/doc/bgzip.html

## 5. 우선순위 ("최속"에 미치는 영향 순)

1. **압축 해제: 파일별 비용 제거 + 파일 쓰기 병렬화.** 먼저 재열기(`applyFileMetadata`)와 파일마다 하는 디렉터리 확인을 없앤다. 그다음 7z 큰 폴더의 직렬 스트림 디코드와 파일 쓰기를 분리한다. 디코드된 파일 내용을 쓰기 스레드 풀(생성·쓰기·CRC·시각·닫기)로 넘기고, 읽기·디코드·소비를 겹친다. 목표(추정): 이 데이터에서 24초 → 2–3초.
2. **Auto를 실측 보정으로 바꾼다.** 기계마다 한 번 CPU와 GPU 경로를 짧게 재서 코덱별 결과를 설정에 저장하고, 그것으로 고른다. 셸 동사는 매번 새 프로세스라 CUDA 시작 약 0.6초를 내므로 작업 크기 하한은 유지한다. Deflate 레벨 3 이상은 CPU 고정을 유지한다.
3. **GPU 파이프라인 상한(약 2 GiB/s) 올리기.** 입력 버퍼 수·배치 크기, 리더 대기 원인을 프로파일로 잡는다. 코어가 적은 PC에서만 의미가 있다.
4. **nvCOMP 6.1로 올리고 Deflate algorithm 4/5를 다시 잰다.** API 변경은 작다.
5. **Deflate 청크 인덱스.** Vyra의 sync-flush 청크 경계를 zip extra / gz 멤버 분할(BGZF식)로 남겨 inflate를 병렬화한다. CPU와 GPU 모두 이득이며, GPU 기능이 아니라 형식 기능이다.
6. **고체 블록 기본값 재검토.** 압축률 이득이 없으므로 해제 병렬성 기준으로 정한다. 1번 이후 다시 잰다.

하지 않을 것: GPU 압축 해제를 기본값으로 쓰기, 하드웨어 압축 해제 엔진(소비자 GPU에 없음), GDeflate 등 비표준 형식을 기본값으로 쓰기.

## 재현

```powershell
$env:VYRA_PROFILE=1; .\build\vyra-cli.exe bench -m lz4 --cpu D:\Qt\6.11.1\msvc2022_64\lib
$env:VYRA_HYBRID=0; .\build\vyra-cli.exe bench -m deflate -l 4 --gpu D:\Qt\6.11.1\msvc2022_64\lib
.\build\vyra_backend_bench.exe D:\Qt\6.11.1\msvc2022_64\lib\Qt6QmlLSd.lib 4
```

코어 제한: `Start-Process` 후 `$p.ProcessorAffinity = 0xFF`와 `-t 8`을 함께 쓴다. `-t`를 안 주면 스레드 풀이 32개로 잡혀 결과가 왜곡된다.
