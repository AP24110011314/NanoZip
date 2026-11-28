# NanoZip: Implementation Plan

Build order is **core first, interfaces second, extras last**. Each phase ends with a demo and a test gate; do not start the next phase until the gate passes.

Estimated effort assumes one student working part-time: **about 6–8 weeks**, shrinkable by skipping P2/P3 items.

## Phase overview

| Phase | Name | Output | Est. |
|---|---|---|---|
| 0 | Setup | Repo, CMake, test harness, CI skeleton | 1–2 days |
| 1 | Core Huffman engine | Compress/decompress any bytes in memory + files | 1 week |
| 2 | Container, stats, errors, CLI | Robust `.nzip`, menu, all brief features | 1 week |
| 3 | Scalability | Blocks, streaming, threads, length limit | 4–5 days |
| 4 | Web server + website MVP | Upload → progress → download on port 8080 | 1 week |
| 5 | Visualization and analytics | Huffman Lab, history, benchmark, learn page | 1 week |
| 6 | Archives | Multi-file, folders, RLE, metadata | 4–5 days |
| 7 | Advanced | Encryption, LZ77+Huffman, auto mode | 1 week |
| 8 | Polish and delivery | Docs, CI, packaging, final demo | 3–4 days |

---

## Phase 0: Setup

**Tasks**
1. Create the repo layout from `ARCHITECTURE.md` §2.
2. Install toolchain (`SETUP_MACOS.md`): Xcode CLT, CMake, optionally libsodium.
3. Write top-level `CMakeLists.txt`: targets `nanozip_core` (static lib), `nanozip` (CLI + server), `nanozip_tests`.
4. Vendor `httplib.h` and `json.hpp` into `third_party/`.
5. Add Catch2 via CMake `FetchContent` (or vendored).
6. Compiler flags: C++17, `-Wall -Wextra -Wpedantic`, sanitizer preset `asan`.
7. Create `scripts/build.sh`, `scripts/run.sh`, `scripts/check_port.sh`.
8. Add `.gitignore`, `.clang-format`, `LICENSE`.

**Gate:** `cmake --preset default && cmake --build build` succeeds; empty test passes.

---

## Phase 1: Core Huffman engine

**Tasks**
1. `Analyzer`: count `uint64_t[256]` from a buffer and from a stream; compute entropy.
2. `HuffmanBuilder`: min-heap with deterministic tie-break; produce node tree + code lengths; record merge steps (used later by the visualizer).
3. Special cases: 0 symbols, 1 symbol, 2 symbols.
4. `CanonicalCoder`: lengths → codes; encode table; decode table (lookup by next `maxLen` bits).
5. `BitWriter`/`BitReader`: MSB-first, flush with padding, track bit count.
6. In-memory `encode(bytes) → (lengths, bitcount, packed)` and `decode(...)`.
7. Reference tree-walk decoder in tests only, for cross-checking.
8. Minimal file wrapper using binary `ifstream/ofstream` (temporary format; replaced in phase 2).

**Tests**
- The brief's example `AAAAABBBBCCCDDE`: lengths A2 B2 C2 D3 E3, 33 bits.
- Round trip for: empty, 1 byte, `aaaa…`, two symbols, all 256 byte values, random 1 MB, a text file.
- Property test: for 1000 random buffers, `decode(encode(x)) == x`.
- Kraft sum equals 1 for every generated table.

**Gate:** all round trips pass; code lengths identical across runs.

---

## Phase 2: Container, stats, errors, CLI

**Tasks**
1. `Container` writer/reader implementing `FILE_FORMAT.md` (header, metadata, blocks, footer, CRC-32).
2. Stored-mode and single-symbol block types; automatic fallback when packed ≥ raw.
3. Sparse/dense table selection.
4. Validation pipeline per `FILE_FORMAT.md` §8; every failure maps to an error code (`ARCHITECTURE.md` §9).
5. `Stats`: original, compressed (real file size including metadata), saved, percent, ratio, bits/byte, entropy, efficiency, duration, MB/s.
6. CLI commands: `compress`, `decompress`, `stats`, `codes`, `tree` (ASCII), `verify`. Exit codes map to error codes.
7. Interactive menu when run with no arguments:

```
==================================
          NANOZIP
==================================
1. Compress File
2. Decompress File
3. View Compression Statistics
4. Generate Huffman Codes
5. Verify File
6. Visualize Huffman Tree
7. Start Web Interface
8. Exit
```

8. Size guards (`SIZE_LIMIT`) before allocating from header values.
9. Statistics stored inside the `.nzip` header area/metadata so option 3 works on any compressed file.

**Tests**
- Error matrix from the brief: missing file, empty file, invalid file (random bytes), corrupted data (flip a byte), truncated file, unwritable output path, unsupported/future version.
- Fuzz the reader with mutated `.nzip` files: must never crash or hang (run under ASan/UBSan).
- Output of `stats` matches hand calculations for the brief's 1000 → 600 example.

**Gate:** all Feature-A items marked P0 in `FEATURES.md` work from the CLI.

---

## Phase 3: Scalability and performance

**Tasks**
1. Block splitting (default 1 MiB), per-block tables.
2. Streaming IO: read block, process, write block; memory stays near `threads × blockSize`.
3. Thread pool: compress/decompress blocks in parallel, write in order.
4. Length-limited Huffman (max 15) via package-merge.
5. stdin/stdout support (`-` as path).
6. Progress callback API in the facade (`std::function<void(double, Stage)>`) with cancellation token.
7. Micro-benchmarks and profiling (Instruments on macOS); optimize decode table.

**Gate:** 500 MB file compresses without exceeding ~2× block memory; adding threads speeds up by ≥ 2× on 4+ cores; output is byte-identical regardless of thread count.

---

## Phase 4: Web server and website MVP

**Tasks**
1. `nanozip serve` using cpp-httplib; bind `127.0.0.1`; default port **8080**.
2. Port rules: reject 5000/7000 (`PORT_RESERVED`); if busy, probe upward and print the real URL.
3. Config via flags/env (`ARCHITECTURE.md` §8). Structured logger.
4. `JobManager` with thread pool, states, progress, cancellation, TTL cleanup, startup sweep of temp dir.
5. Endpoints: `/health`, `/config`, `/estimate`, `/compress`, `/decompress`, `/verify`, `/jobs/*`, SSE events (`API.md`).
6. Upload limits (413), rate limit, concurrent job cap.
7. Frontend: base CSS tokens, header/nav, drop zone, options, progress card, result card, text mode, error display, download.
8. Static file serving with correct MIME types and security headers (CSP, `X-Content-Type-Options`).

**Tests**
- API integration tests (start server on an ephemeral port in tests).
- Manual: upload 1 KB, 50 MB, empty, wrong-type files; cancel mid-way; compare web vs CLI output byte-for-byte.

**Gate:** open `http://localhost:8080`, compress and download a file, decompress it via CLI, results identical.

---

## Phase 5: Visualization and analytics

**Tasks**
1. `/analyze` endpoint with frequencies, codes, tree, merge steps.
2. Huffman Lab page: histogram, code table with CSV/JSON export, SVG tree, animated step builder, playground, metrics.
3. ASCII tree printer in the CLI (`nanozip tree`).
4. History store + page (`HistoryStore`, `/history*`).
5. Benchmark runner + page (compare with gzip/zip/bzip2/xz when installed; built-in corpus).
6. SHA-256 display, file comparison (original vs restored), hex viewer, "why didn't this compress" explainer.
7. Learn page, dark mode, accessibility pass, responsive layout.

**Gate:** tree on screen matches the code table for the brief's example; benchmark page runs without crashing when a tool is missing.

---

## Phase 6: Archives

**Tasks**
1. `.nzar` writer/reader with trailing index (`FILE_FORMAT.md` §6).
2. Directory recursion, relative path normalization, empty directories, file mtime.
3. Safe extraction (no absolute paths, no `..`, no symlink escape, collision policy: skip/overwrite/rename).
4. CLI: `compress <dir>`, `list`, `extract`.
5. Web: multi-file drop → archive; list contents; extract selected files.
6. RLE pre-pass option; store original filename/mtime in `.nzip` metadata.

**Tests:** nested folders, unicode names, spaces, duplicate names, malicious archives (`../../etc/passwd`), 10,000 tiny files.

**Gate:** compress a folder, extract elsewhere, `diff -r` shows no differences.

---

## Phase 7: Advanced (optional but recommended)

**Tasks**
1. Encryption: libsodium Argon2id + secretstream; wrong-password and tamper tests. Do not implement your own cipher.
2. LZ77 + Huffman block type (hash-chain match finder, DEFLATE-style tables); specify layout in `FILE_FORMAT.md` first.
3. `auto` mode: sample the first block with each algorithm, choose the smaller.
4. Adaptive Huffman educational mode (CLI only, not in container v1) if time permits.

**Gate:** `lz77h` beats plain Huffman on text/source code; encrypted files fail cleanly with wrong passwords; auto mode never produces output larger than stored.

---

## Phase 8: Polish and delivery

**Tasks**
1. Complete all `.md` docs; keep the file format spec in sync with the code.
2. CI (GitHub Actions: macOS + Ubuntu): build, tests, sanitizers.
3. Release build (`-O2`/`-O3`, LTO), `scripts/demo.sh` that runs a scripted end-to-end demonstration.
4. Optional: Dockerfile, man page, shell completion, Homebrew-style install script, WASM build.
5. Final regression across the full corpus; record benchmark numbers in the report.

**Gate:** fresh clone → build → test → run in under 10 minutes following `SETUP_MACOS.md`.

---

## Requirements traceability (every brief feature)

| Brief item | Covered by |
|---|---|
| Compression | Phases 1–2 |
| Decompression | Phases 1–2 |
| Statistics (size, saved, %, ratio) | Phase 2 `Stats`, web result card |
| File handling `<fstream>` binary | Phases 1–3 |
| Tree visualization | Phase 2 (ASCII), Phase 5 (SVG) |
| Error handling table | Phase 2 error matrix |
| Menu interface | Phase 2 CLI menu |
| Generate codes display | Phase 2 `codes`, Phase 5 Lab |
| Special cases (empty, one symbol) | Phases 1–2 |
| Binary bytes not text bits | Phase 1 BitWriter |
| GUI, drag and drop | Phase 4 website |
| Multiple files, folders | Phase 6 |
| Progress bar | Phases 3–4 |
| History | Phase 5 |
| File comparison | Phase 5 |

## Definition of done (project)

1. All P0 and P1 features in `FEATURES.md` implemented and tested.
2. Zero failures on the test corpus under ASan/UBSan.
3. Website runs on 8080 (or fallback port, never 5000/7000).
4. Docs match behaviour; report and demo script ready (`REPORT_GUIDE.md`).

## Weekly milestones (suggested)

| Week | Milestone |
|---|---|
| 1 | Phases 0–1 complete |
| 2 | Phase 2 complete (CLI usable) |
| 3 | Phase 3 + start of Phase 4 |
| 4 | Website MVP demo |
| 5 | Phase 5 visualization |
| 6 | Phases 6–7 |
| 7–8 | Polish, report, buffer |

## Risk register

| Risk | Impact | Mitigation |
|---|---|---|
| Scope creep | Late delivery | Follow priorities; freeze P2/P3 at week 5 |
| Off-by-one in bit packing | Corrupt output | Property tests, reference decoder |
| Large-file memory use | Crashes | Block streaming, ASan, size caps |
| Frontend/back-end drift | Broken UI | Contract tests against `API.md` |
| macOS port conflict | Server won't start | Default 8080, reserved-port check |
