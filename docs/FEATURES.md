# NanoZip: Feature Catalogue

Priority: **P0** must have, **P1** should have, **P2** nice to have, **P3** stretch.
Phase numbers refer to `IMPLEMENTATION_PLAN.md`.

## A. Features from the original brief

| ID | Feature | Priority | Phase | Notes |
|---|---|---|---|---|
| A1 | File compression (Huffman) | P0 | 1 | Byte-based, packed bits |
| A2 | File decompression | P0 | 1 | Table-driven canonical decode |
| A3 | Compression statistics (size, saved, %, ratio) | P0 | 2 | Shown after compress and for any `.nzip` |
| A4 | File handling with `<fstream>` binary mode | P0 | 1 | `std::ifstream`/`ofstream` with `ios::binary` |
| A5 | Huffman tree visualization | P1 | 5 | ASCII in CLI, animated SVG on web |
| A6 | Error handling (missing, empty, invalid, corrupt, write error, unsupported) | P0 | 2 | Typed error codes shared by CLI and API |
| A7 | Menu-driven interface | P1 | 2 | Interactive menu when run with no arguments |
| A8 | Display Huffman codes | P0 | 2 | Table, JSON, CSV |
| A9 | GUI | P1 | 4 | Replaced by the NanoZip website |
| A10 | Drag and drop | P1 | 4 | Browser drop zone |
| A11 | Multiple file support | P1 | 6 | `.nzar` archive |
| A12 | Folder compression | P1 | 6 | Recursive, preserves relative paths |
| A13 | Progress bar | P1 | 4 | SSE events to the browser; CLI bar |
| A14 | Compression history | P1 | 5 | JSON-lines or SQLite |
| A15 | File comparison | P2 | 5 | Byte-diff and checksum compare original vs restored |

## B. New features (not in the brief)

### B1. Core engine

| ID | Feature | Priority | Phase |
|---|---|---|---|
| B1.1 | Canonical Huffman codes (header stores lengths only) | P0 | 1 |
| B1.2 | Length-limited codes (max 15 bits) | P1 | 3 |
| B1.3 | Deterministic tie-breaking (reproducible output) | P0 | 1 |
| B1.4 | Stored-mode fallback when compression does not help | P0 | 2 |
| B1.5 | Single-symbol and empty-file special cases | P0 | 1 |
| B1.6 | Sparse vs dense header auto-selection | P1 | 3 |
| B1.7 | Block-based compression with per-block tables | P1 | 3 |
| B1.8 | Multithreaded block compress/decompress | P2 | 3 |
| B1.9 | Streaming IO with bounded memory | P1 | 3 |
| B1.10 | RLE pre-pass option | P2 | 6 |
| B1.11 | LZ77 + Huffman mode (`lz77h`, DEFLATE-like) | P2 | 7 |
| B1.12 | Auto mode: try algorithms on a sample, pick the best | P2 | 7 |
| B1.13 | Adaptive Huffman (educational mode) | P3 | 7 |

### B2. Integrity and format

| ID | Feature | Priority | Phase |
|---|---|---|---|
| B2.1 | Magic number, version, flags | P0 | 1 |
| B2.2 | CRC-32 of original and header CRC | P0 | 2 |
| B2.3 | `verify` command (test without writing output) | P1 | 2 |
| B2.4 | Optional SHA-256 display | P2 | 5 |
| B2.5 | Original filename and modified time stored | P1 | 6 |
| B2.6 | Forward-compatible version handling (clear error on newer format) | P1 | 2 |

### B3. Analysis and education

| ID | Feature | Priority | Phase |
|---|---|---|---|
| B3.1 | Entropy, average code length, efficiency % | P1 | 2 |
| B3.2 | Frequency histogram chart | P1 | 5 |
| B3.3 | Step-by-step tree builder (play, pause, step) | P1 | 5 |
| B3.4 | Encode-a-string playground (type text, see bits live) | P1 | 5 |
| B3.5 | Bit-level / hex viewer for `.nzip` | P2 | 5 |
| B3.6 | Estimate compressed size before compressing | P1 | 4 |
| B3.7 | "Why didn't this compress?" explainer | P2 | 5 |
| B3.8 | Export code table (CSV / JSON), export tree (SVG / PNG) | P2 | 5 |

### B4. Benchmark and comparison

| ID | Feature | Priority | Phase |
|---|---|---|---|
| B4.1 | Benchmark vs gzip, zip, bzip2, xz | P1 | 5 |
| B4.2 | Charts: ratio and speed per tool/file type | P1 | 5 |
| B4.3 | Built-in sample corpus (text, CSV, repeated, random) | P2 | 5 |
| B4.4 | Timing: compress and decompress MB/s | P1 | 2 |

### B5. Security

| ID | Feature | Priority | Phase |
|---|---|---|---|
| B5.1 | Password encryption (libsodium secretstream + Argon2id) | P2 | 7 |
| B5.2 | Decompression-bomb guard and size limits | P0 | 2 |
| B5.3 | Path-traversal protection in archive extraction | P0 | 6 |
| B5.4 | Upload size limit, temp-file cleanup, rate limiting | P0 | 4 |
| B5.5 | Localhost-only binding by default | P0 | 4 |

### B6. Web and UX

| ID | Feature | Priority | Phase |
|---|---|---|---|
| B6.1 | Paste text and compress directly | P1 | 4 |
| B6.2 | Batch upload (many files at once) | P1 | 6 |
| B6.3 | Cancel in-progress job | P1 | 4 |
| B6.4 | Dark/light theme | P2 | 5 |
| B6.5 | Keyboard shortcuts and accessibility (ARIA, focus states) | P2 | 5 |
| B6.6 | Download as `.nzip`, show restored file preview for text | P1 | 4 |
| B6.7 | Learn page: concise Huffman tutorial with interactive examples | P2 | 5 |
| B6.8 | Port auto-fallback and clear startup message | P0 | 4 |
| B6.9 | Responsive layout for laptop and phone | P2 | 5 |

### B7. Engineering and delivery

| ID | Feature | Priority | Phase |
|---|---|---|---|
| B7.1 | Unit, integration, fuzz and property tests | P0 | 1–8 |
| B7.2 | CMake presets, Makefile shortcuts | P1 | 0 |
| B7.3 | GitHub Actions CI (macOS + Linux) | P2 | 8 |
| B7.4 | Dockerfile (for Linux demo; not needed on macOS) | P3 | 8 |
| B7.5 | Structured logging with levels | P1 | 4 |
| B7.6 | Config file / env vars (`NANOZIP_PORT`, `NANOZIP_MAX_UPLOAD_MB`) | P1 | 4 |
| B7.7 | WebAssembly build for in-browser compression | P3 | 8 |
| B7.8 | Shell completion and man page | P3 | 8 |
| B7.9 | Compress-from-stdin / decompress-to-stdout (pipes) | P2 | 3 |

## C. Minimum viable NanoZip (what "done" means)

All P0 items plus A5, A7, A9, A10, A13, B3.1–B3.3, B4.1. Everything else adds polish.

## D. Explicitly deferred

User accounts, cloud storage, sharing links, payment, mobile apps.
