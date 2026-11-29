# NanoZip: Report, Demo and Viva Guide

## 1. Suggested report outline

1. **Title page:** NanoZip, course, student name, registration number, date.
2. **Abstract** (150 words): problem, approach, results.
3. **Introduction:** storage and transfer cost, lossless vs lossy, project goals.
4. **Background:** entropy, prefix codes, Huffman Coding, canonical codes.
5. **Problem statement and objectives.**
6. **System design:** architecture diagram (`ARCHITECTURE.md`), modules, data structures table, file format.
7. **Algorithms:** pseudocode for frequency count, tree build, code generation, encode, decode; complexity table.
8. **Implementation:** technology choices, phases, key challenges (bit packing, edge cases, header overhead).
9. **Features:** brief features + extensions (web UI, archives, integrity, encryption, visualization).
10. **Testing and results:** corpus, correctness tests, error handling matrix, benchmark charts versus gzip/zip/bzip2/xz.
11. **Limitations:** tiny files grow, random data, order-0 model limits.
12. **Future work:** adaptive coding, ANS, WASM, GUI app.
13. **Conclusion.**
14. **References** (see `RESEARCH.md` §10).
15. **Appendix:** CLI usage, screenshots, sample outputs.

## 2. Data structures and complexity table (copy into report)

| Structure | Use |
|---|---|
| Array `uint64_t[256]` | Byte frequencies |
| Min priority queue | Pick two smallest nodes |
| Binary tree | Huffman tree |
| Array of code lengths | Canonical code and header |
| Lookup table | Fast decode |
| `vector<uint8_t>` | Packed bit buffer |
| Hash/ordered map | Job table, history index |

| Operation | Time |
|---|---|
| Count frequencies | O(n) |
| Build tree | O(k log k), k ≤ 256 |
| Assign codes | O(k) |
| Encode / decode | O(n) |

## 3. Results to include

- Table: file type, original, NanoZip, gzip, percent saved, ratio (see `bench/results.md`).
- Chart: compress/decompress throughput (`bench/results.md`).
- Screenshot set: home result card, Huffman Lab tree, history, benchmark.
- Worked example with `AAAAABBBBCCCDDE`: frequencies, tree, canonical codes, 33 bits vs 120 bits, and the note that the container makes such a tiny file grow.

## 4. Live demo script (about 8 minutes)

Automated CLI companion: run `./scripts/demo.sh` (or `make demo`). Interactive web demo steps:

1. Start the server: `./build/nanozip serve`, open `http://localhost:8080` (port 8080, not 5000).
2. Drop `english.txt`; show progress, stats tiles, download the `.nzip`.
3. In a terminal: `nanozip decompress` the download, then `diff` against the original (no output = identical).
4. Open Huffman Lab with `AAAAABBBBCCCDDE`: step the tree builder, show codes and entropy.
5. Drop `random_1MB.bin`: show the "stored mode" notice and explain why.
6. Corrupt a byte in a `.nzip` and decompress: show `DATA_CORRUPT`.
7. Compress a folder into `.nzar`, list contents, extract, `diff -r`.
8. Benchmark page: NanoZip vs gzip; discuss why gzip wins (LZ77 + Huffman) and show `lz77h` closing the gap.
9. Show the CLI menu with options 1–8.

## 5. Likely viva questions and short answers

| Question | Answer |
|---|---|
| Why does Huffman give shorter codes to frequent symbols? | It minimizes expected code length; merging the two rarest nodes first pushes rare symbols deeper. |
| Is Huffman optimal? | Yes among prefix codes with integer-length codes for known symbol frequencies. |
| Why a priority queue? | Repeatedly extracting the two minimum weights in O(log k). |
| What if all bytes occur equally often? | Codes are about 8 bits; no gain. |
| Why canonical codes? | Store only lengths, deterministic and faster to decode. |
| Why store bytes, not "0"/"1" text? | Text bits are 8× bigger; defeats compression. |
| How do you handle the last partial byte? | Header stores the exact bit count. |
| What about a file with one distinct byte? | Special block type: symbol + length, zero bits. |
| Why can small files grow? | Header and table overhead exceed savings; NanoZip falls back to stored mode. |
| How do you detect corruption? | CRC-32 on header and data plus Kraft check on tables. |
| Why does gzip beat plain Huffman? | It also removes repeated phrases with LZ77 before Huffman coding. |
| How is this lossless? | Decoder reproduces every byte; CRC proves equality. |
| Why port 8080 not 5000? | macOS AirPlay Receiver occupies 5000 and 7000. |
| Time complexity of whole algorithm? | O(n + k log k); effectively O(n) for bytes. |
| Entropy vs average code length? | `H ≤ L < H + 1`; efficiency is H / L. |

## 6. Submission checklist

- [ ] Code builds from a clean clone using `SETUP_MACOS.md`.
- [ ] All tests pass; screenshot of the result.
- [ ] Report PDF with diagrams and tables above.
- [ ] Demo files (`tests/data/`) included.
- [ ] README and docs are consistent with the final behaviour.
- [ ] Name "NanoZip" used consistently in UI, CLI, files and report.
