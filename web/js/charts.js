const SVG_NS = "http://www.w3.org/2000/svg";

export function renderBarChart(containerEl, items, { valueKey, unitLabel, title }) {
  containerEl.replaceChildren();
  if (!items || items.length === 0) {
    const p = document.createElement("p");
    p.className = "muted";
    p.textContent = "No benchmark data yet.";
    containerEl.appendChild(p);
    return;
  }

  const maxVal = Math.max(...items.map((x) => Number(x[valueKey]) || 0), 1e-6);
  const rowH = 34;
  const width = 560;
  const height = items.length * rowH + 34;
  const labelW = 140;
  const valueW = 90;
  const barAreaW = width - labelW - valueW - 20;

  const svg = document.createElementNS(SVG_NS, "svg");
  svg.setAttribute("viewBox", `0 0 ${width} ${height}`);
  svg.setAttribute("class", "viz-svg");
  svg.setAttribute("role", "img");
  svg.setAttribute("aria-label", title || "Comparison chart");

  items.forEach((item, idx) => {
    const val = Number(item[valueKey]) || 0;
    const y = 14 + idx * rowH;

    const lbl = document.createElementNS(SVG_NS, "text");
    lbl.setAttribute("x", "4");
    lbl.setAttribute("y", String(y + 17));
    lbl.setAttribute("class", "svg-label");
    lbl.textContent = item.tool;
    svg.appendChild(lbl);

    const track = document.createElementNS(SVG_NS, "rect");
    track.setAttribute("x", String(labelW));
    track.setAttribute("y", String(y + 4));
    track.setAttribute("width", String(barAreaW));
    track.setAttribute("height", "18");
    track.setAttribute("rx", "6");
    track.setAttribute("class", "chart-track");
    svg.appendChild(track);

    const bw = Math.max(4, (val / maxVal) * barAreaW);
    const bar = document.createElementNS(SVG_NS, "rect");
    bar.setAttribute("x", String(labelW));
    bar.setAttribute("y", String(y + 4));
    bar.setAttribute("width", bw.toFixed(1));
    bar.setAttribute("height", "18");
    bar.setAttribute("rx", "6");
    bar.setAttribute(
      "class",
      item.tool.startsWith("nanozip") ? "chart-bar-primary" : "chart-bar-secondary"
    );
    svg.appendChild(bar);

    const vTxt = document.createElementNS(SVG_NS, "text");
    vTxt.setAttribute("x", String(labelW + barAreaW + 10));
    vTxt.setAttribute("y", String(y + 17));
    vTxt.setAttribute("class", "svg-label");
    vTxt.textContent = `${val < 10 && val > 0 ? val.toFixed(2) : Math.round(val)} ${unitLabel}`;
    svg.appendChild(vTxt);
  });

  containerEl.appendChild(svg);
}
