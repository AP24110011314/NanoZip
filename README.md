# NanoZip

> *Small files. Zero loss.*

Lossless file compression built on Huffman Coding: a C++17 core library (`libnanozip`), a command-line tool (`nanozip`), and a local web application.

## Features

- Byte-oriented canonical Huffman compression into compact `.nzip` containers
- Integrity verification with header and payload CRC-32 checksums
- Automatic stored-mode fallback when compression does not reduce size
- Multi-file and folder archives (`.nzar`) with path-traversal protection
- Local web UI on port `8080` (never ports `5000` or `7000` reserved by macOS AirPlay Receiver) with live progress, Huffman tree visualizer, history, and benchmarks

## Quick Start (macOS)

See [docs/SETUP_MACOS.md](docs/SETUP_MACOS.md) for prerequisites and detailed instructions.

```bash
cmake --preset default
cmake --build build
ctest --test-dir build --output-on-failure
```

Sanitizer build (ASan + UBSan):

```bash
cmake --preset asan
cmake --build build-asan
ctest --test-dir build-asan --output-on-failure
```

## Documentation

Full specifications live in [`docs/`](docs/README.md).
