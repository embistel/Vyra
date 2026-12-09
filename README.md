# Vyra

**Fast compression and extraction from the Windows Explorer menu.** Select files or folders, right-click, and Vyra writes a `.7z` or `.zip` next to them; right-click an archive to extract or test it. Compression runs on the GPU (NVIDIA nvCOMP) or on all CPU cores, whichever is faster for the machine and the data, and the output stays in **standard formats** that 7-Zip, Windows Explorer, gzip and friends open on any PC. There are no archive windows and no option dialogs: a progress window appears while a job runs.

[한국어](README.ko.md)

![Progress window](docs/images/progress.png)

## Features

- **One-click Explorer menu (no admin rights)**:
  - Files and folders → *Vyra ▸ Compress to .7z / Compress to .zip*. The archive is written next to the selection and named after it (`<name>.7z`, or `<name> (2).7z` when that exists); a multi-selection becomes one archive named after its folder.
  - `.7z`, `.zip`, `.gz`, `.tgz`, `.lz4` → *Vyra Extract ▸ Extract Here / Extract to Folder / Test Archive*.
  - Nothing to fill in: `.7z` uses Zstd (or LZ4, chosen in the settings window) at its fastest level, and `.zip` uses Deflate at zlib-ng level 2 (a fast level with dynamic Huffman codes). Vyra only asks when extracted files already exist (replace all / keep existing / cancel), and reports errors.
  - A menu installed by an older version of the same `Vyra.exe` is updated the next time it runs.
- **Smart Extract Here**: straight into the folder when the archive has one top-level item, otherwise into a folder named after the archive. *Extract to Folder* always creates `<name>\`.
- **GPU and CPU engines**: nvCOMP 6.1 on the GPU and zlib-ng / LZ4 / Zstd on all CPU cores produce the same formats (Deflate, LZ4, Zstd in batches of 64 KiB chunks); *Auto* picks the faster one for the machine and the data. Without a GPU everything runs on the CPU.
- **Standard output**
  | Created as | Opens in |
  |---|---|
  | `.zip` (Deflate / Store) | Windows Explorer, 7-Zip, any unzip tool |
  | `.7z` Deflate / Store (`vyra-cli`) | **official 7-Zip**, NanaZip, … |
  | `.7z` LZ4 / Zstd | NanaZip, 7-Zip-zstd, official 7-Zip + [codec plugins](https://github.com/mcmilk/7-Zip-zstd/releases) (`Codecs\lz4.dll`, `zstd.dll`) |
  | `.gz` (gzip, one file each, `vyra-cli`) | 7-Zip, WinRAR, gzip and every Unix tool, Python |
  | `.lz4` (LZ4 frame, one file each, `vyra-cli`) | the `lz4` tool, 7-Zip-zstd, NanaZip, python-lz4 |

  > The official 7-Zip has no built-in LZ4/Zstd. When "any PC with 7-Zip" must open the archive, use **Compress to .zip**, or `vyra-cli` with `-m deflate` (7z) or `gz` (the settings window notes this too). The codec plugins add LZ4/Zstd inside `.7z` only; standalone `.lz4` files need 7-Zip-zstd, NanaZip or the `lz4` tool.
- **Extract / test**: Vyra archives plus ordinary 7-Zip archives (LZMA, LZMA2, BCJ, compressed headers), zip files (Deflate, Zstd), any gzip file (several members, `.tgz` → `.tar`) and any LZ4 frame file (linked blocks, block / content checksums). LZ4/Zstd blocks are decoded in parallel on the GPU or CPU. Every CRC and checksum is verified; `.lz4` files written by Vyra carry no checksum (like `lz4 --no-frame-crc`), so testing them checks that they decode to the recorded size.
- **No archive browser**: Vyra does not open, browse or edit archives. To look inside one or take out a single file, use Explorer, 7-Zip or NanaZip.
- Progress window with speed / ETA / ratio / engine, English and Korean UI, command-line tool `vyra-cli` (which also writes per-file `.gz` / `.lz4`).

## How it works

```text
file reads (copy / mapped, prioritised) ─▶ batches ─▶ CPU: CRC32 + compression per chunk (all cores)
                                                   └▶ GPU: upload → nvCOMP → CRC32, framing, packing on the GPU ─▶ ordered direct-I/O writer
```

- **Engine choice**: *Auto* compresses a 1 MiB sample of the input on one CPU thread and estimates what all cores would do. On a many-core CPU the fast codecs (LZ4, Zstd, Deflate level 1) run faster on the CPU than through PCIe; otherwise the GPU path is used, with CUDA start-up (~0.5 s) overlapped by CPU compression ("hybrid"; with four cores or fewer only during start-up). Jobs under 256 MiB always use the CPU. Extraction uses the GPU when a 7z's big LZ4/Zstd blocks hold 4 GiB or more once decoded, the CPU otherwise.
- **GPU path**: up to four batches in flight on three CUDA streams (upload, compute, download); CRC32, Deflate joining, LZ4 framing and packing run on the GPU, the result is written straight into page-locked host memory.
- **I/O**: archives are written with unbuffered I/O (four writes in flight); big input files are partly memory-mapped, partly copied from the file cache, which together read faster than either alone.

- **Deflate (zip / 7z)**: nvCOMP emits a complete stream per 64 KiB chunk, ending in a `BFINAL` block. Vyra finds the end bit of each chunk's final block, clears `BFINAL` and byte-aligns with an empty stored block (a sync-flush marker, `00 00 FF FF`). The result is **one ordinary Deflate stream** that every inflater accepts (the pigz technique).
- **LZ4 (7z)**: the raw LZ4 blocks from nvCOMP are wrapped into a standard **LZ4 frame** (independent 64 KiB blocks); incompressible blocks are stored uncompressed.
- **Zstd (7z)**: a sequence of complete Zstd frames, one per chunk (multi-frame streams are part of the Zstd format).
- 7z method ids are the ones registered by 7-Zip-zstd (LZ4 `04F71104`, Zstd `04F71101`).
- Large inputs are split into solid blocks (default 4 GiB); zip switches to ZIP64 automatically.
- **gz / lz4 files** hold one file each and are written next to it, like `gzip -k`; existing outputs and files that are already `.gz`/`.tgz`/`.lz4` are skipped with a warning. A `.gz` is a single gzip member: header with the name (ASCII names) and time plus an extra field `Vy` holding the 64-bit size, the joined Deflate stream, CRC32 and size. A `.lz4` is one LZ4 frame with independent blocks and the content size.

## Performance (measured; compression with v0.2)

Test PC: 2× Xeon E5-2698 v3 (32 cores, 2014) with only 3 memory channels populated, RTX 3090 on PCIe 3.0 x16, WD SN770 NVMe SSD, Windows 10.
Method: every tool compresses the same input from the file cache and writes a real archive to the NVMe SSD; the time is the whole command (process start to exit), median of 5 interleaved rounds (`7z.exe` and `vyra-cli.exe` alternate, so both see the same background load).

**One 4.0 GiB file** (Qt `.lib` files concatenated)

| Tool / setting | Time | Speed | Archive size | vs 7-Zip fastest |
|---|---|---|---|---|
| 7-Zip 26.02 `7z -mx1` (its fastest preset, 32 threads) | 6.81 s | 0.58 GiB/s | 12.2% | 1× |
| **Vyra `.7z` LZ4 (`vyra-cli` default)** | **1.31 s** | **3.01 GiB/s** | 27.6% | **5.2×** |
| Vyra `.7z` Zstd (Explorer menu default) | 1.35 s | 2.92 GiB/s | 18.2% | 5.0× |
| Vyra `.zip` (Deflate) | 1.48 s | 2.68 GiB/s | 24.4% | 4.6× |
| Vyra `.7z` LZ4 forced on the GPU (`--gpu`) | 1.76 s | 2.24 GiB/s | 28.9% | 3.9× |

7-Zip's other presets on the same file (single runs): `7z` default (LZMA2 -mx5) 97.6 s, `zip -mx1` 80.0 s (one file is compressed by one thread), `zip` default 550 s. Against those, Vyra is 50–70× faster.

**A folder of 4,043 files, 2.0 GiB** (Qt `lib` directory, warm cache): 7-Zip `7z -mx1` 7.03 s; Vyra `.7z` LZ4 1.25 s (**5.6×**), Zstd 1.12 s (6.3×), `.zip` 1.48 s (4.8×).

The `.zip` figures above use zlib-ng level 1. Since 0.3.0 `.zip` uses level 2, which adds dynamic Huffman codes: smaller archives, somewhat slower (`vyra-cli bench`, median of 5 interleaved rounds):

| `.zip` (Deflate) | zlib-ng 1 (before) | zlib-ng 2 (now) |
|---|---|---|
| Qt `lib` folder, 32 cores | 2.17 GiB/s, 24.5% | 1.89 GiB/s, 20.2% |
| Qt `lib` folder, 8 cores | 1.11 GiB/s, 24.5% | 0.83 GiB/s, 20.2% |
| 20 uncompressed 8-bit images (1.64 GB), 32 cores | 1.7 GiB/s, 76.7% | 1.25 GiB/s, 60.8% |

- **Which engine does the work?** On this 32-core machine *Auto* picks the CPU path for these codecs: in a fresh process the GPU path first pays ~0.45 s CUDA start-up, and every byte crosses PCIe 3.0 twice. The GPU engine alone sustains 2.4–2.9 GiB/s here (warm, output discarded); it is the faster choice on CPUs with fewer cores, where Auto selects it (with the CPU compressing during CUDA start-up).
- The speed comes as much from the I/O path as from the codecs: unbuffered archive writes (2.6 GB/s vs 0.85 GB/s through the cache), input read partly memory-mapped and partly copied with high-priority reader threads, CRC32 computed in the same pass as compression, and no teardown at exit.
- Archives are bigger than 7-Zip's LZMA2 (27.6% / 18.2% vs 12.2%): Vyra trades ratio for speed. Zstd, the Explorer menu's default, is about a third smaller than LZ4 at the same speed.
- Measured with background load from other programs on the same PC; individual rounds varied between 4.7× and 5.6× for LZ4.

**gz and lz4, one 4.45 GiB file** (the file above plus 512 MiB of it, so the gzip size field wraps; two runs each, 7-Zip once):

| Tool / setting | Time | Speed | Size |
|---|---|---|---|
| 7-Zip 26.02 `7z a -tgzip -mx1` (gzip is single-threaded in 7-Zip) | 99.95 s | 0.045 GiB/s | 17.8% |
| **Vyra `.gz`** (Auto → CPU) | **2.04–2.32 s** | **1.9–2.2 GiB/s** | 24.8% |
| Vyra `.gz` forced on the GPU | 3.53–4.31 s | 1.0–1.3 GiB/s | 25.1–25.2% |
| **Vyra `.lz4`** (Auto → CPU) | **1.69–1.75 s** | **2.5–2.6 GiB/s** | 28.1% |

Vyra's gzip is **43–49×** faster than 7-Zip's; 7-Zip's slower Deflate search packs tighter. Reading them back: `.gz` decodes serially at ~550 MiB/s (gzip has no block index); `.lz4` decodes in parallel at ~2.5 GiB/s and extracts at ~1.4 GiB/s.

**Extracting the folder of 4,043 files, 2.0 GiB** (v0.3; archive in the file cache, output to the NVMe SSD, Defender real-time protection on; median of 3 runs in each of two rounds, tools alternating; another program kept about 14 cores busy during these rounds, so the absolute times are higher than on an idle PC):

| Tool / archive | Round 1 | Round 2 |
|---|---|---|
| 7-Zip 26.02 `x` `.zip` / `.7z` Deflate | 25.7 s / 24.5 s | — |
| Vyra v0.2 `.7z` Zstd | 21.2 s | 29.4 s |
| **Vyra 0.3 `.7z` Zstd** | **3.8 s** | **4.2 s** |
| Vyra 0.3 `.7z` LZ4 | 3.4 s | 4.8 s |
| Vyra 0.3 `.zip` | 5.8 s | 6.1 s |

- Decoding is not what takes the time: decoding and checking this archive without writing takes about 1.3 s. On this PC creating a file costs ~2–3 ms whatever its size (real-time scanning), and 7-Zip creates them one after another. Vyra 0.3 sets each file's time through the handle it wrote with (no reopen), creates the folders up front (one tree level at a time, in parallel) and hands small files to 8 writer threads while the decoder runs on.
- Output to a hard disk: 21.0 s → 14.6 s (the disk's write speed is the limit). Through the Explorer verb add ~0.6 s, the wait that gathers a multi-selection into one job.

## Install

- **Installer, `Vyra-<version>-x64.msi`**:
  - Double-click installs Vyra for the current user without administrator rights, into `%LOCALAPPDATA%\Programs\Vyra`.
  - It adds the Start menu entry and the Explorer menus, and you remove it from *Settings ▸ Apps*.
  - To install for all users, run `msiexec /i Vyra-<version>-x64.msi ALLUSERS=1` from an administrator prompt. That installs into Program Files with menus for every user.
  - The installer's menu is in English. A portable copy's menu follows the language chosen in the settings window (English by default).
  - The MSI is not code-signed yet, so Windows SmartScreen warns before it runs.
- **Portable, `Vyra-<version>-win64.zip`**: unzip it anywhere, run `Vyra.exe` and press **Add to the Explorer menu** (or run `Vyra.exe --install-shell`). The same window refreshes or removes the menu, for example after moving Vyra to another folder.
- On Windows 11 the menus are under "Show more options".

## Usage

### Explorer
Right-click files or folders for *Vyra ▸ Compress to .7z / .zip*, or archives for *Vyra Extract*. Short jobs finish without a progress window.

### Settings window
Running `Vyra.exe` without arguments opens a small settings window: the Explorer menu state (add, refresh or remove it for a portable copy; a menu from the installer belongs to Windows Installer and is only shown), the `.7z` method (Zstd or LZ4), the engine (Automatic / GPU / CPU) and the language. The method and the engine apply to the next job; the language from the next start.

![Settings window](docs/images/settings-window.png)

Files or folders dropped on `Vyra.exe` (or a shortcut to it) are compressed to `.7z`; dropped archives are extracted next to themselves. Scripts can call the menu verbs directly: `Vyra.exe --add-7z | --add-zip | --extract-here | --extract-folder | --test | --add-gz | --add-lz4 <paths>`, `--install-shell`, `--uninstall-shell`.

### CLI
```powershell
vyra-cli a backup.7z D:\Photos D:\Docs          # 7z + LZ4 (the CLI default)
vyra-cli a backup.7z D:\Data -m zstd             # 7z + Zstd
vyra-cli a share.zip D:\Data                     # zip + Deflate (opens everywhere)
vyra-cli a backup.7z D:\Data -m deflate          # 7z the official 7-Zip opens
vyra-cli gz D:\Logs                              # every file -> file.gz next to it (gzip -k -r)
vyra-cli lz4 D:\Dumps\big.bin                    # -> big.bin.lz4
vyra-cli a data.tar.gz data.tar                  # one file to a chosen .gz / .tgz / .lz4 path
vyra-cli x backup.7z -o D:\Restore               # extract (list paths for a subset)
vyra-cli t backup.7z                             # test integrity
vyra-cli l backup.7z                             # list
vyra-cli info                                    # GPU status
vyra-cli bench D:\Data                           # throughput without disk writes
```
Options: `-m lz4|zstd|deflate|store`, `-l 0-5`, `--gpu`/`--cpu`, `--chunk 64k`, `--batch 64m`, `--solid 4g|off`, `-t <threads>`, `--keep` (keep existing files).

## Build

Requirements: Visual Studio 2022 (C++), CUDA Toolkit 12.x/13.x, Python 3 (installs nvCOMP, runs tests), CMake 3.24+. GPU: NVIDIA Turing (7.5) or newer. The app needs no UI framework: its windows use only what Windows provides (Win32 and Common Controls).

```powershell
.\scripts\build.ps1 -InstallDependencies -Test   # installs nvCOMP 6.1 into .deps, builds, tests
.\scripts\build.ps1 -Test                        # later builds
.\scripts\build.ps1 -NoCuda -Test                # CPU-only build, no CUDA needed
.\scripts\package.ps1                            # out\Vyra-<version>-win64.zip (nvCOMP, VC runtime)
.\scripts\build-msi.ps1                          # out\Vyra-<version>-x64.msi (WiX 5.0.2, fetched and SHA-512-checked)
```

zlib-ng, LZ4, Zstandard and the LZMA SDK are fetched by CMake and linked statically. `nvcomp64_6.dll` is delay-loaded: without it (or without an NVIDIA driver) Vyra runs in CPU mode.

Tests: `vyra_tests` (format × method × CPU / GPU / mixed CPU+GPU × batch-size round trips, gz / lz4 per-file outputs with their skip rules and concatenated gzip, device-side framing with every fast Deflate end-bit result cross-checked, Deflate joining, path safety, cancellation) and `interop_test.py` (Python zipfile / gzip / tarfile, a strict stdlib LZ4 frame decoder and the official 7-Zip, both directions). See [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

## Roadmap

- **Per-machine Auto calibration** and a faster GPU path: see [docs/REDESIGN-0.3.md](docs/REDESIGN-0.3.md) and [docs/PERFORMANCE-RESEARCH.md](docs/PERFORMANCE-RESEARCH.md) (Korean)
- GPU engine: keep the CUDA context and buffers alive between jobs (start-up is the GPU's main handicap in one-shot runs); bigger batches without the page-locking cost
- **Intel / AMD integrated GPU acceleration**: a Vulkan compute or oneAPI/OpenCL backend behind the `Backend` interface
- Code signing for the MSI and executables; Windows 11 top-level menu (IExplorerCommand, needs a signed package)
- GPU-parallel extraction of Vyra Deflate archives and `.gz` files (chunk index), AES-256 encryption, split volumes
- Optional LZ4 content checksum for `.lz4` (needs a sequential xxHash pass)

## License

Vyra is MIT licensed. Bundled third-party components (notably the NVIDIA nvCOMP binary, under NVIDIA's license) are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
