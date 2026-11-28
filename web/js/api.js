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
  const res = await fetch("/api/v1/estimate", {
    method: "POST",
    body: formData,
  });
  return parseResponse(res);
}

export async function startCompress(formData) {
  const res = await fetch("/api/v1/compress", {
    method: "POST",
    body: formData,
  });
  return parseResponse(res);
}

export async function startDecompress(formData) {
  const res = await fetch("/api/v1/decompress", {
    method: "POST",
    body: formData,
  });
  return parseResponse(res);
}

export async function verifyArchive(formData) {
  const res = await fetch("/api/v1/verify", {
    method: "POST",
    body: formData,
  });
  return parseResponse(res);
}

export async function getJob(jobId) {
  const res = await fetch(`/api/v1/jobs/${encodeURIComponent(jobId)}`);
  return parseResponse(res);
}

export async function cancelJob(jobId) {
  const res = await fetch(`/api/v1/jobs/${encodeURIComponent(jobId)}`, {
    method: "DELETE",
  });
  return parseResponse(res);
}
