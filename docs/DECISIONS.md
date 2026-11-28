# NanoZip: Design Decisions & Spec Clarifications

This file records resolutions to minor ambiguities or tensions found across the specification documents in `docs/`.

---

## D1. Library Target Name vs Output Library Name
- **Context:** `PROJECT_OVERVIEW.md` and `ARCHITECTURE.md` refer to the core library as `libnanozip`, while `IMPLEMENTATION_PLAN.md` Phase 0 names the CMake target `nanozip_core`.
- **Decision:** Name the CMake static library target `nanozip_core` and set its `OUTPUT_NAME` property to `nanozip`, producing `libnanozip.a`.

## D2. Vendored Catch2 vs CMake FetchContent
- **Context:** `IMPLEMENTATION_PLAN.md` allows adding Catch2 via CMake `FetchContent` or vendoring it. `PROJECT_OVERVIEW.md` requires offline builds with no external services.
- **Decision:** Vendor Catch2 v3 amalgamated (`third_party/catch2/catch_amalgamated.hpp` and `catch_amalgamated.cpp`) alongside `httplib.h` and `json.hpp` so builds and tests work offline from a clean checkout without network access.

## D3. CMake Presets (`default` and `asan`)
- **Context:** `IMPLEMENTATION_PLAN.md` Phase 0 gate uses `cmake --preset default && cmake --build build`, while `SETUP_MACOS.md` shows `build` (Release) and `build-asan` (Debug with `-DNANOZIP_SANITIZE=ON`).
- **Decision:** Define two presets in `CMakePresets.json` using Ninja: `default` (binaryDir `build`, Release, `NANOZIP_SANITIZE=OFF`) and `asan` (binaryDir `build-asan`, Debug, `NANOZIP_SANITIZE=ON`).

## D4. Statistics Readability from `.nzip` Without Recompressing
- **Context:** `RESEARCH.md` §3 and `IMPLEMENTATION_PLAN.md` Phase 2 state that `stats` works on any `.nzip` file without recompressing, while `FILE_FORMAT.md` §1.1 defines a fixed 28-byte header containing `orig_size`, `block_size`, `block_count`, `orig_crc32`, `algo`, `flags`.
- **Decision:** Keep `FILE_FORMAT.md` v1's 28-byte fixed header unchanged. `stats <.nzip>` computes `originalSize`, `compressedSize` (actual file size on disk), `spaceSaved`, `percentSaved`, `ratio`, `bitsPerByte`, `algo`, `blocks`, and `storedFallback` (`flags & 0x01`) directly from the `.nzip` header and file size. Operation timing (`durationMs`, `throughputMBps`) is additionally recorded in `history.jsonl`.

## D5. Stored-Mode Fallback Flag (`flags` bit 0) vs `algo`
- **Context:** `FILE_FORMAT.md` §1.1–1.2 specifies `algo` (`0` stored, `1` huffman, `2` lz77h, `3` adaptive) and `flags` bit 0 ("All blocks stored (no compression benefit)").
- **Decision:** When the user requests `huffman` (or `lz77h`/`auto`) and every block falls back to `STORED` (type 0) because packed size >= raw size, set `flags` bit 0 (`0x01`) while preserving the requested `algo` byte (or `0` when `stored` was explicitly chosen). Readers and the UI check `flags & 0x01` (or `algo == 0`) to detect stored mode and display the fallback notice.

## D6. Empty File Container Layout and Header Validation
- **Context:** `RESEARCH.md` §4.4 describes an empty file as "Header only, `orig_size = 0`, no payload", while `FILE_FORMAT.md` §1 & §3 include a 4-byte `NZED` footer and §8 checks `block_count * block_size` consistency.
- **Decision:** An empty file (`orig_size = 0`) has `block_count = 0`, zero blocks, and still writes the 4-byte `NZED` footer after `header_crc32` (36 bytes total without optional metadata). In `FILE_FORMAT.md` §8 step 4: when `orig_size == 0`, require `block_count == 0`; when `orig_size > 0`, require `block_size >= 1` and `block_count == ceil(orig_size / block_size)`.

## D7. Block-Level Integrity and `DATA_CORRUPT`
- **Context:** `ARCHITECTURE.md` §9 describes error 2004 (`DATA_CORRUPT`) as "Block CRC or decode failure", whereas `FILE_FORMAT.md` §2 defines a 9-byte `BlockHeader` (`type`, `raw_len`, `payload_len`) with whole-file `orig_crc32` in the fixed header and no per-block CRC field.
- **Decision:** Follow `FILE_FORMAT.md` §2 verbatim (no per-block CRC in v1). Payload corruption is detected via Huffman/Kraft/length validation and whole-file `orig_crc32` verification, mapping failures to `DATA_CORRUPT` (2004), and early EOF / missing `NZED` footer to `TRUNCATED` (2005).

## D8. Deterministic Tree Tie-Breaking vs Canonical Codes
- **Context:** `RESEARCH.md` §3 notes that `AAAAABBBBCCCDDE` can produce tree codes `A:11, B:10, C:00, D:011, E:010`, whereas `FILE_FORMAT.md` §4 assigns canonical codes `A:00, B:01, C:10, D:110, E:111` for the same lengths `(2, 2, 2, 3, 3)`.
- **Decision:** Follow `RESEARCH.md` §4.2: the deterministic Huffman tree builder (tie-breaking by frequency, then minimum symbol in subtree, then creation order) determines optimal code lengths and visualization merge steps, while `CanonicalCoder` assigns canonical MSB-first codes from those lengths for actual encoding/decoding.

## D9. Single-Symbol Encoding in Phase 1 vs Phase 2
- **Context:** `FILE_FORMAT.md` §2.3 requires at least 2 symbols for a Huffman block (1-symbol inputs use block type 2), while Phase 1 tests in-memory `encode`/`decode` on single-symbol buffers before `Container` exists.
- **Decision:** In Phase 1's in-memory `CanonicalCoder` / temporary wrapper, a single distinct symbol is assigned length 1 (code `0`) or handled via explicit symbol+count in the temporary wrapper; in Phase 2, `Container` always uses block type 2 (`Single-symbol block`) for 1-symbol blocks and enforces ≥2 symbols for type 1 Huffman blocks.

## D10. Decompression Bomb Default Limit (`SIZE_LIMIT`)
- **Context:** `ARCHITECTURE.md` §9 and `SECURITY.md` require rejecting crafted headers whose `orig_size` exceeds configured limits without allocating.
- **Decision:** `DecompressOptions` includes `max_output_bytes` (default `4 GiB` for CLI, configurable via API/CLI/tests) and `max_block_bytes` (default `64 MiB`). Header validation checks these limits before allocating any block or output buffer.

## D11. Cancellation Error Code (`CANCELLED = 4003`)
- **Context:** `IMPLEMENTATION_PLAN.md` Phase 3 adds a cancellation token in the facade and `API.md` includes job state `cancelled`, while `ARCHITECTURE.md` §9 lists `4001` and `4002`.
- **Decision:** Add `ErrorCode::Cancelled = 4003` (`"CANCELLED"`) to `errors.hpp` so aborted streaming operations clean up temp files and report cancellation cleanly.
