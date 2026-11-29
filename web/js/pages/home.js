import {
  ApiError,
  cancelJob,
  estimateCompression,
  extractArchiveEntry,
  getConfig,
  getJob,
  listArchive,
  startArchive,
  startCompress,
  startDecompress,
  verifyArchive,
} from "../api.js";
import { setupDropzone } from "../dropzone.js";
import { subscribeJobEvents } from "../events.js";
import {
  animateCountUp,
  enableNoticeSwipe,
  initSpotlight,
  initStagger,
  showToast,
} from "../fx.js";
import { formatBytes, formatDuration, formatPercent, formatRatio } from "../stats.js";
import { initTheme } from "../theme.js";

initTheme();

let mode = "compress"; // compress | decompress | text
let selectedFiles = [];
let currentJobId = null;
let unsubscribeEvents = null;
let pollTimer = null;
let maxUploadBytes = 512 * 1024 * 1024;
let maxUploadMB = 512;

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
  rleCheckbox: document.getElementById("rle-checkbox"),
  passwordInput: document.getElementById("password-input"),
  decompressPasswordRow: document.getElementById("decompress-password-row"),
  decompressPasswordInput: document.getElementById("decompress-password-input"),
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
  archiveCard: document.getElementById("archive-card"),
  archiveMeta: document.getElementById("archive-meta"),
  archiveBody: document.getElementById("archive-body"),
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
  enableNoticeSwipe(els.errorBox);
  if (window.innerWidth < 640) {
    showToast(message, "error", 4200);
  }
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
  const nextStage = stage || "processing";
  if (els.progressStage.textContent !== nextStage) {
    els.progressStage.classList.remove("stage-fade");
    void els.progressStage.offsetWidth;
    els.progressStage.textContent = nextStage;
    els.progressStage.classList.add("stage-fade");
  }
}

function isNzarSelected() {
  return (
    mode === "decompress" &&
    selectedFiles.length === 1 &&
    selectedFiles[0].name.toLowerCase().endsWith(".nzar")
  );
}

function updateActionEnabled() {
  if (mode === "text") {
    els.actionBtn.disabled = els.textArea.value.length === 0;
    els.actionBtn.textContent = "Compress Text";
  } else if (mode === "decompress") {
    els.actionBtn.disabled = selectedFiles.length === 0;
    els.actionBtn.textContent = isNzarSelected() ? "Inspect .nzar Archive" : "Decompress File";
  } else {
    els.actionBtn.disabled = selectedFiles.length === 0;
    els.actionBtn.textContent =
      selectedFiles.length > 1 ? `Create .nzar Archive (${selectedFiles.length} files)` : "Compress Now";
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
  if (els.decompressPasswordRow) {
    els.decompressPasswordRow.classList.toggle("hidden", mode !== "decompress" || isNzarSelected());
  }
  els.archiveCard.classList.add("hidden");
  els.estimateBanner.classList.add("hidden");
  clearError();
  updateActionEnabled();
  if (mode === "compress" && selectedFiles.length === 1) {
    void refreshEstimate();
  } else if (mode === "text" && els.textArea.value.length > 0) {
    void refreshEstimate();
  }
}

async function refreshEstimate() {
  if (mode === "decompress" || (mode === "compress" && selectedFiles.length > 1)) {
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
  } else if (selectedFiles.length === 1) {
    const f = selectedFiles[0];
    if (f.size > 16 * 1024 * 1024) {
      els.estimateBanner.textContent = "Large file selected — click Compress Now to begin.";
      els.estimateBanner.classList.remove("hidden");
      return;
    }
    fd.append("file", f);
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
  animateCountUp(els.statOrig, s.originalSize, (v) => formatBytes(Math.round(v)));
  animateCountUp(els.statComp, s.compressedSize, (v) => formatBytes(Math.round(v)));
  animateCountUp(
    els.statSaved,
    s.spaceSaved,
    (v) => `${formatBytes(Math.round(v))} (${formatPercent(s.percentSaved)})`
  );
  animateCountUp(els.statRatio, s.ratio, (v) => formatRatio(v));
  animateCountUp(els.statBpb, s.bitsPerByte, (v) => `${v.toFixed(2)} b/B`);
  els.statTime.textContent = `${formatDuration(s.durationMs)} (${(Number(s.throughputMBps) || 0).toFixed(1)} MiB/s)`;

  els.barOrigLabel.textContent = formatBytes(s.originalSize);
  els.barCompLabel.textContent = formatBytes(s.compressedSize);
  const pctWidth =
    s.originalSize > 0
      ? Math.min(100, Math.max(2, (s.compressedSize / s.originalSize) * 100))
      : 100;
  els.barCompFill.style.width = "0%";
  requestAnimationFrame(() => {
    els.barCompFill.style.width = `${pctWidth.toFixed(1)}%`;
  });

  const grewOrStored = Boolean(s.storedFallback) || s.compressedSize >= s.originalSize;
  els.storedNotice.classList.toggle("hidden", !grewOrStored || job.type !== "compress");

  els.downloadBtn.href = job.download || "#";
  els.verifyResultBtn.classList.toggle("hidden", job.type !== "compress");
  els.verifyBadge.classList.add("hidden");
  els.resultCard.classList.remove("hidden");
  initStagger(els.resultCard);
  initSpotlight(els.resultCard);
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

async function inspectNzarFile(archiveFile) {
  clearError();
  const fd = new FormData();
  fd.append("file", archiveFile);
  try {
    const data = await listArchive(fd);
    els.archiveMeta.textContent =
      `${data.entryCount} entries · Original: ${formatBytes(data.totalOriginalSize)} · Archive: ${formatBytes(data.archiveSize)}`;
    els.archiveBody.replaceChildren();
    for (const e of data.entries || []) {
      const tr = document.createElement("tr");
      const tdKind = document.createElement("td");
      tdKind.className = "mono";
      tdKind.textContent = e.kind;
      const tdPath = document.createElement("td");
      tdPath.className = "mono";
      tdPath.textContent = e.path;
      const tdOrig = document.createElement("td");
      tdOrig.className = "mono";
      tdOrig.textContent = formatBytes(e.size);
      const tdComp = document.createElement("td");
      tdComp.className = "mono";
      tdComp.textContent = formatBytes(e.compSize);
      const tdAct = document.createElement("td");
      if (e.kind === "file") {
        const btn = document.createElement("button");
        btn.type = "button";
        btn.className = "btn btn-sm";
        btn.textContent = "Extract";
        btn.addEventListener("click", async () => {
          const exFd = new FormData();
          exFd.append("file", archiveFile);
          exFd.append("entry", e.path);
          try {
            const blob = await extractArchiveEntry(exFd);
            const url = URL.createObjectURL(blob);
            const a = document.createElement("a");
            a.href = url;
            a.download = e.path.split("/").pop() || "extracted.bin";
            document.body.appendChild(a);
            a.click();
            a.remove();
            URL.revokeObjectURL(url);
          } catch (err) {
            showError(err.message || "Extract failed", err.hint || "");
          }
        });
        tdAct.appendChild(btn);
      }
      tr.append(tdKind, tdPath, tdOrig, tdComp, tdAct);
      els.archiveBody.appendChild(tr);
    }
    els.archiveCard.classList.remove("hidden");
  } catch (err) {
    showError(err.message || "Failed reading .nzar archive", err.hint || "");
  }
}

async function runJob() {
  clearError();
  els.resultCard.classList.add("hidden");
  els.verifyBadge.classList.add("hidden");

  if (isNzarSelected()) {
    await inspectNzarFile(selectedFiles[0]);
    return;
  }

  const fd = new FormData();
  const isBatchArchive = mode === "compress" && selectedFiles.length > 1;
  if (mode === "text") {
    fd.append("text", els.textArea.value);
    fd.append("filename", "pasted.txt");
  } else if (isBatchArchive) {
    for (const f of selectedFiles) {
      fd.append("file", f);
    }
  } else {
    if (selectedFiles.length === 0) return;
    fd.append("file", selectedFiles[0]);
  }

  if (mode !== "decompress") {
    fd.append("algo", els.algoSelect.value);
    fd.append("blockKB", els.blockKbInput.value || "1024");
    fd.append("rle", els.rleCheckbox && els.rleCheckbox.checked ? "true" : "false");
    if (els.passwordInput && els.passwordInput.value) {
      fd.append("password", els.passwordInput.value);
    }
  } else if (els.decompressPasswordInput && els.decompressPasswordInput.value) {
    fd.append("password", els.decompressPasswordInput.value);
  }

  els.actionBtn.disabled = true;
  setProgress(0, mode === "decompress" ? "verifying" : "analyzing");
  els.progressCard.classList.remove("hidden");

  try {
    const res =
      mode === "decompress"
        ? await startDecompress(fd)
        : isBatchArchive
        ? await startArchive(fd)
        : await startCompress(fd);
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
  onFilesSelected: (files) => {
    selectedFiles = files;
    const total = files.reduce((acc, f) => acc + f.size, 0);
    // Escape safely by using textContent only
    els.fileName.textContent =
      files.length === 1 ? files[0].name : `${files.length} files selected`;
    els.fileSize.textContent = formatBytes(total);
    els.filePill.classList.remove("hidden");
    els.archiveCard.classList.add("hidden");
    clearError();
    if (total > maxUploadBytes) {
      els.actionBtn.disabled = true;
      showError(
        `Selection exceeds server upload limit (${formatBytes(total)} > ${maxUploadMB} MiB).`,
        "Choose a smaller file or start the server with a higher --max-upload value."
      );
      return;
    }
    updateActionEnabled();
    if (els.decompressPasswordRow) {
      els.decompressPasswordRow.classList.toggle("hidden", mode !== "decompress" || isNzarSelected());
    }
    if (isNzarSelected()) {
      void inspectNzarFile(files[0]);
    } else {
      void refreshEstimate();
    }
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
    if (mode !== "decompress" && els.passwordInput && els.passwordInput.value) {
      fd.append("password", els.passwordInput.value);
    } else if (mode === "decompress" && els.decompressPasswordInput && els.decompressPasswordInput.value) {
      fd.append("password", els.decompressPasswordInput.value);
    }
    const v = await verifyArchive(fd);
    els.verifyBadge.textContent = `Verified OK — ${v.blocks} block(s), CRC-32: 0x${v.crc}`;
    els.verifyBadge.classList.remove("hidden");
  } catch (err) {
    showError(err.message || "Verification failed", err.hint || "");
  }
});

void getConfig()
  .then((cfg) => {
    if (cfg && cfg.maxUploadMB) {
      maxUploadMB = Number(cfg.maxUploadMB) || 512;
      maxUploadBytes = maxUploadMB * 1024 * 1024;
    }
    els.configHint.textContent = `Max upload: ${cfg.maxUploadMB} MiB · Bound to ${cfg.host}:${cfg.port}`;
  })
  .catch(() => {});
