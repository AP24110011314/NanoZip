export function formatBytes(bytes) {
  const n = Number(bytes) || 0;
  const units = ["B", "KiB", "MiB", "GiB"];
  let val = Math.abs(n);
  let idx = 0;
  while (val >= 1024 && idx < units.length - 1) {
    val /= 1024;
    idx += 1;
  }
  const sign = n < 0 ? "-" : "";
  if (idx === 0) return `${sign}${Math.trunc(val)} B`;
  return `${sign}${val.toFixed(2)} ${units[idx]}`;
}

export function formatPercent(pct) {
  return `${(Number(pct) || 0).toFixed(2)}%`;
}

export function formatRatio(ratio) {
  return `${(Number(ratio) || 0).toFixed(2)}x`;
}

export function formatDuration(ms) {
  const v = Number(ms) || 0;
  if (v < 1000) return `${v.toFixed(1)} ms`;
  return `${(v / 1000).toFixed(2)} s`;
}
