import { clearHistory, deleteHistoryEntry, getHistory } from "../api.js";
import { openConfirmSheet, showToast } from "../fx.js";
import { formatBytes, formatPercent } from "../stats.js";
import { initTheme } from "../theme.js";

initTheme();

let items = [];
let sortKey = "time";
let sortAsc = false;

const els = {
  search: document.getElementById("history-search"),
  count: document.getElementById("history-count"),
  refresh: document.getElementById("refresh-btn"),
  clear: document.getElementById("clear-history-btn"),
  body: document.getElementById("history-body"),
};

function render() {
  const q = (els.search.value || "").toLowerCase();
  const filtered = items.filter((e) => {
    if (!q) return true;
    return (
      (e.name || "").toLowerCase().includes(q) ||
      (e.algo || "").toLowerCase().includes(q) ||
      (e.op || "").toLowerCase().includes(q)
    );
  });

  filtered.sort((a, b) => {
    const va = a[sortKey];
    const vb = b[sortKey];
    let cmp = 0;
    if (typeof va === "number" && typeof vb === "number") cmp = va - vb;
    else cmp = String(va || "").localeCompare(String(vb || ""));
    return sortAsc ? cmp : -cmp;
  });

  els.count.textContent = `${filtered.length} / ${items.length} entries`;
  els.body.replaceChildren();

  if (filtered.length === 0) {
    const tr = document.createElement("tr");
    const td = document.createElement("td");
    td.colSpan = 8;
    td.className = "muted history-empty-cell";
    td.textContent = "No history entries yet. Compress or decompress a file first.";
    tr.appendChild(td);
    els.body.appendChild(tr);
    return;
  }

  for (const e of filtered) {
    const tr = document.createElement("tr");
    const mk = (label, txt, mono = false) => {
      const td = document.createElement("td");
      td.setAttribute("data-label", label);
      if (mono) td.className = "mono";
      td.textContent = txt;
      return td;
    };

    const tdActions = document.createElement("td");
    tdActions.setAttribute("data-label", "Actions");
    if (e.download) {
      const a = document.createElement("a");
      a.href = e.download;
      a.className = "btn btn-sm";
      a.textContent = "Download";
      a.setAttribute("download", "");
      tdActions.appendChild(a);
    }
    const delBtn = document.createElement("button");
    delBtn.type = "button";
    delBtn.className = "btn btn-sm btn-danger";
    delBtn.textContent = "Delete";
    delBtn.addEventListener("click", async () => {
      await deleteHistoryEntry(e.id);
      showToast("Removed history entry", "info", 2600);
      await load();
    });
    tdActions.appendChild(delBtn);

    tr.append(
      mk("Time", e.time || "", true),
      mk("Op", e.op || ""),
      mk("File", e.name || "(unnamed)"),
      mk("Original", formatBytes(e.originalSize), true),
      mk("Compressed", formatBytes(e.compressedSize), true),
      mk("Saved", formatPercent(e.percentSaved), true),
      mk("Algo", e.algo || "", true),
      tdActions
    );
    els.body.appendChild(tr);
  }
}

async function load() {
  const data = await getHistory(200, 0);
  items = data.items || [];
  render();
}

els.search.addEventListener("input", render);
els.refresh.addEventListener("click", () => void load());
els.clear.addEventListener("click", () => {
  openConfirmSheet({
    title: "Clear all history?",
    message: "This removes every recorded entry from ~/.nanozip/history.jsonl. Your original files are unaffected.",
    confirmLabel: "Clear All Entries",
    onConfirm: async () => {
      await clearHistory();
      showToast("History cleared", "info", 2800);
      await load();
    },
  });
});

for (const th of document.querySelectorAll(".data-table th[data-sort]")) {
  th.addEventListener("click", () => {
    const key = th.dataset.sort;
    if (sortKey === key) sortAsc = !sortAsc;
    else {
      sortKey = key;
      sortAsc = false;
    }
    render();
  });
}

void load();
