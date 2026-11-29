import { runBench, runBenchCorpus } from "../api.js";
import { renderBarChart } from "../charts.js";
import { initSpotlight, initStagger } from "../fx.js";
import { formatBytes } from "../stats.js";
import { initTheme } from "../theme.js";

initTheme();

const els = {
  fileInput: document.getElementById("bench-file-input"),
  fileName: document.getElementById("bench-file-name"),
  fileBtn: document.getElementById("bench-file-btn"),
  corpusBtn: document.getElementById("bench-corpus-btn"),
  status: document.getElementById("bench-status"),
  skipped: document.getElementById("bench-skipped"),
  output: document.getElementById("bench-output"),
};

function renderReportBlock(title, origSize, results) {
  const card = document.createElement("section");
  card.className = "card";

  const head = document.createElement("div");
  head.className = "toolbar";

  const h2 = document.createElement("h2");
  h2.textContent = `${title} (Original: ${formatBytes(origSize)})`;

  const viewBtn = document.createElement("button");
  viewBtn.type = "button";
  viewBtn.className = "btn btn-sm";
  viewBtn.textContent = "Table View Only";
  viewBtn.setAttribute("aria-pressed", "false");

  head.append(h2, viewBtn);
  card.appendChild(head);

  const chartsGrid = document.createElement("div");
  chartsGrid.className = "two-col";

  const sizeBox = document.createElement("div");
  const sizeH = document.createElement("h3");
  sizeH.textContent = "Compressed Size (lower is smaller)";
  const sizeChart = document.createElement("div");
  sizeChart.className = "viz-wrap";
  renderBarChart(sizeChart, results, { valueKey: "size", unitLabel: "B", title: "Compressed size" });
  sizeBox.append(sizeH, sizeChart);

  const timeBox = document.createElement("div");
  const timeH = document.createElement("h3");
  timeH.textContent = "Compress Time (ms)";
  const timeChart = document.createElement("div");
  timeChart.className = "viz-wrap";
  renderBarChart(timeChart, results, {
    valueKey: "compressMs",
    unitLabel: "ms",
    title: "Compress time",
  });
  timeBox.append(timeH, timeChart);

  chartsGrid.append(sizeBox, timeBox);
  card.appendChild(chartsGrid);

  viewBtn.addEventListener("click", () => {
    const tableOnly = chartsGrid.classList.toggle("hidden");
    viewBtn.setAttribute("aria-pressed", tableOnly ? "true" : "false");
    viewBtn.textContent = tableOnly ? "Show Charts & Table" : "Table View Only";
  });

  const tblWrap = document.createElement("div");
  tblWrap.className = "data-table-wrap";
  const tbl = document.createElement("table");
  tbl.className = "data-table";
  const thead = document.createElement("thead");
  const headRow = document.createElement("tr");
  for (const col of ["Tool", "Size", "Saved %", "Compress (ms)", "Decompress (ms)"]) {
    const th = document.createElement("th");
    th.textContent = col;
    headRow.appendChild(th);
  }
  thead.appendChild(headRow);
  const tbody = document.createElement("tbody");
  for (const r of results) {
    const tr = document.createElement("tr");
    const saved = origSize > 0 ? ((origSize - r.size) / origSize) * 100 : 0;
    for (const val of [
      r.tool,
      formatBytes(r.size),
      `${saved.toFixed(2)}%`,
      Number(r.compressMs).toFixed(2),
      Number(r.decompressMs).toFixed(2),
    ]) {
      const td = document.createElement("td");
      td.className = "mono";
      td.textContent = val;
      tr.appendChild(td);
    }
    tbody.appendChild(tr);
  }
  tbl.append(thead, tbody);
  tblWrap.appendChild(tbl);
  card.appendChild(tblWrap);
  return card;
}

function showSkipped(skipped) {
  if (skipped && skipped.length > 0) {
    els.skipped.textContent = `Skipped tools: ${skipped.join(", ")}`;
    els.skipped.classList.remove("hidden");
  } else {
    els.skipped.classList.add("hidden");
  }
}

els.fileInput.addEventListener("change", () => {
  const f = els.fileInput.files && els.fileInput.files[0];
  els.fileBtn.disabled = !f;
  if (els.fileName) {
    els.fileName.textContent = f ? `${f.name} (${formatBytes(f.size)})` : "No file selected";
  }
});

els.fileBtn.addEventListener("click", async () => {
  const f = els.fileInput.files && els.fileInput.files[0];
  if (!f) return;
  els.status.textContent = `Benchmarking ${f.name}...`;
  els.output.replaceChildren();
  const fd = new FormData();
  fd.append("file", f);
  const rep = await runBench(fd);
  showSkipped(rep.skipped);
  els.output.appendChild(renderReportBlock(f.name, rep.originalSize, rep.results || []));
  initStagger(els.output);
  initSpotlight(els.output);
  els.status.textContent = "Benchmark complete.";
});

els.corpusBtn.addEventListener("click", async () => {
  els.status.textContent = "Running sample corpus (english, logs, repeated, random)...";
  els.output.replaceChildren();
  const rep = await runBenchCorpus();
  showSkipped(rep.skipped);
  for (const c of rep.corpora || []) {
    els.output.appendChild(renderReportBlock(c.name, c.originalSize, c.results || []));
  }
  initStagger(els.output);
  initSpotlight(els.output);
  els.status.textContent = "Sample corpus complete.";
});
