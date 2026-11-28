import {
  ApiError,
  cancelJob,
  estimateCompression,
  getConfig,
  getJob,
  startCompress,
  startDecompress,
  verifyArchive,
} from "../api.js";
import { setupDropzone } from "../dropzone.js";
import { subscribeJobEvents } from "../events.js";
import { formatBytes, formatDuration, formatPercent, formatRatio } from "../stats.js";
import { initTheme } from "../theme.js";

initTheme();

let mode = "compress"; // compress | decompress | text
let selectedFile = null;
let currentJobId = null;
let unsubscribeEvents = null;
let pollTimer = null;

const els = {
  tabs: Array.from(document.querySelectorAll(".mode-tab")),
  fileSection: document.getElementById("file-input-section"),
  textSection: document.getElementById("text-input-section"),
  dropzone: document.getElementById("dropzone"),
  fileInput: document.getElementById("file-input"),
  filePill: document.getElementById("file-pill"),
  fileName: document.getElementById("selected-file-name"),
  fileSize: document.getElementById("selected-file-size"),
  textArea: document.getElementById("text-input"),
  textMeta: document.getElementById("text-meta"),
  optionsPanel: document.getElementById("options-panel"),
  algoSelect: document.getElementById("algo-select"),
  blockKbInput: document.getElementById("block-kb-input"),
  estimateBanner: document.getElementById("estimate-banner"),
  actionBtn: document.getElementById("action-btn"),
  configHint: document.getElementById("config-hint"),
  errorBox: document.getElementById("error-box"),
  errorMsg: document.getElementById("error-message"),
  errorHint: document.getElementById("error-hint"),
  progressCard: document.getElementById("progress-card"),
  progressStage: document.getElementById("progress-stage"),
  progressPct: document.getElementById("progress-pct"),
  progressTrack: document.getElementById("progress-track"),
  progressFill: document.getElementById("progress-fill"),
  cancelBtn: document.getElementById("cancel-btn"),
  resultCard: document.getElementById("result-card"),
  storedNotice: document.getElementById("stored-notice"),
  statOrig: document.getElementById("stat-orig"),
  statComp: document.getElementById("stat-comp"),
  statSaved: document.getElementById("stat-saved"),
  statRatio: document.getElementById("stat-ratio"),
  statBpb: document.getElementById("stat-bpb"),
  statTime: document.getElementById("stat-time"),
  barOrigLabel: document.getElementById("bar-orig-label"),
  barCompLabel: document.getElementById("bar-comp-label"),
  barCompFill: document.getElementById("bar-comp-fill"),
  downloadBtn: document.getElementById("download-btn"),
  verifyResultBtn: document.getElementById("verify-btn"),
  verifyBadge: document.getElementById("verify-badge"),
};

function clearError() {
  els.errorBox.classList.add("hidden");
  els.errorMsg.textContent = "";
  els.errorHint.textContent = "";
}

function showError(message, hint = "") {
  els.errorMsg.textContent = message;
  els.errorHint.textContent = hint;
  els.errorBox.classList.remove("hidden");
}

function stopTracking() {
  if (unsubscribeEvents) {
    unsubscribeEvents();
    unsubscribeEvents = null;
  }
  if (pollTimer) {
    clearInterval(pollTimer);
    pollTimer = null;
  }
}

function setProgress(pct, stage) {
  const clamped = Math.max(0, Math.min(100, Number(pct) || 0));
  els.progressFill.style.width = `${clamped}%`;
  els.progressTrack.setAttribute("aria-valuenow", String(Math.round(clamped)));
  els.progressPct.textContent = `${Math.round(clamped)}%`;
  els.progressStage.textContent = stage || "processing";
}

function updateActionEnabled() {
  if (mode === "text") {
    els.actionBtn.disabled = els.textArea.value.length === 0;
  } else {
    els.actionBtn.disabled = selectedFile === null;
  }
}

function setMode(nextMode) {
  mode = nextMode;
  for (const t of els.tabs) {
    const active = t.dataset.mode === mode;
    t.classList.toggle("active", active);
    t.setAttribute("aria-selected", active ? "true" : "false");
  }
  els.fileSection.classList.toggle("hidden", mode === "text");
  els.textSection.classList.toggle("hidden", mode !== "text");
  els.optionsPanel.classList.toggle("hidden", mode === "decompress");
  els.actionBtn.textContent = mode === "decompress" ? "Decompress File" : "Compress Now";
  els.estimateBanner.classList.add("hidden");
  clearError();
  updateActionEnabled();
  if (mode === "compress" && selectedFile) {
    void refreshEstimate();
  } else if (mode === "text" && els.textArea.value.length > 0) {
    void refreshEstimate();
  }
}

async function refreshEstimate() {
  if (mode === "decompress") {
    els.estimateBanner.classList.add("hidden");
    return;
  }
  const fd = new FormData();
  if (mode === "text") {
    if (els.textArea.value.length === 0) {
      els.estimateBanner.classList.add("hidden");
      return;
    }
    fd.append("text", els.textArea.value);
  } else if (selectedFile) {
    // Only pre-estimate files <= 16 MiB client upload preview to stay snappy
    if (selectedFile.size > 16 * 1024 * 1024) {
      els.estimateBanner.textContent = "Large file selected — click Compress Now to begin.";
      els.estimateBanner.classList.remove("hidden");
      return;
    }
    fd.append("file", selectedFile);
  } else {
    return;
  }
  fd.append("algo", els.algoSelect.value);

  try {
    const est = await estimateCompression(fd);
    if (est.willUseStored) {
      els.estimateBanner.textContent = `Estimated output: ${formatBytes(est.estimatedSize)} (stored mode fallback; file is small or incompressible).`;
    } else {
      els.estimateBanner.textContent = `Estimated output: ${formatBytes(est.estimatedSize)} (~${est.estimatedSavedPercent.toFixed(1)}% saved).`;
    }
    els.estimateBanner.classList.remove("hidden");
  } catch {
    els.estimateBanner.classList.add("hidden");
  }
}

function renderResult(job) {
  const s = job.stats || {};
  els.statOrig.textContent = formatBytes(s.originalSize);
  els.statComp.textContent = formatBytes(s.compressedSize);
  els.statSaved.textContent = `${formatBytes(s.spaceSaved)} (${formatPercent(s.percentSaved)})`;
  els.statRatio.textContent = formatRatio(s.ratio);
  els.statBpb.textContent = `${(Number(s.bitsPerByte) || 0).toFixed(2)} b/B`;
  els.statTime.textContent = `${formatDuration(s.durationMs)} (${(Number(s.throughputMBps) || 0).toFixed(1)} MiB/s)`;

  els.barOrigLabel.textContent = formatBytes(s.originalSize);
  els.barCompLabel.textContent = formatBytes(s.compressedSize);
  const pctWidth =
    s.originalSize > 0
      ? Math.min(100, Math.max(2, (s.compressedSize / s.originalSize) * 100))
      : 100;
  els.barCompFill.style.width = `${pctWidth.toFixed(1)}%`;

  const grewOrStored = Boolean(s.storedFallback) || s.compressedSize >= s.originalSize;
  els.storedNotice.classList.toggle("hidden", !grewOrStored || job.type !== "compress");

  els.downloadBtn.href = job.download || "#";
  els.verifyResultBtn.classList.toggle("hidden", job.type !== "compress");
  els.verifyBadge.classList.add("hidden");
  els.resultCard.classList.remove("hidden");
}

async function finishPolling(jobId) {
  stopTracking();
  try {
    const job = await getJob(jobId);
    els.progressCard.classList.add("hidden");
    els.actionBtn.disabled = false;
    if (job.state === "done") {
      renderResult(job);
    } else if (job.state === "cancelled") {
      showError("Job cancelled", "Temporary files were cleaned up.");
    } else if (job.error) {
      showError(job.error.message, job.error.hint);
    } else {
      showError("Compression job failed");
    }
  } catch (err) {
    els.progressCard.classList.add("hidden");
    els.actionBtn.disabled = false;
    showError(err.message, err.hint || "");
  }
}

async function runJob() {
  clearError();
  els.resultCard.classList.add("hidden");
  els.verifyBadge.classList.add("hidden");

  const fd = new FormData();
  if (mode === "text") {
    fd.append("text", els.textArea.value);
    fd.append("filename", "pasted.txt");
  } else {
    if (!selectedFile) return;
    fd.append("file", selectedFile);
  }

  if (mode !== "decompress") {
    fd.append("algo", els.algoSelect.value);
    fd.append("blockKB", els.blockKbInput.value || "1024");
  }

  els.actionBtn.disabled = true;
  setProgress(0, mode === "decompress" ? "verifying" : "analyzing");
  els.progressCard.classList.remove("hidden");

  try {
    const res =
      mode === "decompress" ? await startDecompress(fd) : await startCompress(fd);
    currentJobId = res.jobId;

    unsubscribeEvents = subscribeJobEvents(res.events, {
      onProgress: (ev) => setProgress(ev.progress, ev.stage),
      onDone: () => void finishPolling(res.jobId),
      onError: () => {
        // Fallback polling if EventSource closes unexpectedly
        pollTimer = setInterval(async () => {
          try {
            const job = await getJob(res.jobId);
            setProgress(job.progress, job.stage);
            if (job.state === "done" || job.state === "failed" || job.state === "cancelled") {
              void finishPolling(res.jobId);
            }
          } catch {
            stopTracking();
          }
        }, 250);
      },
    });
  } catch (err) {
    els.progressCard.classList.add("hidden");
    els.actionBtn.disabled = false;
    if (err instanceof ApiError) {
      showError(err.message, err.hint);
    } else {
      showError(err.message || "Request failed");
    }
  }
}

for (const tab of els.tabs) {
  tab.addEventListener("click", () => setMode(tab.dataset.mode));
}

setupDropzone({
  zoneEl: els.dropzone,
  inputEl: els.fileInput,
  onFileSelected: (file) => {
    selectedFile = file;
    // Escape safely by using textContent only
    els.fileName.textContent = file.name;
    els.fileSize.textContent = formatBytes(file.size);
    els.filePill.classList.remove("hidden");
    clearError();
    updateActionEnabled();
    void refreshEstimate();
  },
});

let textTimer = null;
els.textArea.addEventListener("input", () => {
  const bytes = new TextEncoder().encode(els.textArea.value).length;
  els.textMeta.textContent = `${els.textArea.value.length} chars (${formatBytes(bytes)})`;
  updateActionEnabled();
  clearTimeout(textTimer);
  textTimer = setTimeout(() => void refreshEstimate(), 180);
});

els.algoSelect.addEventListener("change", () => void refreshEstimate());
els.actionBtn.addEventListener("click", () => void runJob());

els.cancelBtn.addEventListener("click", async () => {
  if (!currentJobId) return;
  try {
    await cancelJob(currentJobId);
  } catch {
    // job may have already finished
  }
  stopTracking();
  els.progressCard.classList.add("hidden");
  els.actionBtn.disabled = false;
  showError("Job cancelled", "Temporary files were cleaned up.");
});

els.verifyResultBtn.addEventListener("click", async () => {
  if (!els.downloadBtn.href || els.downloadBtn.href.endsWith("#")) return;
  try {
    const dlRes = await fetch(els.downloadBtn.href);
    const blob = await dlRes.blob();
    const fd = new FormData();
    fd.append("file", blob, "output.nzip");
    const v = await verifyArchive(fd);
    els.verifyBadge.textContent = `Verified OK — ${v.blocks} block(s), CRC-32: 0x${v.crc}`;
    els.verifyBadge.classList.remove("hidden");
  } catch (err) {
    showError(err.message || "Verification failed", err.hint || "");
  }
});

void getConfig()
  .then((cfg) => {
    els.configHint.textContent = `Max upload: ${cfg.maxUploadMB} MiB · Bound to ${cfg.host}:${cfg.port}`;
  })
  .catch(() => {});
