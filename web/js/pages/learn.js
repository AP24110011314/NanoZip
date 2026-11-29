import { analyzeInput } from "../api.js";
import "../fx.js";
import { renderHistogram } from "../histogram.js";
import { initTheme } from "../theme.js";
import { renderHuffmanTree } from "../tree-view.js";

initTheme();

const inputEl = document.getElementById("learn-input");
const summaryEl = document.getElementById("learn-summary");
const histEl = document.getElementById("learn-hist");
const treeEl = document.getElementById("learn-tree");

async function refresh() {
  const fd = new FormData();
  fd.append("text", inputEl.value || "");
  try {
    const data = await analyzeInput(fd);
    summaryEl.textContent =
      `Bytes: ${data.analyzedSize} · Unique: ${data.unique} · Entropy H=${Number(data.entropy).toFixed(3)} · ` +
      `Avg code L=${Number(data.avgCodeLength).toFixed(3)} · Bits: ${data.analyzedSize * 8} -> ${data.totalBits}`;
    renderHistogram(histEl, data.frequencies, data.analyzedSize, null);
    renderHuffmanTree(treeEl, data.tree, { maxLeaves: 16 });
  } catch {
    // ignore transient empty
  }
}

let timer = null;
inputEl.addEventListener("input", () => {
  clearTimeout(timer);
  timer = setTimeout(() => void refresh(), 160);
});

void refresh();
