# NanoZip: Testing Strategy

## 1. Test layers

| Layer | Tool | Scope |
|---|---|---|
| Unit | Catch2 | Analyzer, builder, canonical coder, BitIO, CRC, stats formulas |
| Property | Catch2 generators / seeded loops | Random buffers round-trip |
| Integration | Catch2 + temp dirs | Facade, container, archive, CLI via process spawn |
| API | Catch2 + httplib client | Every endpoint in `API.md` on an ephemeral port |
| Fuzz | libFuzzer (clang) or mutation script | Container reader, archive reader |
| Sanitizers | ASan, UBSan, TSan | All test builds |
| Performance | `bench/` runner | Ratio, MB/s, memory |
| Manual / UI | Checklist | Browser flows |

## 2. Test corpus (`tests/data/`)

| File | Purpose |
|---|---|
| `empty.bin` | 0 bytes |
| `one_byte.bin` | 1 byte |
| `same_byte_1MB.bin` | Single-symbol block |
| `two_symbols.bin` | Minimal tree |
| `brief_example.txt` | `AAAAABBBBCCCDDE` (expected lengths 2,2,2,3,3; 33 bits) |
| `all_bytes.bin` | Every value 0–255, repeated |
| `english.txt` | Typical text (expect ~40%+ saving) |
| `utf8_multilang.txt` | Multibyte characters |
| `source_code.cpp` | Code-like text |
| `random_1MB.bin` | Incompressible; expects stored fallback |
| `already_compressed.jpg` / `.zip` | Near-zero gain |
| `skewed_fibonacci.bin` | Forces long codes; tests length limit |
| `binary_exe` | Mixed content |
| `large_100MB` (generated, not committed) | Streaming and memory |
| `tree_of_files/` | Archive tests (nested, unicode, spaces) |

## 3. Must-pass functional cases

1. Round trip is byte-identical for every corpus file, every algorithm, all block sizes (64 KiB, 1 MiB, 16 MiB), thread counts 1/2/8.
2. Output is deterministic: two runs give identical bytes.
3. Stats: `saved = orig − comp`, `percent`, `ratio` match hand computations (1000→600 gives 400, 40%, 1.67).
4. Stored fallback triggers on random data; result never exceeds `orig + container overhead`.
5. Decoder rejects tables that violate Kraft equality.
6. Menu choices 1–8 behave per spec; invalid input does not crash.

## 4. Error-handling matrix

| Scenario | Expected result |
|---|---|
| Input path missing | `FILE_NOT_FOUND`, exit code non-zero, readable message |
| Input is a directory in single-file mode | Clear message or auto-archive |
| Empty file | Success, tiny `.nzip`, restores to 0 bytes |
| Random file given to `decompress` | `BAD_MAGIC` |
| Valid magic, flipped header byte | `HEADER_CORRUPT` |
| Flipped payload byte | `DATA_CORRUPT` (CRC) |
| File cut in half | `TRUNCATED` |
| `version = 99` | `UNSUPPORTED_VERSION` |
| Huge declared `orig_size` | `SIZE_LIMIT` without allocating |
| Output dir not writable / disk full | `WRITE_ERROR`; partial output removed |
| Wrong password | `BAD_PASSWORD` |
| Requested port 5000 or 7000 | `PORT_RESERVED` |
| Upload over limit | HTTP 413, `UPLOAD_TOO_LARGE` |

## 5. Fuzzing plan

- Seed corpus: valid `.nzip` and `.nzar` files from the test corpus.
- Targets: `read_container(bytes)`, `read_archive(bytes)`.
- Pass criteria: no crashes, hangs, leaks, or allocations above the configured cap, run for at least 30 minutes per target before release.
- Quick alternative (no libFuzzer): script that flips random bits/bytes and truncates files 10,000 times, asserting the reader returns an error or valid output.

## 6. Concurrency tests

- Run compress/decompress on 4 files simultaneously via the server.
- TSan run: no data races in job manager and thread pool.
- Cancel at random moments; verify temp files removed and server stays healthy.

## 7. Performance targets (track, do not hard-fail)

| Metric | Target on a modern MacBook |
|---|---|
| Compress, 100 MB text | ≤ 3 s single thread, faster with threads |
| Decompress, 100 MB | ≤ 2 s |
| Peak memory | ≤ ~3× (block size × threads) + tables |
| Startup of server | < 200 ms |

Record results in `bench/results.md` per release.

## 8. API contract tests

For each endpoint: happy path, missing field (400), oversized (413), unknown id (404), invalid `.nzip` (422). SSE test reads events until `done`.

## 9. Manual UI checklist

Mirror `FRONTEND.md` §12, plus:
- [ ] Safari, Chrome and Firefox on macOS.
- [ ] 1 byte, 1 KB, 50 MB, and a random file all show sensible messages.
- [ ] Refresh during a job: page can reconnect to the job id.
- [ ] Network tab shows requests only to the chosen port.
- [ ] Filenames containing `<script>` or quotes are displayed safely.
- [ ] **Dark-mode zero-flash test (Chrome DevTools)**:
  1. Switch theme to Dark (`Dark mode` button -> `localStorage["nanozip-theme"] === "dark"`).
  2. Open DevTools -> Network: enable **Disable cache** and select throttling **Slow 3G**.
  3. Open DevTools -> Performance and start recording, then click through all five nav tabs (`/`, `/analyze`, `/history`, `/benchmark`, `/learn`) and reload (`Cmd+R`).
  4. Verify in captured frames that `html`/`body` paint directly on `#000000` with zero white/light frame before styles load (`theme-init.js` sets `data-theme="dark"` + `no-transitions` synchronously before `<link rel="stylesheet">`).
  5. Record a scroll trace over frosted cards + aurora background and verify smooth ~60 fps frame pacing without long paint/composite stalls.
- **Automated CSP & theme-init guard**: run `python3 scripts/check_ui.py` to assert `viewport-fit=cover`, sync `<script src="/js/theme-init.js"></script>` order, `<meta name="color-scheme">`, strict CSP compliance (no inline scripts/styles/handlers, no external CDNs), and CSS fallback/reduced-motion blocks across all HTML/CSS/JS files.
- **Responsive Viewport Matrix** (verified across `320x568`, `375x667`, `390x844`, `430x932`, `768x1024`, `1024x768`, `1440x900` in Light & Dark themes on `/`, `/analyze`, `/history`, `/benchmark`, `/learn`):
  - [x] `document.documentElement.scrollWidth <= window.innerWidth` at every viewport (0 horizontal page overflow).
  - [x] Every clickable control meets `>= 44x44` CSS px tap target size.
  - [x] Mobile drawer `< 768px` opens/closes via menu button, nav link, backdrop tap, and `Escape` with focus return & scroll lock.
  - [x] Touch compression round-trip (`POST /api/v1/compress` -> download -> `decompress`) succeeds and tree pinch/pan works.
  - [ ] **Real device manual check** (to run on physical Wi-Fi via `--host 0.0.0.0 --port 8080`):
    - [ ] iPhone Safari: `env(safe-area-inset-*)` notch/home-bar clearance, 16px inputs prevent focus zoom, pinch/pan on Huffman Tree.
    - [ ] Android Chrome: tap file upload, swipe dismiss on toasts/bottom-sheet modal, responsive Benchmark charts/tables.
    - [ ] iPad: `768x1024` portrait & `1024x768` landscape transitions between mobile sheet and desktop nav.

## 10. CI gates

A pull request passes only if: build warnings = 0, unit/integration/API tests pass, ASan+UBSan pass, formatting check passes.

## 11. Definition of "tested"

A feature is done when it has at least one unit test, one integration test covering its error path, and an entry in the manual checklist if it has UI.
