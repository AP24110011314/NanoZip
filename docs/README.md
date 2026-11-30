# NanoZip

> Lossless file compression built on Huffman Coding: a C++17 core engine, a command-line tool, and a web app, all under one name.

NanoZip compresses any file (not just text) into a compact `.nzip` container and restores it byte-for-byte. A local web interface lets you drag and drop files, watch the Huffman tree being built, and compare results against gzip/zip.

## Status

All implementation phases (Phases 0–8) are complete. Release (`-O3` + LTO) and ASan/UBSan test suites, `scripts/demo.sh`, CI workflow (`.github/workflows/ci.yml`), and full corpus benchmarks (`bench/results.md`) are passing. See `docs/IMPLEMENTATION_PLAN.md`, `docs/REPORT_GUIDE.md`, and `docs/DECISIONS.md`.

## Key facts

| Item | Value |
|---|---|
| Language (core + server) | C++17 |
| Build system | CMake |
| Web server | cpp-httplib (single header) serving a static site + REST API |
| Frontend | Vanilla HTML / CSS / JavaScript (no build step) |
| Default web port | **8080** (configurable). Never 5000 or 7000, which macOS uses for AirPlay Receiver |
| Compressed extension | `.nzip` (single file), `.nzar` (multi-file archive) |
| Platforms | macOS (primary), Linux, Windows via WSL |

## Documentation map

| File | Read it for |
|---|---|
| `docs/PROJECT_OVERVIEW.md` | Goals, scope, users, success criteria |
| `docs/RESEARCH.md` | Algorithm research, corrections to the brief, comparisons |
| `docs/FEATURES.md` | Every feature (original + new), priorities, phase mapping |
| `docs/ARCHITECTURE.md` | Modules, data flow, folder layout, tech choices |
| `docs/FILE_FORMAT.md` | Exact binary spec of `.nzip` and `.nzar` |
| `docs/API.md` | REST endpoints, JSON shapes, error codes |
| `docs/FRONTEND.md` | Website pages, UX, tree visualizer, branding |
| `docs/IMPLEMENTATION_PLAN.md` | Phase-by-phase build plan with tasks and acceptance checks |
| `docs/TESTING.md` | Test strategy, edge cases, benchmarks |
| `docs/SETUP_MACOS.md` | Toolchain install, build, run, port notes |
| `docs/DEPLOY_AWS_EC2.md` | AWS EC2 Docker Compose, Caddy HTTPS, and ECS deployment guide |
| `docs/SECURITY.md` | Threat model and hardening checklist |
| `docs/REPORT_GUIDE.md` | Report outline, demo script, viva questions |

## Planned CLI (summary)

```
nanozip compress   <input|dir> [-o out] [--algo huffman|lz77h|auto|stored] [--password PW]
nanozip decompress <input.nzip> [-o out] [--password PW]
nanozip stats      <input.nzip | input>
nanozip codes      <input> [--format table|json|csv]
nanozip tree       <input>
nanozip verify     <input.nzip> [--password PW]
nanozip list       <archive.nzar>
nanozip extract    <archive.nzar> [-o dest_dir]
nanozip adaptive   <input>
nanozip serve      [--port 8080]
nanozip bench      <path>
```
