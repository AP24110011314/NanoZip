# NanoZip: Research Notes

## 1. Compression basics

| Term | Meaning |
|---|---|
| Lossless | Decompressed output is identical to the input |
| Entropy `H` | Theoretical minimum average bits per symbol: `H = -Σ p(i)·log2 p(i)` |
| Redundancy | Gap between 8 bits/byte and `H`; this is what compressors remove |
| Prefix code | No code is a prefix of another, so decoding needs no separators |

Huffman (1952) builds an optimal prefix code for a *known symbol frequency distribution*, where each symbol gets a whole number of bits. Average code length `L` always satisfies `H ≤ L < H + 1`.

## 2. Algorithm summary

1. Count byte frequencies.
2. Push a leaf per symbol into a min-priority queue keyed by frequency.
3. Pop two smallest nodes, push a parent with summed frequency, repeat until one node remains.
4. Walk the tree (left = 0, right = 1) to obtain codes.
5. Encode, pack bits into bytes, store a header to rebuild the code on decode.

Complexity: counting `O(n)`, tree `O(k log k)`, encode/decode `O(n)`; `k ≤ 256` for byte-based input, so tree cost is effectively constant.

## 3. Worked example (verified)

Input `AAAAABBBBCCCDDE` (15 bytes = 120 bits).

| Symbol | Freq | Code | Bits used |
|---|---|---|---|
| A | 5 | 11 | 10 |
| B | 4 | 10 | 8 |
| C | 3 | 00 | 6 |
| D | 2 | 011 | 6 |
| E | 1 | 010 | 3 |
| **Total** | 15 | | **33 bits** |

- Payload: 33 bits → 5 bytes (vs 15). Average code length 2.2 bits.
- Entropy: `H ≈ 2.149` bits/symbol, so efficiency ≈ 97.7%.
- Lesson for the UI: with a header, this 15-byte file would *grow*. NanoZip must detect this and fall back to **stored mode**.

### Corrections to the brief

- The brief shows `AABBC` encoding to `111110100` (9 bits). With the stated codes it is `1111101000` (10 bits: 11·11·10·10·00).
- The brief says codes depend on tie-breaking. True: tied nodes can produce different, equally optimal trees. NanoZip fixes a deterministic tie-break (lower frequency, then lower minimum symbol value, then creation order) so output is reproducible.
- Option 3 "View Compression Statistics" needs data from a previous run. NanoZip stores stats inside the `.nzip` header and in a history store, so it works on any `.nzip` without recompressing.

## 4. Key design decisions

### 4.1 Bytes, not characters
Treat input as bytes (alphabet 0–255). This makes images, PDFs, binaries and UTF-8 text all work, and avoids encoding bugs with multibyte characters.

### 4.2 Canonical Huffman codes
Instead of storing frequencies or a serialized tree, store only **code lengths** per symbol. Both encoder and decoder regenerate identical codes by sorting (length, symbol) and assigning increasing binary values. Benefits:

- Header shrinks (≤128 bytes with nibble packing, less when sparse).
- Fast table-driven decoding (no tree walk per bit).
- Deterministic, spec-able format.

The visual tree in the UI is built separately from frequencies for teaching, and matches code lengths.

### 4.3 Length-limited codes
Cap code length at 15 (nibble-friendly) using the package-merge algorithm or a height-limiting heuristic. Prevents pathological 255-bit codes from skewed Fibonacci-like frequencies.

### 4.4 Special cases

| Case | Handling |
|---|---|
| Empty file | Header only, `orig_size = 0`, no payload |
| One distinct byte | Store the byte and count (RLE-style); do not rely on a 0-bit code |
| Two distinct bytes | Both get 1-bit codes |
| Incompressible/random data | Auto-switch to stored mode |
| Final byte padding | Header records total payload bit count |

### 4.5 Integrity
CRC-32 of original data (and header CRC) so corrupted or truncated files are detected rather than producing garbage. Optional SHA-256 for verification display.

### 4.6 Block-based compression
Split input into blocks (default 1 MiB). Each block may have its own table, which helps files whose statistics change, and enables multithreading and progress reporting. Tradeoff: per-block header overhead, so block size is tunable.

## 5. Beyond plain Huffman

| Technique | Idea | Value to NanoZip |
|---|---|---|
| RLE pre-pass | Collapse long runs | Helps bitmaps, logs, sparse data |
| LZ77 + Huffman (DEFLATE-like) | Replace repeats with (length, distance), then Huffman the tokens | Large ratio gains; powers ZIP/PNG/gzip |
| Adaptive Huffman (FGK/Vitter) | Update tree while streaming | Good teaching extra; slower, rarely used |
| Arithmetic / ANS coding | Fractional bits per symbol | Near-entropy; used in zstd (FSE) |
| BWT + MTF + Huffman | bzip2 pipeline | Strong on text; heavier |

Recommended path: plain Huffman first, then optional `lz77h` mode.

## 6. Expected results (rule-of-thumb)

| Data | Typical savings with order-0 Huffman |
|---|---|
| English text | 40–45% |
| Source code | 35–45% |
| CSV / logs | 40–70% |
| Already compressed (JPG, MP4, ZIP) | ~0% (fallback to stored) |
| Random bytes | ~0% |

These are rough planning numbers; NanoZip's benchmark page measures actual values.

## 7. Comparison tools for the benchmark page

Use `gzip -9`, `zip`, `bzip2`, and `xz` (all available on macOS) as baselines via the CLI `bench` command, which shells out when present and skips gracefully when missing.

## 8. Libraries evaluated

| Need | Choice | Why |
|---|---|---|
| HTTP server | cpp-httplib | Single header, multipart upload, static files, simple |
| JSON | nlohmann/json | Ergonomic, header-only |
| Tests | Catch2 v3 (or GoogleTest) | Easy CMake integration |
| Encryption | libsodium | Misuse-resistant (XChaCha20-Poly1305 secretstream, Argon2id KDF) |
| CRC/SHA | Own CRC-32 table; SHA-256 from libsodium | No extra deps |
| Frontend | Vanilla JS + SVG/Canvas | No build step, runs everywhere |

Alternatives considered: Crow/Drogon (heavier), Node/Express wrapper (second language), WebAssembly build (listed as a stretch goal in `FEATURES.md`).

## 9. Risks

| Risk | Mitigation |
|---|---|
| Header makes small files bigger | Stored-mode fallback, sparse header |
| Memory use on huge files | Block processing, streaming IO |
| Decompression bombs | Cap declared sizes, validate before allocating |
| Port clash on macOS | Default 8080, auto-pick next free port if busy, never 5000/7000 |
| Corrupted input crashes decoder | Strict validation, fuzz testing |

## 10. References to study

- D. A. Huffman, "A Method for the Construction of Minimum-Redundancy Codes", 1952.
- RFC 1951 (DEFLATE), RFC 1952 (gzip).
- Moffat & Turpin, *Compression and Coding Algorithms* (canonical codes, length limiting).
- Larmore & Hirschberg, package-merge algorithm for length-limited codes.
- Claude Shannon, "A Mathematical Theory of Communication", 1948.
