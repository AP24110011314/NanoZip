# NanoZip: REST API (v1)

Base URL: `http://127.0.0.1:8080/api/v1` (default port **8080**; never 5000 or 7000).
Content type is JSON unless noted. Uploads use `multipart/form-data`.

## 1. Conventions

- Every response: `Content-Type: application/json` except downloads and SSE.
- Errors share one shape:

```json
{ "error": { "code": 2004, "name": "DATA_CORRUPT", "message": "Block 3 CRC mismatch", "hint": "The file may be damaged." } }
```

- HTTP status mapping: 400 bad input, 404 not found, 409 job state conflict, 413 too large, 422 invalid/corrupt `.nzip`, 429 rate limited, 500 internal.
- Job ids are random 128-bit hex strings.

## 2. Endpoints

| Method | Path | Purpose |
|---|---|---|
| GET | `/health` | Liveness, version, port |
| POST | `/analyze` | Frequencies, entropy, codes, tree (no compression) |
| POST | `/estimate` | Predicted compressed size without writing a file |
| POST | `/compress` | Start a compress job |
| POST | `/decompress` | Start a decompress job |
| POST | `/verify` | Integrity check of a `.nzip` |
| POST | `/archive` | Create `.nzar` from many files |
| POST | `/archive/list` | List entries of a `.nzar` |
| POST | `/archive/extract` | Extract all or selected entries |
| GET | `/jobs/{id}` | Job status and stats |
| GET | `/jobs/{id}/events` | SSE progress stream |
| GET | `/jobs/{id}/download` | Download result file |
| DELETE | `/jobs/{id}` | Cancel and clean up |
| GET | `/history` | List past operations |
| DELETE | `/history/{id}` | Remove one entry |
| DELETE | `/history` | Clear history |
| POST | `/bench` | Run benchmark on an upload |
| GET | `/bench/corpus` | Run benchmark on built-in sample files |
| POST | `/hexview` | First N bytes of a `.nzip` annotated by field |
| GET | `/config` | Non-secret limits (max upload, block size) |

## 3. Details

### GET `/health`
```json
{ "status": "ok", "app": "NanoZip", "version": "1.0.0", "port": 8080 }
```

### POST `/analyze`
Form: `file` (or `text` string). Optional `limit` (max symbols returned, default 256).
```json
{
  "size": 15,
  "unique": 5,
  "entropy": 2.149,
  "avgCodeLength": 2.2,
  "efficiency": 0.977,
  "frequencies": [ { "byte": 65, "char": "A", "count": 5 } ],
  "codes": [ { "byte": 65, "char": "A", "length": 2, "code": "00", "bits": 10 } ],
  "tree": { "weight": 15, "left": { }, "right": { } },
  "steps": [ { "merge": [ { "sym": 69, "w": 1 }, { "sym": 68, "w": 2 } ], "result": 3 } ]
}
```
`steps` drives the animated tree builder. `tree` is the final structure. Non-printable bytes have `char` as a label such as `0x0A (LF)`.

### POST `/estimate`
Form: `file`, `algo` optional. Response: `{ "estimatedSize": 600, "estimatedSavedPercent": 40.0, "willUseStored": false }`.

### POST `/compress`
Form fields:

| Field | Type | Default | Notes |
|---|---|---|---|
| `file` | file | required | One file, or use `/archive` |
| `algo` | string | `auto` | `huffman`, `lz77h`, `auto`, `stored` |
| `blockKB` | int | 1024 | 64–16384 |
| `rle` | bool | false | |
| `password` | string | none | Enables encryption |

Response `202 Accepted`:
```json
{ "jobId": "9f3c…", "state": "queued", "events": "/api/v1/jobs/9f3c…/events" }
```

### POST `/decompress`
Form: `file` (`.nzip`), optional `password`. Same 202 response.

### GET `/jobs/{id}`
```json
{
  "jobId": "9f3c…", "type": "compress", "state": "done", "progress": 100,
  "stats": {
    "originalSize": 1000, "compressedSize": 600, "spaceSaved": 400,
    "percentSaved": 40.0, "ratio": 1.67, "bitsPerByte": 4.8,
    "algo": "huffman", "blocks": 1, "entropy": 4.71, "durationMs": 12, "throughputMBps": 80.0
  },
  "download": "/api/v1/jobs/9f3c…/download",
  "error": null
}
```
States: `queued`, `running`, `done`, `failed`, `cancelled`.

### GET `/jobs/{id}/events` (SSE)
```
event: progress
data: {"progress":42,"stage":"encoding"}

event: done
data: {"state":"done"}
```
Stages: `analyzing`, `building-tree`, `encoding`, `writing`, `verifying`.

### POST `/verify`
Form: `file`, optional `password` (for encrypted `.nzip` files). Response: `{ "valid": true, "originalSize": 1000, "compressedSize": 600, "blocks": 1, "crc": "a1b2c3d4", "sha256": "…" }` or an error object with code 2003/2004/2005/3002 (`BAD_PASSWORD`).

### GET `/history`
Query: `limit` (default 50), `offset`.
```json
{ "items": [ { "id": "…", "time": "2026-11-29T10:15:00Z", "op": "compress", "name": "notes.txt",
               "originalSize": 1000, "compressedSize": 600, "percentSaved": 40.0, "algo": "huffman" } ],
  "total": 1 }
```

### POST `/bench`
Form: `file`. Runs NanoZip modes and any installed `gzip`, `zip`, `bzip2`, `xz`.
```json
{ "results": [ { "tool": "nanozip-huffman", "size": 600, "compressMs": 12, "decompressMs": 8 },
               { "tool": "gzip -9", "size": 520, "compressMs": 20, "decompressMs": 6 } ],
  "skipped": [ "xz (not installed)" ] }
```

## 4. Limits and protections

| Item | Default |
|---|---|
| Max upload | 512 MB (configurable) |
| Max concurrent jobs | 4 |
| Max request rate | 30 requests/min per client IP |
| Job TTL after completion | 30 min |
| Allowed hosts (CORS) | same-origin only |

## 5. Static files

`GET /` serves `web/index.html`. Other pages: `/analyze`, `/history`, `/benchmark`, `/learn`. Static assets under `/assets`, `/css`, `/js`.

## 6. Contract tests

Each endpoint has at least one test in `tests/integration/api_*.cpp` covering success, bad input, and size-limit errors.
