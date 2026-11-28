#!/usr/bin/env bash
set -euo pipefail

BIN="${1:-./build/nanozip}"
TMP_DIR="$(mktemp -d /tmp/nanozip_gate3.XXXXXX)"
trap 'rm -rf "$TMP_DIR"' EXIT

echo "CPU cores: $(sysctl -n hw.ncpu)"
echo "Generating 500 MiB compressible text corpus in $TMP_DIR/sample_500MB.txt..."
python3 - "$TMP_DIR/sample_500MB.txt" <<'PY'
import sys
chunk = (
    b"NanoZip lossless compression benchmark line with realistic English frequency skew "
    b"and canonical Huffman coding 0123456789 ABCDEFGHIJKLMNOPQRSTUVWXYZ.\n"
)
block = (chunk * ((1024 * 1024) // len(chunk) + 1))[:1024 * 1024]
with open(sys.argv[1], "wb") as f:
    for _ in range(500):
        f.write(block)
PY

echo "--- Compress with --threads 1 ---"
/usr/bin/time -l "$BIN" compress "$TMP_DIR/sample_500MB.txt" -o "$TMP_DIR/out_t1.nzip" --threads 1 2>&1 | grep -E "Compressed|Duration|real|maximum resident"

echo "--- Compress with --threads 4 ---"
/usr/bin/time -l "$BIN" compress "$TMP_DIR/sample_500MB.txt" -o "$TMP_DIR/out_t4.nzip" --threads 4 2>&1 | grep -E "Compressed|Duration|real|maximum resident"

echo "--- Compress with --threads 8 ---"
/usr/bin/time -l "$BIN" compress "$TMP_DIR/sample_500MB.txt" -o "$TMP_DIR/out_t8.nzip" --threads 8 2>&1 | grep -E "Compressed|Duration|real|maximum resident"

cmp -s "$TMP_DIR/out_t1.nzip" "$TMP_DIR/out_t4.nzip"
cmp -s "$TMP_DIR/out_t1.nzip" "$TMP_DIR/out_t8.nzip"
echo "Byte-identical .nzip verified across threads 1, 4, 8."

echo "--- Decompress with --threads 4 ---"
/usr/bin/time -l "$BIN" decompress "$TMP_DIR/out_t4.nzip" -o "$TMP_DIR/restored.txt" --threads 4 2>&1 | grep -E "Decompressed|Duration|real|maximum resident"

cmp -s "$TMP_DIR/sample_500MB.txt" "$TMP_DIR/restored.txt"
echo "Decompressed 500 MiB file matches original byte-for-byte."
