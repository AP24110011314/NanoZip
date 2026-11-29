# NanoZip Benchmark & Corpus Regression Results

Recorded against the Release build (`-O3` + LTO, `-Wall -Wextra -Wpedantic`) on macOS (Apple Silicon) using `./build/nanozip` (v1.0.0).

## 1. Corpus Round-Trip & Size Matrix

Every sample below compressed and decompressed byte-identically (`cmp` / SHA-256 verified) under `huffman`, `lz77h`, and `auto` (with default container metadata enabled unless noted).

| Sample | Original (B) | `huffman` (B) | `lz77h` (B) | `auto` (B) | Lossless Verified |
|---|---:|---:|---:|---:|---|
| `empty.bin` | 0 | 55 | 55 | 55 | Yes |
| `one_byte.bin` | 1 | 68 | 68 | 68 | Yes |
| `brief_example.txt` | 15 | 87 | 87 | 87 | Yes |
| `english.txt` | 1,702 | 1,119 | 1,055 | 1,055 | Yes |
| `src/core/container.cpp` | 68,709 | 39,601 | 12,648 | 12,648 | Yes |
| `same_byte_1MB.bin` | 1,048,576 | 73 | 73 | 73 | Yes |
| `two_symbols_64K.bin` | 65,536 | 8,276 | 318 | 318 | Yes |
| `all_bytes_64K.bin` | 65,536 | 65,608 | 926 | 926 | Yes |
| `skewed_fib.bin` | 361,392 | 143,325 | 1,486 | 1,486 | Yes |
| `random_1MB.bin` | 1,048,576 | 1,048,645 | 1,048,645 | 1,048,645 | Yes |

## 2. Tool Comparison (`nanozip bench`, `--no-metadata`, 1 thread for NanoZip)

### `english.txt` (1,702 B)
| Tool | Size (B) | Saved % | Compress (ms) | Decompress (ms) |
|---|---:|---:|---:|---:|
| `nanozip-huffman` | 1,098 | 35.49% | 0.25 | 0.06 |
| `nanozip-lz77h` | 1,034 | 39.25% | 0.23 | 0.06 |
| `gzip -9` | 887 | 47.88% | 2.94 | 2.23 |
| `bzip2 -9` | 916 | 46.18% | 2.75 | 2.33 |
| `xz -6` | 1,012 | 40.54% | 6.44 | 2.94 |
| `zip -9` | 1,053 | 38.13% | 2.76 | 2.69 |

### `src/core/container.cpp` (68,709 B)
| Tool | Size (B) | Saved % | Compress (ms) | Decompress (ms) |
|---|---:|---:|---:|---:|
| `nanozip-huffman` | 39,578 | 42.40% | 0.77 | 0.51 |
| `nanozip-lz77h` | 12,625 | 81.63% | 1.06 | 0.44 |
| `gzip -9` | 11,758 | 82.89% | 6.19 | 2.44 |
| `bzip2 -9` | 10,612 | 84.56% | 5.28 | 3.18 |
| `xz -6` | 10,980 | 84.02% | 15.24 | 3.59 |
| `zip -9` | 11,924 | 82.65% | 6.60 | 2.73 |

### `same_byte_1MB.bin` (1,048,576 B)
| Tool | Size (B) | Saved % | Compress (ms) | Decompress (ms) |
|---|---:|---:|---:|---:|
| `nanozip-huffman` | 46 | 100.00% | 2.23 | 0.71 |
| `nanozip-lz77h` | 46 | 100.00% | 2.12 | 0.74 |
| `gzip -9` | 1,052 | 99.90% | 5.43 | 3.39 |
| `bzip2 -9` | 48 | 100.00% | 10.01 | 6.21 |
| `xz -6` | 292 | 99.97% | 12.79 | 7.28 |
| `zip -9` | 1,218 | 99.88% | 7.43 | 7.61 |

### `random_1MB.bin` (1,048,576 B, incompressible)
| Tool | Size (B) | Saved % | Compress (ms) | Decompress (ms) |
|---|---:|---:|---:|---:|
| `nanozip-huffman` | 1,048,621 | -0.00% | 5.72 | 1.21 |
| `nanozip-lz77h` | 1,048,621 | -0.00% | 20.50 | 0.90 |
| `gzip -9` | 1,048,914 | -0.03% | 20.88 | 4.27 |
| `bzip2 -9` | 1,053,643 | -0.48% | 86.04 | 41.17 |
| `xz -6` | 1,048,696 | -0.01% | 111.75 | 5.03 |
| `zip -9` | 1,048,920 | -0.03% | 22.33 | 8.19 |

## 3. Large-File Streaming Throughput (100 MiB Text/Source, `104,857,600 B`)

| Mode | Compressed Size (B) | Saved % | Compress (s) | Decompress (s) | Target (`TESTING.md` §7) |
|---|---:|---:|---:|---:|---|
| `huffman` (`--threads 1`) | 60,242,065 | 42.55% | 0.723 | 0.635 | Pass (`<= 3 s` / `<= 2 s`) |
| `huffman` (`--threads 0`, auto) | 60,242,065 | 42.55% | 0.177 | 0.116 | Pass |
| `lz77h` (`--threads 0`, auto) | 18,962,794 | 81.92% | 0.216 | 0.102 | Pass |
