# NanoZip: Architecture

## 1. Layers

```
┌────────────────────────────────────────────────────────────┐
│ Website (static HTML/CSS/JS)        CLI (nanozip binary)   │
└───────────────┬────────────────────────────┬───────────────┘
                │ REST + SSE (port 8080)     │ direct calls
┌───────────────▼────────────────────────────▼───────────────┐
│ Service layer: JobManager, HistoryStore, Config, Logger    │
└───────────────────────────────┬────────────────────────────┘
┌───────────────────────────────▼────────────────────────────┐
│ libnanozip (pure C++17, no HTTP, no globals)               │
│ Analyzer · HuffmanBuilder · CanonicalCoder · BitIO ·       │
│ Container (reader/writer) · Archive · Crypto · Stats       │
└────────────────────────────────────────────────────────────┘
```

Rule: `libnanozip` never knows about HTTP or the CLI. Everything above it is a thin adapter, so one test suite covers all behaviour.

## 2. Repository layout

```
NanoZip/
├── CMakeLists.txt
├── CMakePresets.json
├── README.md
├── docs/                    # all .md files
├── include/nanozip/         # public headers
│   ├── analyzer.hpp         # frequencies, entropy
│   ├── huffman.hpp          # tree build, length-limited lengths
│   ├── canonical.hpp        # code assignment, decode tables
│   ├── bitio.hpp            # BitWriter / BitReader
│   ├── container.hpp        # .nzip header/blocks
│   ├── archive.hpp          # .nzar multi-file
│   ├── crypto.hpp           # optional encryption
│   ├── stats.hpp            # sizes, %, ratio, speed
│   ├── errors.hpp           # error codes + exceptions/Result
│   └── nanozip.hpp          # facade: compress(), decompress(), verify()
├── src/
│   ├── core/                # implementations of the above
│   ├── cli/                 # main.cpp, menu, argument parser, tree printer
│   └── server/              # http_server.cpp, routes, job_manager, history
├── web/                     # frontend (served statically)
│   ├── index.html, analyze.html, history.html, benchmark.html, learn.html
│   ├── css/ , js/ , assets/
├── third_party/             # httplib.h, json.hpp (vendored)
├── tests/
│   ├── unit/, integration/, fuzz/, data/
├── bench/                   # benchmark runner + sample corpus
└── scripts/                 # build.sh, run.sh, check_port.sh, demo.sh
```

## 3. Core modules

| Module | Responsibility | Key data |
|---|---|---|
| Analyzer | One pass over input; frequency[256], total, entropy | `Frequencies` |
| HuffmanBuilder | Min-heap build; returns node tree (for visualization) and code lengths; applies length limit | `Node`, `CodeLengths` |
| CanonicalCoder | Lengths → codes; builds encode table and fast decode table | `CodeTable`, `DecodeTable` |
| BitWriter / BitReader | Pack and unpack bits, MSB-first, with flush and valid-bit count | byte buffers |
| Container | Write/read header, blocks, CRC, flags; validate everything before allocating | `NzipHeader`, `BlockHeader` |
| Archive | Directory walk, path normalization, entry table | `NzarEntry` |
| Crypto | Password → key (Argon2id), authenticated chunk encryption | optional |
| Stats | Compute original, compressed, saved, percent, ratio, bits/symbol, MB/s | `Stats` |
| Facade | Orchestrates: analyze → choose mode → encode → write | `CompressOptions`, `Result` |

## 4. Compression data flow

```
input file ──► split into blocks (default 1 MiB)
                 │ per block (parallel)
                 ├─► Analyzer ─► HuffmanBuilder ─► CanonicalCoder
                 ├─► encode symbols ─► BitWriter
                 └─► if packed ≥ raw ─► emit STORED block
              ──► Container writes header + blocks + CRC
              ──► Stats computed from real file sizes (metadata included)
```

## 5. Decompression data flow

```
read header ─► validate magic/version/flags/sizes/CRC
  ─► per block: read lengths ─► canonical decode table ─► decode bits
  ─► write output ─► compare CRC-32 ─► report OK / corrupted
```

## 6. Decode strategy

Primary: lookup table indexed by next `maxLen` bits (≤15 → 32K entries, fits in cache); fallback: canonical walk using first-code/offset arrays. A plain tree-walk decoder is kept in tests as a reference implementation to cross-check results.

## 7. Server design

- Single process, thread pool for jobs (`hardware_concurrency()` workers, minimum 2).
- `JobManager` holds jobs: `id`, `type`, `state` (queued, running, done, failed, cancelled), `progress 0–100`, `result path`, `stats`, `error`.
- Progress delivered by **Server-Sent Events** (simple, one-way, works with plain `EventSource`).
- Uploaded files stream to a temp dir `~/.nanozip/tmp/<jobId>/`; deleted on completion, cancel, or after a TTL (default 30 min). A startup sweep removes leftovers.
- `HistoryStore` appends JSON-lines to `~/.nanozip/history.jsonl` (entries: id, time, op, name, sizes, ratio, algo, duration).
- Binds to `127.0.0.1` by default; `--host 0.0.0.0` needs an explicit flag.

## 8. Configuration

| Key | Env var | CLI flag | Default |
|---|---|---|---|
| Port | `NANOZIP_PORT` | `--port` | 8080 |
| Host | `NANOZIP_HOST` | `--host` | 127.0.0.1 |
| Max upload (MB) | `NANOZIP_MAX_UPLOAD_MB` | `--max-upload` | 512 |
| Block size (KiB) | `NANOZIP_BLOCK_KB` | `--block-size` | 1024 |
| Threads | `NANOZIP_THREADS` | `--threads` | auto |
| Data dir | `NANOZIP_HOME` | `--home` | `~/.nanozip` |
| Log level | `NANOZIP_LOG` | `--log` | info |

Port rules: refuse 5000 and 7000 with a helpful message; if the chosen port is busy, try the next free port above 8080 and print the final URL.

## 9. Error model

Every failure maps to a stable code used by CLI exit status, REST payloads and UI messages.

| Code | Name | Meaning |
|---|---|---|
| 1001 | `FILE_NOT_FOUND` | Input missing |
| 1002 | `EMPTY_INPUT` | Zero-byte input (handled, informational) |
| 1003 | `READ_ERROR` | IO failure while reading |
| 1004 | `WRITE_ERROR` | Cannot create/write output |
| 2001 | `BAD_MAGIC` | Not a NanoZip file |
| 2002 | `UNSUPPORTED_VERSION` | Newer format than this build |
| 2003 | `HEADER_CORRUPT` | Header CRC or field invalid |
| 2004 | `DATA_CORRUPT` | Block CRC or decode failure |
| 2005 | `TRUNCATED` | File ends early |
| 2006 | `SIZE_LIMIT` | Declared size exceeds configured limit |
| 3001 | `UNSUPPORTED_TYPE` | Format/extension not supported |
| 3002 | `BAD_PASSWORD` | Wrong password or tampered ciphertext |
| 4001 | `PORT_RESERVED` | Port 5000/7000 requested |
| 4002 | `UPLOAD_TOO_LARGE` | Over the configured limit |

## 10. Design principles

1. Validate before allocate: never trust sizes read from a file.
2. Deterministic output: same input + options = same bytes.
3. One source of truth for stats: computed in `libnanozip`, never recomputed in the UI.
4. Small functions, RAII everywhere, no raw `new`/`delete`.
5. Compile with `-Wall -Wextra -Wpedantic`, run sanitizers (ASan/UBSan) in test builds.
