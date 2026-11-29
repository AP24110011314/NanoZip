import { analyzeInput, inspectHexview } from "../api.js";
import { initSpotlight, initStagger } from "../fx.js";
import { renderHistogram } from "../histogram.js";
import { formatBytes } from "../stats.js";
import { initTheme } from "../theme.js";
import { renderHuffmanTree } from "../tree-view.js";

initTheme();

let currentAnalysis = null;
let currentCodeMap = new Map();
let sortKey = "length";
let sortAsc = true;
let zoom = 1;
let stepIdx = 0;
let playTimer = null;

const els = {
  presetBrief: document.getElementById("preset-brief-btn"),
  fileInput: document.getElementById("lab-file-input"),
  text: document.getElementById("lab-text"),
  meta: document.getElementById("lab-input-meta"),
  analyzeBtn: document.getElementById("analyze-btn"),
  errorBox: document.getElementById("lab-error"),
  results: document.getElementById("lab-results"),
  mSize: document.getElementById("m-size"),
  mUnique: document.getElementById("m-unique"),
  mEntropy: document.getElementById("m-entropy"),
  mAvgLen: document.getElementById("m-avglen"),
  mEff: document.getElementById("m-eff"),
  mBits: document.getElementById("m-bits"),
  mSha: document.getElementById("m-sha256"),
  whyBox: document.getElementById("why-box"),
  histWrap: document.getElementById("hist-container"),
  histTip: document.getElementById("hist-tooltip"),
  treeWrap: document.getElementById("tree-container"),
  treeHover: document.getElementById("tree-hover-info"),
  stepPlay: document.getElementById("step-play-btn"),
  stepNext: document.getElementById("step-next-btn"),
  stepReset: document.getElementById("step-reset-btn"),
  stepSpeed: document.getElementById("step-speed"),
  stepStatus: document.getElementById("step-status"),
  queueChips: document.getElementById("queue-chips"),
  zoomOut: document.getElementById("zoom-out-btn"),
  zoomFit: document.getElementById("zoom-fit-btn"),
  zoomIn: document.getElementById("zoom-in-btn"),
  exportSvg: document.getElementById("export-svg-btn"),
  codeFilter: document.getElementById("code-filter"),
  codeDetailsToggle: document.getElementById("code-details-toggle"),
  codeTable: document.getElementById("code-table"),
  codeBody: document.getElementById("code-table-body"),
  exportCsv: document.getElementById("export-csv-btn"),
  exportJson: document.getElementById("export-json-btn"),
  playInput: document.getElementById("playground-input"),
  playTokens: document.getElementById("playground-tokens"),
  playSummary: document.getElementById("playground-summary"),
  playBits: document.getElementById("playground-bits"),
  hexInput: document.getElementById("hex-file-input"),
  hexFileName: document.getElementById("hex-file-name"),
  hexSummary: document.getElementById("hex-summary"),
  hexBytes: document.getElementById("hex-bytes"),
  hexFields: document.getElementById("hex-fields-body"),
  cmpA: document.getElementById("cmp-file-a"),
  cmpAName: document.getElementById("cmp-a-name"),
  cmpB: document.getElementById("cmp-file-b"),
  cmpBName: document.getElementById("cmp-b-name"),
  cmpBtn: document.getElementById("cmp-btn"),
  cmpResult: document.getElementById("cmp-result"),
};

function stopPlayback() {
  if (playTimer) {
    clearInterval(playTimer);
    playTimer = null;
  }
  els.stepPlay.textContent = "Play";
}

function downloadText(filename, text, mime) {
  const blob = new Blob([text], { type: mime });
  const url = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
  URL.revokeObjectURL(url);
}

function renderCodeTable() {
  if (!currentAnalysis) return;
  const filter = (els.codeFilter.value || "").toLowerCase();
  const rows = [...(currentAnalysis.codes || [])].filter((c) => {
    if (!filter) return true;
    return c.char.toLowerCase().includes(filter) || String(c.byte).includes(filter);
  });

  rows.sort((a, b) => {
    const d = (a[sortKey] ?? 0) - (b[sortKey] ?? 0);
    if (d !== 0) return sortAsc ? d : -d;
    return a.byte - b.byte;
  });

  els.codeBody.replaceChildren();
  for (const r of rows) {
    const tr = document.createElement("tr");
    tr.className = "code-row-hover";
    tr.tabIndex = 0;
    const tdByte = document.createElement("td");
    tdByte.className = "mono col-detail";
    tdByte.textContent = String(r.byte);
    const tdSym = document.createElement("td");
    tdSym.className = "mono";
    tdSym.textContent = r.char;
    const tdLen = document.createElement("td");
    tdLen.className = "mono";
    tdLen.textContent = String(r.length);
    const tdCode = document.createElement("td");
    tdCode.className = "mono";
    tdCode.textContent = r.code;
    const tdBits = document.createElement("td");
    tdBits.className = "mono col-detail";
    tdBits.textContent = String(r.bits);
    tr.append(tdByte, tdSym, tdLen, tdCode, tdBits);
    const toggleTreeHighlight = (on) => {
      const svg = els.treeWrap.querySelector("svg");
      if (svg && typeof svg.__highlightSymbol === "function") {
        svg.__highlightSymbol(r.byte, on);
      }
    };
    tr.addEventListener("mouseenter", () => toggleTreeHighlight(true));
    tr.addEventListener("focus", () => toggleTreeHighlight(true));
    tr.addEventListener("mouseleave", () => toggleTreeHighlight(false));
    tr.addEventListener("blur", () => toggleTreeHighlight(false));
    els.codeBody.appendChild(tr);
  }
}

function renderPlayground() {
  els.playTokens.replaceChildren();
  const input = els.playInput.value || "";
  const enc = new TextEncoder().encode(input);
  let bitstream = "";
  let missing = 0;

  for (const byte of enc) {
    const entry = currentCodeMap.get(byte);
    const box = document.createElement("div");
    box.className = "token-box";
    const ch = document.createElement("div");
    ch.textContent = byte >= 0x21 && byte <= 0x7e ? String.fromCharCode(byte) : `0x${byte.toString(16)}`;
    const cd = document.createElement("div");
    if (entry) {
      cd.textContent = entry.code;
      bitstream += entry.code;
    } else {
      cd.textContent = "?";
      missing += 1;
    }
    box.append(ch, cd);
    els.playTokens.appendChild(box);
  }

  const bytesOut = Math.ceil(bitstream.length / 8);
  const grouped = bitstream.match(/.{1,8}/g) || [];
  els.playSummary.textContent =
    `Input: ${enc.length} B (${enc.length * 8} bits) -> Encoded: ${bitstream.length} bits (${bytesOut} packed bytes)` +
    (missing > 0 ? ` · ${missing} byte(s) not in table` : "");
  els.playBits.textContent = grouped.join(" ");
}

function renderStepView() {
  if (!currentAnalysis) return;
  const steps = currentAnalysis.steps || [];
  if (steps.length === 0) {
    els.stepStatus.textContent = "Single or zero symbols: no tree merges needed.";
    els.queueChips.replaceChildren();
    renderHuffmanTree(els.treeWrap, currentAnalysis.tree, { zoom });
    return;
  }

  if (stepIdx === 0) {
    els.stepStatus.textContent = `Step 0 / ${steps.length}: Initial leaf nodes sorted by weight.`;
    els.queueChips.replaceChildren();
    for (const f of currentAnalysis.frequencies || []) {
      const chip = document.createElement("span");
      chip.className = "chip";
      chip.textContent = `${f.char}:${f.count}`;
      els.queueChips.appendChild(chip);
    }
    renderHuffmanTree(els.treeWrap, currentAnalysis.tree, {
      zoom,
      onHover: (node, bits) => {
        els.treeHover.textContent = `Node ${node.char} (weight=${node.weight}) · path=${bits || "root"}`;
      },
    });
    return;
  }

  const s = steps[Math.min(stepIdx - 1, steps.length - 1)];
  const [a, b] = s.merge;
  els.stepStatus.textContent =
    `Step ${stepIdx} / ${steps.length}: Merged ${a.char}(${a.w}) + ${b.char}(${b.w}) -> parent(${s.result})`;
  els.queueChips.replaceChildren();
  for (const node of [a, b]) {
    const chip = document.createElement("span");
    chip.className = "chip chip-active";
    chip.textContent = `${node.char}:${node.w}`;
    els.queueChips.appendChild(chip);
  }
  const arrow = document.createElement("span");
  arrow.className = "chip";
  arrow.textContent = `=> new(${s.result})`;
  els.queueChips.appendChild(arrow);

  renderHuffmanTree(els.treeWrap, currentAnalysis.tree, {
    zoom,
    highlightIds: [a.id, b.id, s.resultId],
    onHover: (node, bits) => {
      els.treeHover.textContent = `Node ${node.char} (weight=${node.weight}) · path=${bits || "root"}`;
    },
  });
}

function renderAnalysis(data) {
  currentAnalysis = data;
  currentCodeMap = new Map((data.codes || []).map((c) => [c.byte, c]));
  stepIdx = 0;
  stopPlayback();

  els.mSize.textContent = formatBytes(data.analyzedSize) + (data.sampled ? " (sampled)" : "");
  els.mUnique.textContent = `${data.unique} / 256`;
  els.mEntropy.textContent = `${Number(data.entropy).toFixed(3)} b/B`;
  els.mAvgLen.textContent = `${Number(data.avgCodeLength).toFixed(3)} b/B`;
  els.mEff.textContent = `${(Number(data.efficiency) * 100).toFixed(1)}%`;
  els.mBits.textContent = `${data.analyzedSize * 8} -> ${data.totalBits} b`;
  els.mSha.textContent = data.sha256 || "—";

  if (data.whyNotes && data.whyNotes.length > 0) {
    els.whyBox.textContent = data.whyNotes.join(" ");
    els.whyBox.classList.remove("hidden");
  } else {
    els.whyBox.classList.add("hidden");
  }

  renderHistogram(els.histWrap, data.frequencies, data.analyzedSize, els.histTip);
  renderCodeTable();
  renderStepView();
  renderPlayground();
  els.results.classList.remove("hidden");
  initStagger(els.results);
  initSpotlight(els.results);
}

async function runAnalyzeForm(fd) {
  els.errorBox.classList.add("hidden");
  try {
    const res = await analyzeInput(fd);
    renderAnalysis(res);
  } catch (err) {
    els.errorBox.textContent = err.message || "Analysis failed";
    els.errorBox.classList.remove("hidden");
  }
}

els.analyzeBtn.addEventListener("click", () => {
  const fd = new FormData();
  fd.append("text", els.text.value);
  void runAnalyzeForm(fd);
});

els.presetBrief.addEventListener("click", () => {
  els.text.value = "AAAAABBBBCCCDDE";
  els.meta.textContent = "15 B · brief example";
  const fd = new FormData();
  fd.append("text", els.text.value);
  void runAnalyzeForm(fd);
});

els.fileInput.addEventListener("change", () => {
  if (!els.fileInput.files || els.fileInput.files.length === 0) return;
  const f = els.fileInput.files[0];
  els.meta.textContent = `${f.name} (${formatBytes(f.size)})`;
  const fd = new FormData();
  fd.append("file", f);
  void runAnalyzeForm(fd);
});

els.codeFilter.addEventListener("input", renderCodeTable);
for (const th of document.querySelectorAll(".data-table th[data-sort]")) {
  th.addEventListener("click", () => {
    const key = th.dataset.sort;
    if (sortKey === key) sortAsc = !sortAsc;
    else {
      sortKey = key;
      sortAsc = true;
    }
    renderCodeTable();
  });
}

els.exportCsv.addEventListener("click", () => {
  if (!currentAnalysis) return;
  const lines = ["byte,char,length,code,bits"];
  for (const c of currentAnalysis.codes || []) {
    lines.push(`${c.byte},"${c.char.replaceAll('"', '""')}",${c.length},${c.code},${c.bits}`);
  }
  downloadText("nanozip-codes.csv", lines.join("\n"), "text/csv");
});

els.exportJson.addEventListener("click", () => {
  if (!currentAnalysis) return;
  downloadText("nanozip-codes.json", JSON.stringify(currentAnalysis.codes, null, 2), "application/json");
});

els.exportSvg.addEventListener("click", () => {
  const svg = els.treeWrap.querySelector("svg");
  if (!svg) return;
  const serializer = new XMLSerializer();
  downloadText("nanozip-tree.svg", serializer.serializeToString(svg), "image/svg+xml");
});

els.stepNext.addEventListener("click", () => {
  if (!currentAnalysis) return;
  const total = (currentAnalysis.steps || []).length;
  stepIdx = stepIdx >= total ? 0 : stepIdx + 1;
  renderStepView();
});

els.stepReset.addEventListener("click", () => {
  stopPlayback();
  stepIdx = 0;
  renderStepView();
});

els.stepPlay.addEventListener("click", () => {
  if (!currentAnalysis) return;
  if (playTimer) {
    stopPlayback();
    return;
  }
  const total = (currentAnalysis.steps || []).length;
  if (total === 0) return;
  els.stepPlay.textContent = "Pause";
  const delay = Number(els.stepSpeed.value) || 650;
  playTimer = setInterval(() => {
    if (stepIdx >= total) {
      stopPlayback();
      return;
    }
    stepIdx += 1;
    renderStepView();
  }, delay);
});

els.zoomIn.addEventListener("click", () => {
  const svg = els.treeWrap.querySelector("svg");
  if (svg && typeof svg.__zoomBy === "function") {
    svg.__zoomBy(1.25);
  }
});

els.zoomOut.addEventListener("click", () => {
  const svg = els.treeWrap.querySelector("svg");
  if (svg && typeof svg.__zoomBy === "function") {
    svg.__zoomBy(0.8);
  }
});

if (els.zoomFit) {
  els.zoomFit.addEventListener("click", () => {
    const svg = els.treeWrap.querySelector("svg");
    if (svg && typeof svg.__fitTree === "function") {
      svg.__fitTree();
    }
  });
}

if (els.codeDetailsToggle && els.codeTable) {
  els.codeDetailsToggle.addEventListener("click", () => {
    const shown = els.codeTable.classList.toggle("show-details");
    els.codeDetailsToggle.setAttribute("aria-expanded", shown ? "true" : "false");
    els.codeDetailsToggle.textContent = shown ? "Hide details" : "Details";
  });
}

els.playInput.addEventListener("input", renderPlayground);

els.hexInput.addEventListener("change", async () => {
  if (!els.hexInput.files || els.hexInput.files.length === 0) return;
  const f = els.hexInput.files[0];
  if (els.hexFileName) els.hexFileName.textContent = `${f.name} (${formatBytes(f.size)})`;
  const fd = new FormData();
  fd.append("file", f);
  try {
    const res = await inspectHexview(fd);
    els.hexSummary.textContent = `File size: ${formatBytes(res.fileSize)} (showing first ${res.inspectedBytes} B)`;
    els.hexBytes.replaceChildren();
    for (const b of res.bytes || []) {
      const span = document.createElement("span");
      span.className = "hex-byte";
      span.textContent = b.toString(16).padStart(2, "0").toUpperCase();
      els.hexBytes.appendChild(span);
    }
    els.hexFields.replaceChildren();
    for (const f of res.fields || []) {
      const tr = document.createElement("tr");
      const tdOff = document.createElement("td");
      tdOff.className = "mono";
      tdOff.textContent = `${f.offset} (+${f.length})`;
      const tdName = document.createElement("td");
      tdName.className = "mono";
      tdName.textContent = f.name;
      const tdVal = document.createElement("td");
      tdVal.className = "mono";
      tdVal.textContent = f.value;
      const tdDesc = document.createElement("td");
      tdDesc.textContent = f.description;
      tr.append(tdOff, tdName, tdVal, tdDesc);
      els.hexFields.appendChild(tr);
    }
  } catch (err) {
    els.hexSummary.textContent = err.message || "Hex inspection failed";
  }
});

async function sha256Hex(buf) {
  if (!crypto || !crypto.subtle) return "(unavailable)";
  const digest = await crypto.subtle.digest("SHA-256", buf);
  return Array.from(new Uint8Array(digest))
    .map((b) => b.toString(16).padStart(2, "0"))
    .join("");
}

els.cmpA.addEventListener("change", () => {
  const f = els.cmpA.files && els.cmpA.files[0];
  if (els.cmpAName) els.cmpAName.textContent = f ? `${f.name} (${formatBytes(f.size)})` : "No file selected";
});

els.cmpB.addEventListener("change", () => {
  const f = els.cmpB.files && els.cmpB.files[0];
  if (els.cmpBName) els.cmpBName.textContent = f ? `${f.name} (${formatBytes(f.size)})` : "No file selected";
});

els.cmpBtn.addEventListener("click", async () => {
  const f1 = els.cmpA.files && els.cmpA.files[0];
  const f2 = els.cmpB.files && els.cmpB.files[0];
  if (!f1 || !f2) return;
  const [b1, b2] = await Promise.all([f1.arrayBuffer(), f2.arrayBuffer()]);
  const u1 = new Uint8Array(b1);
  const u2 = new Uint8Array(b2);
  let firstDiff = -1;
  const minLen = Math.min(u1.length, u2.length);
  for (let i = 0; i < minLen; i++) {
    if (u1[i] !== u2[i]) {
      firstDiff = i;
      break;
    }
  }
  const [h1, h2] = await Promise.all([sha256Hex(b1), sha256Hex(b2)]);
  els.cmpResult.classList.remove("hidden", "notice-success", "notice-error");
  if (u1.length === u2.length && firstDiff === -1) {
    els.cmpResult.classList.add("notice-success");
    els.cmpResult.textContent = `Files are byte-identical (${u1.length} B). SHA-256: ${h1}`;
  } else {
    els.cmpResult.classList.add("notice-error");
    els.cmpResult.textContent = `Files differ (sizes ${u1.length} vs ${u2.length}, first diff at ${firstDiff}).`;
  }
});

// Auto-run brief example on page load
{
  const fd = new FormData();
  fd.append("text", els.text.value);
  void runAnalyzeForm(fd);
}
