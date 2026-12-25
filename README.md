# HuffZip - Huffman Compression Tool & Archiver (C++17)

A complete, dependency-free file compressor built from scratch to show real
**Data Structures & Algorithms** in a working product: a hand-written **min-heap**,
the **Huffman tree**, **canonical codes**, **bit-level I/O**, and a robust
**archive format** with integrity checking.

```
> huffzip add demo.hz samples
Added 3 file(s): 180.3 KB -> 105.0 KB  (ratio 58.2%, saved 41.8%)

> huffzip list demo.hz
Name                     Method    Original     Packed   Ratio  CRC-32
---------------------------------------------------------------------------
samples/random.bin       stored     19.5 KB    19.6 KB  100.2%  3098DEA0
samples/repetitive.txt   huffman    77.1 KB    40.8 KB   52.8%  35027913
samples/sample_text.txt  huffman    83.6 KB    44.7 KB   53.4%  DBA9FD0D
```

## Features

| Feature | Why it is "smart" |
|---|---|
| **Custom `MinHeap<T>`** | Own binary heap (no `std::priority_queue`) drives tree building: O(k log k) |
| **Canonical Huffman codes** | Only code *lengths* are stored (~60 B table, RLE-compressed), decoder needs no tree |
| **Deterministic tie-breaking** | Same input always gives byte-identical archives |
| **Auto fallback to "stored"** | Incompressible data (random, already-zipped) never balloons |
| **Exact size prediction** | Chooses Huffman vs stored *before* writing, so no seek-back/patching |
| **Streaming, 1 MiB chunks** | Handles files larger than RAM (two passes: count -> encode) |
| **CRC-32 per file** | Corruption is detected, bad output is deleted automatically |
| **Multi-file / folder archives** | Recursive folders, nested paths preserved |
| **Atomic archive writes** | Written to `.tmp` then renamed - a crash never leaves a broken archive |
| **Zip-slip protection** | Malicious `../../x` names are rejected on read and write |
| **Decompression-bomb guard** | Impossible size claims are rejected before decoding |
| **Overwrite protection** | `--force` required; conflicts checked *before* extraction starts |
| **Selective extraction** | `huffzip x a.hz folder/sub file.txt` |
| **`analyze` command** | Shannon entropy, average code length, code table, predicted ratio |
| **Graphviz export** | `--dot tree.dot` draws the actual Huffman tree |
| **Progress bar** | Shown automatically when running in a terminal |
| **31 unit tests, 370k+ checks** | Heap, codes, corruption, truncation, edge cases, 3 MB multi-buffer files; also clean under ASan/UBSan |
| **CMake + Makefile + `build.bat` + CI** | Builds with MinGW g++, MSVC, or Linux GCC/Clang |

Edge cases handled: empty files, 1-byte files, single distinct byte, all 256 byte
values, deep (Fibonacci-shaped) trees, files crossing buffer boundaries.

## Build on Windows 11

### 1. Get a compiler (pick one)
* **g++ (easiest):** `winget install BrechtSanders.WinLibs.POSIX.UCRT` (or download from winlibs.com), then reopen the terminal.
* **Visual Studio Build Tools:** install the *Desktop development with C++* workload and use the **Developer Command Prompt**.

### 2. Build
```bat
cd HuffZip
build.bat            :: builds huffzip.exe
build.bat test       :: builds + runs all unit tests
scripts\demo.bat     :: full demo on the sample files
```
Alternatives:
```bat
:: CMake (works with Visual Studio, Ninja, MinGW)
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release

:: MinGW make
mingw32-make && mingw32-make test
```

## Usage

```bat
huffzip compress report.txt              :: -> report.txt.hz
huffzip compress myfolder -o backup.hz   :: whole folder
huffzip add all.hz a.txt b.png docs\     :: several inputs
huffzip list all.hz
huffzip test all.hz                      :: verify CRC-32 of everything
huffzip extract all.hz -o restored       :: everything
huffzip extract all.hz docs\readme.txt   :: one file
huffzip decompress report.txt.hz
huffzip analyze report.txt --table --dot tree.dot
```
Flags: `-o/--output`, `-f/--force`, `--store`, `-q/--quiet`, `--table`, `--dot`.
Exit codes: `0` ok, `1` error (corrupt file, I/O...), `2` bad usage.

## How it works

**Compress** (per file)
1. *Pass 1* - count byte frequencies and CRC-32.
2. Build the Huffman tree with the min-heap -> read off each byte's **code length**.
3. Assign **canonical codes** from lengths.
4. If `table + payload < original` use Huffman, else store raw.
5. *Pass 2* - stream the file through `BitWriter`.

**Decompress**
1. Read the length table, rebuild canonical decoding tables (`first code`, `count`, `index` per length).
2. Read bits one at a time until a code matches, emit the byte, repeat `originalSize` times.
3. Compare CRC-32.

Full byte-level layout: [`docs/FORMAT.md`](docs/FORMAT.md).

## Complexity

| Operation | Time | Space |
|---|---|---|
| Frequency count | O(n) | O(1) (256 counters) |
| Build tree (k distinct bytes, k <= 256) | O(k log k) | O(k) |
| Canonical codes | O(k log k) | O(k) |
| Encode | O(n) | O(buffer) |
| Decode | O(n * L), L = max code length (<= ~20 typical) | O(buffer) |

## Project layout

```
include/huffzip/  min_heap.hpp  bitio.hpp  huffman.hpp  archive.hpp  crc32.hpp  utils.hpp  error.hpp
src/              huffman.cpp  archive.cpp  crc32.cpp  utils.cpp  main.cpp (CLI)
tests/            test_main.cpp   (self-contained test runner)
docs/FORMAT.md    archive specification
samples/          text, repetitive and random test files
scripts/          demo.bat / demo.sh
```

## Measured results (Linux, g++ -O2, single thread)

| Input | Result |
|---|---|
| English-like text, 84 KB | 53.4% of original (entropy bound 52.7%) |
| Repetitive log, 77 KB | 52.8% |
| Random bytes, 20 KB | stored, +0.2% (header only) |
| 168 MB text | 55.7%, compress ~35 MB/s, decompress ~22 MB/s |

Huffman is a pure entropy coder, so it cannot exploit repeated *phrases* the way
ZIP/gzip (LZ77 + Huffman) do. That is expected and a good talking point.

## Ideas to extend (great for a "future work" section)
* **Faster decoding** with a 10-12-bit lookup table instead of bit-by-bit.
* **LZ77 / LZSS front-end** + Huffman = a mini DEFLATE.
* **Multithreading**: compress files in parallel; split big files into blocks.
* **Store timestamps/permissions**, empty folders, symlinks.
* **Optional encryption** using a vetted library (never hand-rolled crypto).
* **Windows GUI** (Qt / Dear ImGui) or drag-and-drop shell integration.
* Non-ASCII Windows paths (switch to `wmain` + UTF-16 paths).

## Known limitations
* Empty folders are not stored; symlinks are skipped.
* File names with non-ASCII characters rely on the active Windows code page.
* The `.hz` format is custom - not compatible with ZIP/7-Zip.

## Resume bullets
* Built **HuffZip**, a C++17 Huffman compressor/archiver with a custom binary min-heap, canonical Huffman coding and streaming bit-level I/O; achieves entropy-optimal ratios (within 1 bit/symbol) and handles multi-GB inputs in constant memory.
* Designed a versioned archive format with per-file CRC-32, atomic writes, zip-slip and decompression-bomb protection; 31 unit tests (370k+ assertions), sanitizer-clean, cross-platform CI (CMake, GitHub Actions).

## License
MIT
