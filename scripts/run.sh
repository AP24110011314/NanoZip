#!/usr/bin/env bash
set -euo pipefail

PORT="${NANOZIP_PORT:-8080}"
if [[ "$PORT" == "5000" || "$PORT" == "7000" ]]; then
    echo "Error: Port $PORT is reserved by macOS AirPlay Receiver. Use 8080 or another port." >&2
    exit 1
fi

if [[ ! -x ./build/nanozip ]]; then
    ./scripts/build.sh default
fi

exec ./build/nanozip serve --port "$PORT" "$@"
