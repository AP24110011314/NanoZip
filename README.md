# NanoZip

> **Small files. Zero loss.** A lossless file compressor and interactive Huffman workspace built in C++17 (pure core engine, CLI, and localhost web app).

For the full project documentation, specifications, and design notes, see [`docs/README.md`](docs/README.md).

## Features

- **Core engine (`libnanozip`)**: Byte-level Canonical Huffman (`huffman`), DEFLATE-style LZ77+Huffman (`lz77h`), automatic sample-based selection (`auto`), stored fallback on incompressible/tiny files, optional RLE pre-pass (`--rle`), single-symbol / empty-file special handling, 1 MiB parallel block streaming, and CRC-32 header + payload verification.
- **Archives (`.nzar`)**: Directory recursion with safe extraction (rejecting path traversal, absolute paths, and symlink escapes).
- **Encryption**: Optional password encryption on `.nzip` files using `libsodium` (Argon2id + XChaCha20-Poly1305 authenticated stream chunks).
- **CLI & interactive menu (`nanozip`)**: Non-interactive subcommands (`compress`, `decompress`, `list`, `extract`, `stats`, `codes`, `tree`, `verify`, `bench`, `adaptive`, `serve`) plus an 8-option menu when invoked with no arguments.
- **Local Web App (`http://127.0.0.1:8080`)**: Drag-and-drop compress/decompress/text modes with SSE progress, Huffman Lab (step-by-step tree builder, encode playground, `.nzip` hex viewer, byte diff), history, benchmarks against `gzip`/`zip`/`bzip2`/`xz`, and an interactive Learn guide. Never binds macOS AirPlay ports `5000` or `7000`.

## Quick Start (macOS)

```bash
# Install build dependencies
brew install cmake ninja libsodium pkg-config

# Build Release + LTO and run tests
cmake --preset default
cmake --build build
ctest --test-dir build --output-on-failure

# Run scripted end-to-end demo
./scripts/demo.sh

# Start the web interface on http://127.0.0.1:8080
./build/nanozip serve
```

ASan/UBSan build:

```bash
cmake --preset asan
cmake --build build-asan
./build-asan/nanozip_tests
```

## Documentation & Results

- [Documentation Overview](docs/README.md)
- [macOS Setup Guide](docs/SETUP_MACOS.md)
- [Architecture](docs/ARCHITECTURE.md) & [Binary Format (`.nzip` / `.nzar`)](docs/FILE_FORMAT.md)
- [REST API Reference](docs/API.md) & [Security Notes](docs/SECURITY.md)
- [Benchmark & Corpus Regression Results](bench/results.md)
- [Report, Demo & Viva Guide](docs/REPORT_GUIDE.md)
