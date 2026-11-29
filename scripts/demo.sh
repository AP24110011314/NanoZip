#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BIN="$ROOT_DIR/build/nanozip"

if [[ ! -x "$BIN" ]]; then
    "$ROOT_DIR/scripts/build.sh" default
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/nanozip_demo.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

echo "=== NanoZip End-to-End Demo ==="
echo "Binary: $BIN"
echo "Workdir: $WORK"
echo ""

echo "1) Worked example: AAAAABBBBCCCDDE (codes & ASCII tree)"
"$BIN" codes "$ROOT_DIR/tests/data/brief_example.txt" --format table
echo ""
"$BIN" tree "$ROOT_DIR/tests/data/brief_example.txt"
echo ""

echo "2) Text & code compression comparison (huffman vs lz77h vs auto)"
"$BIN" compress "$ROOT_DIR/tests/data/english.txt" -o "$WORK/eng_h.nzip" --algo huffman
"$BIN" compress "$ROOT_DIR/tests/data/english.txt" -o "$WORK/eng_lz.nzip" --algo lz77h
"$BIN" compress "$ROOT_DIR/tests/data/english.txt" -o "$WORK/eng_auto.nzip" --algo auto
"$BIN" decompress "$WORK/eng_auto.nzip" -o "$WORK/eng_restored.txt"
cmp -s "$ROOT_DIR/tests/data/english.txt" "$WORK/eng_restored.txt"
echo "Round-trip verified byte-identical (cmp exit 0)."
echo ""

echo "3) Incompressible random data -> stored-mode fallback"
python3 - <<PY
import os
with open("$WORK/random_32k.bin", "wb") as f:
    f.write(os.urandom(32768))
PY
"$BIN" compress "$WORK/random_32k.bin" -o "$WORK/random_32k.nzip" --algo auto
"$BIN" decompress "$WORK/random_32k.nzip" -o "$WORK/random_32k_restored.bin"
cmp -s "$WORK/random_32k.bin" "$WORK/random_32k_restored.bin"
echo "Random round-trip verified byte-identical."
echo ""

echo "4) Password encryption (Argon2id + XChaCha20-Poly1305)"
"$BIN" compress "$ROOT_DIR/tests/data/english.txt" -o "$WORK/secret.nzip" --algo lz77h --password "demo-secret"
if "$BIN" decompress "$WORK/secret.nzip" -o "$WORK/wrong.txt" --password "wrong" 2>/dev/null; then
    echo "ERROR: wrong password unexpectedly succeeded!" >&2
    exit 1
else
    echo "Wrong password rejected cleanly."
fi
"$BIN" decompress "$WORK/secret.nzip" -o "$WORK/secret_restored.txt" --password "demo-secret"
cmp -s "$ROOT_DIR/tests/data/english.txt" "$WORK/secret_restored.txt"
echo "Encrypted round-trip verified byte-identical."
echo ""

echo "5) Multi-file directory archive (.nzar)"
mkdir -p "$WORK/folder/sub"
cp "$ROOT_DIR/tests/data/brief_example.txt" "$WORK/folder/brief.txt"
cp "$ROOT_DIR/tests/data/english.txt" "$WORK/folder/sub/english.txt"
"$BIN" compress "$WORK/folder" -o "$WORK/folder.nzar"
"$BIN" list "$WORK/folder.nzar"
"$BIN" extract "$WORK/folder.nzar" -o "$WORK/extracted"
diff -r "$WORK/folder" "$WORK/extracted"
echo "Archive diff -r passed with 0 differences."
echo ""

echo "6) Reserved macOS port check (5000 / 7000)"
for p in 5000 7000; do
    if "$BIN" serve --port "$p" 2>/dev/null; then
        echo "ERROR: port $p was accepted!" >&2
        exit 1
    else
        echo "Reserved port $p rejected cleanly."
    fi
done
echo ""

echo "7) Educational adaptive Huffman demo"
"$BIN" adaptive "$ROOT_DIR/tests/data/english.txt"
echo ""

echo "8) Benchmark comparison vs installed system tools"
"$BIN" bench "$ROOT_DIR/src/core/container.cpp"
echo ""

echo "=== Demo complete: ALL CHECKS PASSED ==="
