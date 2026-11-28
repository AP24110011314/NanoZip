#!/usr/bin/env bash
set -euo pipefail

PORT="${1:-8080}"

if [[ "$PORT" == "5000" || "$PORT" == "7000" ]]; then
    echo "Port $PORT is reserved (macOS AirPlay Receiver)." >&2
    exit 2
fi

if command -v lsof >/dev/null 2>&1; then
    if lsof -nP -iTCP:"$PORT" -sTCP:LISTEN >/dev/null 2>&1; then
        echo "Port $PORT is already in use:" >&2
        lsof -nP -iTCP:"$PORT" -sTCP:LISTEN >&2
        exit 1
    fi
fi

echo "Port $PORT is available."
