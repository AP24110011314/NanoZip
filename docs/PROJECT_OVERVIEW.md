# NanoZip: Project Overview

## 1. Vision

NanoZip is a lossless compression utility that teaches and demonstrates Huffman Coding while behaving like a real tool. One C++ engine powers three front doors: a library, a CLI, and a website.

## 2. Problem and purpose

Files often contain skewed byte frequencies. Variable-length codes shrink them without losing information. The brief asks for a command-line Huffman tool; NanoZip extends it to a complete product with a web UI, integrity checking, archives, analytics and visualization.

## 3. Goals

1. Compress and decompress any file byte-for-byte (lossless, verified by checksum).
2. Produce genuinely smaller output by storing packed bits plus a compact header.
3. Make the algorithm visible: frequency charts, code tables, animated tree construction.
4. Be safe: never crash on empty, tiny, huge, random or corrupted input.
5. Be measurable: statistics, entropy, comparison against gzip and zip.

## 4. Non-goals (for v1)

- Beating gzip/zstd/xz on ratio. NanoZip's core is Huffman, an educational and strong baseline.
- Cloud hosting, accounts or multi-user storage. The site runs locally.
- Streaming of network sockets.

## 5. Users

| User | Need |
|---|---|
| Student / evaluator | Understand and demo Huffman Coding end to end |
| Casual user | Drag a file, get a smaller file, download it |
| Developer | Use `libnanozip` or the REST API |

## 6. Scope summary

- Core: frequency analysis, tree, canonical codes, bit packing, decode, stats.
- Container: `.nzip` with magic, version, flags, checksums.
- Interfaces: CLI + REST + website.
- Extras: archives, encryption, parallel blocks, LZ77+Huffman mode, benchmarks, history.

Full list: `FEATURES.md`.

## 7. Success criteria

| Criterion | Target |
|---|---|
| Round-trip correctness | 100% of test corpus is byte-identical after decompress |
| Edge cases | Empty file, 1 byte, single repeated byte, all 256 byte values, 0-byte output paths all pass |
| Text compression | English text typically reaches 40–45% savings with plain Huffman |
| Never worse than +header | Auto-fallback to stored mode when compression does not help |
| Performance | 100 MB file compresses in seconds on a modern MacBook, with progress shown |
| Web | Upload, progress, download, tree visualizer all working on port 8080 |
| Docs | Every doc in README map is complete and consistent |

## 8. Naming and branding

Project, binary, library, website and file extension all use **NanoZip** / `nanozip` / `.nzip`. Tagline: *"Small files. Zero loss."*

## 9. Constraints

- macOS development machine: avoid ports 5000 and 7000 (AirPlay Receiver). Default 8080.
- No external services required; works offline.
- Minimal dependencies (header-only libraries where possible).
