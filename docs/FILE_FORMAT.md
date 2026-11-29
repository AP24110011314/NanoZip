# NanoZip: File Format Specification (v1)

All integers are **little-endian**. Bits inside a byte are packed **MSB first**. CRC-32 is the standard IEEE 802.3 polynomial (same as zip/gzip).

## 1. `.nzip` (single file) layout

```
┌───────────────────────────┐
│ Fixed header (28 bytes)   │
│ Optional metadata         │
│ Header CRC-32 (4 bytes)   │
│ [Encryption block]        │  only if flag bit1 set
│ Block 0 … Block N-1       │
│ Footer (4 bytes)          │
└───────────────────────────┘
```

### 1.1 Fixed header

| Offset | Size | Field | Notes |
|---|---|---|---|
| 0 | 4 | `magic` | ASCII `NZIP` |
| 4 | 1 | `version` | `1` |
| 5 | 1 | `flags` | see below |
| 6 | 1 | `algo` | 0 stored, 1 huffman, 2 lz77h, 3 adaptive |
| 7 | 1 | `reserved` | must be 0 |
| 8 | 8 | `orig_size` | total bytes of original data |
| 16 | 4 | `block_size` | nominal block size in bytes |
| 20 | 4 | `block_count` | number of blocks |
| 24 | 4 | `orig_crc32` | CRC-32 of the whole original |

### 1.2 Flags

| Bit | Meaning |
|---|---|
| 0 | All blocks stored (no compression benefit) |
| 1 | Encrypted |
| 2 | RLE pre-pass applied before entropy coding |
| 3 | Metadata present (filename, mtime) |
| 4–7 | Reserved, must be 0 |

### 1.3 Metadata (if flag bit 3)

| Size | Field |
|---|---|
| 2 | `name_len` (≤ 1024) |
| name_len | UTF-8 filename, no path separators |
| 8 | `mtime` Unix seconds |

### 1.4 Header CRC

`header_crc32` over every byte from offset 0 to the end of metadata. Verified before any size field is trusted.

## 2. Blocks

Each block has a 9-byte header followed by its payload.

| Size | Field |
|---|---|
| 1 | `type`: 0 stored, 1 huffman, 2 single-symbol, 3 lz77h |
| 4 | `raw_len` bytes of original data in this block |
| 4 | `payload_len` bytes following this header |

### 2.1 Stored block (type 0)
Payload = raw bytes (`payload_len == raw_len`).

### 2.2 Single-symbol block (type 2)
Payload = 1 byte (the symbol). The block expands to `raw_len` copies. No tree, no bits.

### 2.3 Huffman block (type 1)

| Size | Field |
|---|---|
| 1 | `table_mode`: 0 dense, 1 sparse |
| var | code-length table |
| 4 | `bit_count` valid payload bits (last byte padded with zeros) |
| ceil(bit_count/8) | packed codes |

**Dense table:** 256 nibbles (128 bytes), symbol 0 first, high nibble first. Value 0 = symbol unused, 1–15 = code length.

**Sparse table:** 1 byte `count-1` (1–256 entries), then `count` pairs of `(symbol u8, length u8)`. The encoder picks whichever form is smaller (sparse wins when fewer than ~85 distinct bytes).

Constraints the decoder must enforce:
- At least 2 symbols have non-zero length (a single symbol uses type 2).
- Every length ≤ 15.
- Kraft sum equals exactly 1 (`Σ 2^-len == 1`): rejects incomplete or oversubscribed tables.
- `bit_count ≤ payload bytes × 8` and decoding must produce exactly `raw_len` symbols.

### 2.4 lz77h block (type 3, phase 7)
DEFLATE-style LZ77 (32 KiB window, min match 3, max match 258) followed by two canonical Huffman tables (lengths capped at 15 bits):
- `litlen_mode u8`: `0` dense (143 bytes = 286 nibbles, high nibble first) or `1` sparse (`count u16 LE` + `count × { sym u16 LE, len u8 }`) for symbols `0..285` (`0..255` literals, `257..285` DEFLATE match lengths with 0–5 extra bits).
- `dist_mode u8`: `0` dense (15 bytes = 30 nibbles, high nibble first) or `1` sparse (`count u8` + `count × { sym u8, len u8 }`) for distance symbols `0..29` (0–13 extra bits).
- `bit_count u32 LE` + `ceil(bit_count / 8)` bytes of MSB-first packed codes and extra bits.

## 3. Footer

4 bytes ASCII `NZED`. Missing or wrong footer → `TRUNCATED`.

## 4. Canonical code assignment

1. Collect `(length, symbol)` pairs with length > 0; sort by length then symbol value.
2. `code = 0` for the first entry. For each next entry: `code = (code + 1) << (len_next - len_prev)`.
3. Codes are written MSB first.

### Worked example: `AAAAABBBBCCCDDE`

Huffman lengths: A=2, B=2, C=2, D=3, E=3.

| Symbol | Length | Canonical code |
|---|---|---|
| A | 2 | 00 |
| B | 2 | 01 |
| C | 2 | 10 |
| D | 3 | 110 |
| E | 3 | 111 |

Total payload 33 bits → 5 bytes. Sparse table = 1 + 5×2 = 11 bytes. Even so, container overhead (≈ 60 bytes) exceeds the 15 original bytes, so tiny files **grow**. The UI shows this plainly and the CLI prints a "file too small to benefit" hint. Compression pays off from a few hundred bytes upward, depending on skew.

## 5. Encryption block (flag bit 1)

```
16 bytes  Argon2id salt
 4 bytes  Argon2id parameters id (1 = INTERACTIVE, 2 = MODERATE)
24 bytes  secretstream header
```

Then each block (`[block header + payload]`) is sealed as `[chunk_len u32 LE][authenticated secretstream chunk]`, with the final chunk tagged `FINAL` to detect truncation (if `block_count == 0`, one empty `FINAL` chunk is sealed). A wrong password or tampering gives `BAD_PASSWORD`. The header CRC remains plaintext so format sniffing still works.

## 6. `.nzar` (multi-file archive)

```
magic "NZAR" | version u8 (1) | reserved u8 (0) | entry_count u32
Entry 0: [entry header: path_len u16 | path UTF-8 | kind u8 | mtime u64 | size u64 | comp_size u64]
         [complete .nzip stream of comp_size bytes if kind == 0, else 0 bytes]
Entry 1: …
Index: entry_count × { path_len u16, path UTF-8, kind u8 (0 file, 1 dir),
                       mtime u64, size u64, offset u64, comp_size u64 }
Footer: index_offset u64 | index_crc32 u32 | "NZAE"
```

- `offset` in the trailing `Index` is the byte offset of the entry's `.nzip` stream inside the `.nzar` file.
- Paths are relative, `/`-separated, and normalized on write.
- On extract, reject absolute paths, `..` segments, and symlink escapes (see `SECURITY.md`).
- The trailing index allows listing and extracting one file without reading the rest.
- Each file is an independent `.nzip` stream, so a corrupted entry does not ruin others.

## 7. Versioning policy

- Readers accept `version <= supported`. Higher → `UNSUPPORTED_VERSION` with upgrade hint.
- New optional features use reserved flag bits; unknown flags set → refuse safely.
- Any breaking change bumps `version`.

## 8. Validation order (decoder)

1. File ≥ minimum size; magic matches.
2. Version supported; reserved bytes zero.
3. Header CRC.
4. Size sanity (`orig_size` ≤ configured limit; `block_count × block_size` consistent, or bounded by RLE pre-pass length when flag bit 2 is set).
5. Per block: type known, lengths sane, tables valid (Kraft), payload within file bounds.
6. After decoding (and RLE decoding if flag bit 2 is set): output length equals `orig_size`, CRC-32 equals `orig_crc32`, footer present.
