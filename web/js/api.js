export class ApiError extends Error {
  constructor(status, payload) {
    const err = (payload && payload.error) || {};
    super(err.message || `Request failed (${status})`);
    this.status = status;
    this.code = err.code || status;
    this.errorName = err.name || "ERROR";
    this.hint = err.hint || "";
  }
}

async function parseResponse(res) {
  const ct = res.headers.get("content-type") || "";
  const isJson = ct.includes("application/json");
  const body = isJson ? await res.json().catch(() => null) : null;
  if (!res.ok) {
    throw new ApiError(res.status, body);
  }
  return body;
}

export async function getConfig() {
  const res = await fetch("/api/v1/config");
  return parseResponse(res);
}

export async function estimateCompression(formData) {
  const res = await fetch("/api/v1/estimate", { method: "POST", body: formData });
  return parseResponse(res);
}

export async function startCompress(formData) {
  const res = await fetch("/api/v1/compress", { method: "POST", body: formData });
  return parseResponse(res);
}

export async function startDecompress(formData) {
  const res = await fetch("/api/v1/decompress", { method: "POST", body: formData });
  return parseResponse(res);
}

export async function verifyArchive(formData) {
  const res = await fetch("/api/v1/verify", { method: "POST", body: formData });
  return parseResponse(res);
}

export async function getJob(jobId) {
  const res = await fetch(`/api/v1/jobs/${encodeURIComponent(jobId)}`);
  return parseResponse(res);
}

export async function cancelJob(jobId) {
  const res = await fetch(`/api/v1/jobs/${encodeURIComponent(jobId)}`, { method: "DELETE" });
  return parseResponse(res);
}

export async function analyzeInput(formData) {
  const res = await fetch("/api/v1/analyze", { method: "POST", body: formData });
  return parseResponse(res);
}

export async function inspectHexview(formData) {
  const res = await fetch("/api/v1/hexview", { method: "POST", body: formData });
  return parseResponse(res);
}

export async function getHistory(limit = 100, offset = 0) {
  const res = await fetch(`/api/v1/history?limit=${limit}&offset=${offset}`);
  return parseResponse(res);
}

export async function deleteHistoryEntry(id) {
  const res = await fetch(`/api/v1/history/${encodeURIComponent(id)}`, { method: "DELETE" });
  return parseResponse(res);
}

export async function clearHistory() {
  const res = await fetch("/api/v1/history", { method: "DELETE" });
  return parseResponse(res);
}

export async function runBench(formData) {
  const res = await fetch("/api/v1/bench", { method: "POST", body: formData });
  return parseResponse(res);
}

export async function runBenchCorpus() {
  const res = await fetch("/api/v1/bench/corpus");
  return parseResponse(res);
}

export async function startArchive(formData) {
  const res = await fetch("/api/v1/archive", { method: "POST", body: formData });
  return parseResponse(res);
}

export async function listArchive(formData) {
  const res = await fetch("/api/v1/archive/list", { method: "POST", body: formData });
  return parseResponse(res);
}

export async function extractArchiveEntry(formData) {
  const res = await fetch("/api/v1/archive/extract", { method: "POST", body: formData });
  if (!res.ok) {
    const body = await res.json().catch(() => null);
    throw new ApiError(res.status, body);
  }
  return res.blob();
}
