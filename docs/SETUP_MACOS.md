# NanoZip: macOS Setup and Run Guide

Works on Apple Silicon and Intel Macs.

## 1. Why not port 5000 (or 7000)?

Since macOS Monterey, the **AirPlay Receiver** service listens on ports **5000** and **7000**. A server trying to use them fails with "address already in use" or silently conflicts. NanoZip therefore:

- defaults to **8080**,
- refuses 5000/7000 with a clear message,
- if the chosen port is busy, tries the next free port and prints the real URL.

You do not need to turn off AirPlay Receiver.

## 2. Prerequisites

```bash
# Compiler toolchain (clang, make, git)
xcode-select --install

# Homebrew (skip if installed): https://brew.sh
brew install cmake ninja
brew install libsodium        # only needed for Phase 7 encryption
brew install pkg-config       # helps CMake find libsodium
```

Verify:

```bash
clang++ --version      # Apple clang 15 or newer recommended (C++17)
cmake --version        # 3.20 or newer
```

## 3. Get the project and build

```bash
cd NanoZip
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Debug build with sanitizers:

```bash
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DNANOZIP_SANITIZE=ON
cmake --build build-asan && ctest --test-dir build-asan
```

## 4. Run

```bash
# CLI
./build/nanozip compress notes.txt -o notes.nzip
./build/nanozip decompress notes.nzip -o notes_restored.txt
./build/nanozip stats notes.nzip
./build/nanozip codes notes.txt

# Interactive menu
./build/nanozip

# Website (localhost only — recommended default)
./build/nanozip serve                 # http://127.0.0.1:8080
./build/nanozip serve --port 8090     # custom port
NANOZIP_PORT=8090 ./build/nanozip serve

# Real-device phone/tablet testing on the same Wi-Fi (explicit opt-in)
ipconfig getifaddr en0                # find your Mac's LAN IP (e.g. 192.168.1.42)
./build/nanozip serve --host 0.0.0.0 --port 8080
# Open http://<mac-lan-ip>:8080 on your phone, then Ctrl+C and switch back to 127.0.0.1
```

> **Security note (`docs/SECURITY.md`)**: Default binding is strictly `127.0.0.1`. Passing `--host 0.0.0.0` exposes plain HTTP to everyone on your LAN — keep sensitive files and passwords off shared Wi-Fi and stop the LAN server immediately after testing. Never use ports `5000` or `7000`.

Open `http://localhost:8080` in Safari or Chrome.

## 5. Checking ports

```bash
lsof -nP -iTCP:8080 -sTCP:LISTEN      # who is using 8080?
lsof -nP -iTCP -sTCP:LISTEN | grep -E ':(5000|7000)'   # see AirPlay's ports
```

`scripts/check_port.sh <port>` wraps this and exits non-zero if the port is taken or reserved.

## 6. Data locations

| Path | Contents |
|---|---|
| `~/.nanozip/history.jsonl` | History |
| `~/.nanozip/tmp/` | Job temp files (auto-cleaned) |
| `~/.nanozip/config.toml` | Optional config (flags and env vars override) |

Reset everything: `rm -rf ~/.nanozip`.

## 7. Comparison tools for the benchmark

`gzip`, `zip`, `bzip2` ship with macOS. For xz: `brew install xz`. Missing tools are skipped, not errors.

## 8. Troubleshooting

| Problem | Fix |
|---|---|
| `xcrun: error: invalid active developer path` | `xcode-select --install` |
| CMake cannot find libsodium | `brew install libsodium pkg-config`; on Apple Silicon Homebrew lives in `/opt/homebrew`, add `-DCMAKE_PREFIX_PATH=/opt/homebrew` |
| `Address already in use` | Another process owns the port; use `--port` or let NanoZip auto-pick |
| Browser shows "can't connect" | Server binds `127.0.0.1`; use `localhost` or `127.0.0.1` on the same Mac |
| Upload rejected (413) | Raise `--max-upload` |
| Slow Debug build | Use the Release build for benchmarks |
| Gatekeeper blocks the binary after copying | `xattr -d com.apple.quarantine ./nanozip` |

## 9. Handy shortcuts (`Makefile` wrappers)

```bash
make build     # cmake configure + build
make test      # run all tests
make run       # start web server on 8080
make demo      # scripted end-to-end demo
make clean
```
