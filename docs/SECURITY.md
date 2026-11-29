# NanoZip: Security Notes

NanoZip parses untrusted files and accepts uploads, so security is a design requirement, not an afterthought.

## 1. Threat model

| Threat | Example | Mitigation |
|---|---|---|
| Malformed `.nzip` | Crafted header, bad Huffman table | Validation order in `FILE_FORMAT.md` §8, Kraft check, bounds checks |
| Decompression bomb | Tiny file declaring 10 TB output | Hard cap on `orig_size`, ratio sanity check, stream to disk, abort on overrun |
| Path traversal in archives | Entry named `../../.ssh/authorized_keys` | Reject absolute paths, `..`, drive letters, symlink escapes; extract under a chosen root only |
| Oversized upload | 50 GB request | Streaming limit, 413 response, temp quota |
| Resource exhaustion | Many parallel jobs | Job cap, rate limit, per-job timeout |
| XSS via filenames | `<img onerror=…>.txt` | Escape on render, `textContent` not `innerHTML`, CSP |
| CSRF / drive-by | Another site posts to localhost | Same-origin only, check `Origin`/`Host`, per-session token on state-changing calls |
| LAN exposure | Server reachable by others | Bind to `127.0.0.1` by default; `--host` explicit opt-in with warning |
| Temp-file leaks | Uploaded data left on disk | Per-job dirs, TTL cleanup, startup sweep, `0700` permissions |
| Weak crypto | Home-made cipher | Use libsodium only; no custom primitives |
| Information leaks | Stack traces in responses | Typed errors, generic 500, details only in logs |

## 2. Secure coding rules

1. Never allocate based on an unchecked field: compare to limits first.
2. Use `std::vector`, `std::string`, `std::span`-like views; no manual buffers.
3. Check every integer addition/multiplication that sizes memory for overflow.
4. Write outputs to a temp file in the target directory, then rename atomically; delete on failure.
5. Sanitize filenames stored in metadata: strip path separators and control characters, limit length.
6. Compile with warnings as errors in CI, and run ASan/UBSan/TSan builds.
7. Zeroize passwords and keys after use (`sodium_memzero`).
8. Do not log file contents or passwords.

## 3. HTTP hardening

| Header / control | Value |
|---|---|
| `Content-Security-Policy` | `default-src 'self'; img-src 'self' data:; style-src 'self'; script-src 'self'` |
| `X-Content-Type-Options` | `nosniff` |
| `X-Frame-Options` | `DENY` |
| `Referrer-Policy` | `no-referrer` |
| `Cache-Control` | `no-store` on API and downloads |
| Download header | `Content-Disposition: attachment; filename*=UTF-8''…` with sanitized name |

Static file serving must resolve paths and refuse anything outside `web/`.

## 4. Encryption notes (Phase 7)

- KDF: Argon2id (libsodium presets `INTERACTIVE` default, `MODERATE` option).
- Cipher: XChaCha20-Poly1305 via secretstream; random salt and header per file.
- Compress **before** encrypting (encrypted data does not compress).
- Be aware that compression + encryption can leak information through output size in some attack settings; document this limitation for users.
- Passwords travel only over localhost by default. If `--host` exposes the server, warn that traffic is plain HTTP.

## 5. Privacy

- Files stay on the user's machine; no telemetry, no external requests, no CDN fonts or scripts.
- History stores names and sizes only, never content. A "disable history" option exists.

## 6. Pre-release checklist

- [x] Fuzzing run completed with no findings (`tests/fuzz/test_container_fuzz.cpp`, ASan/UBSan).
- [x] Archive traversal tests pass (`tests/unit/test_archive.cpp`).
- [x] Bomb test: crafted file declaring fake huge `orig_size` is rejected immediately via `SIZE_LIMIT`.
- [x] CSP active and no inline scripts in `web/`.
- [x] Server binds to loopback (`127.0.0.1`) by default.
- [x] Reserved ports 5000/7000 rejected (`PORT_RESERVED`).
- [x] No sensitive data in logs (`sodium_memzero` via `secure_zero`).
- [x] Dependencies pinned and documented in `third_party/` (`cpp-httplib`, `nlohmann/json`, `Catch2`) + `libsodium`.
