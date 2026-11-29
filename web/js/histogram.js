const SVG_NS = "http://www.w3.org/2000/svg";

export function renderHistogram(containerEl, frequencies, totalBytes, tooltipEl) {
  containerEl.replaceChildren();
  if (!frequencies || frequencies.length === 0 || totalBytes === 0) {
    const empty = document.createElement("p");
    empty.className = "muted";
    empty.textContent = "No symbols to plot.";
    containerEl.appendChild(empty);
    return;
  }

  const items = frequencies.slice(0, 32);
  const minStep = items.length > 10 ? 28 : 34;
  const width = Math.max(320, items.length * minStep + 48);
  const height = 220;
  const padL = 42;
  const padR = 16;
  const padT = 18;
  const padB = 38;
  const plotW = width - padL - padR;
  const plotH = height - padT - padB;
  const maxCount = Math.max(...items.map((x) => x.count), 1);

  const svg = document.createElementNS(SVG_NS, "svg");
  svg.setAttribute("viewBox", `0 0 ${width} ${height}`);
  svg.setAttribute("class", "viz-svg");
  svg.setAttribute("role", "img");
  svg.setAttribute("aria-label", "Byte frequency histogram");

  const barStep = plotW / items.length;
  const barW = Math.max(8, barStep * 0.68);

  items.forEach((item, idx) => {
    const barH = (item.count / maxCount) * plotH;
    const x = padL + idx * barStep + (barStep - barW) / 2;
    const y = padT + (plotH - barH);

    const rect = document.createElementNS(SVG_NS, "rect");
    rect.setAttribute("x", x.toFixed(1));
    rect.setAttribute("y", y.toFixed(1));
    rect.setAttribute("width", barW.toFixed(1));
    rect.setAttribute("height", Math.max(2, barH).toFixed(1));
    rect.setAttribute("rx", "4");
    rect.setAttribute("class", "hist-bar");
    rect.style.setProperty("--i", String(idx));
    rect.setAttribute("tabindex", "0");

    const pct = ((item.count / totalBytes) * 100).toFixed(2);
    const desc = `${item.char} (byte ${item.byte}): ${item.count} (${pct}%)`;
    const showTip = () => {
      if (tooltipEl) tooltipEl.textContent = desc;
    };
    rect.addEventListener("mouseenter", showTip);
    rect.addEventListener("focus", showTip);
    svg.appendChild(rect);

    const lbl = document.createElementNS(SVG_NS, "text");
    lbl.setAttribute("x", (x + barW / 2).toFixed(1));
    lbl.setAttribute("y", (height - 14).toFixed(1));
    lbl.setAttribute("text-anchor", "middle");
    lbl.setAttribute("class", "svg-label");
    lbl.textContent = item.char.length > 4 ? `0x${item.byte.toString(16).toUpperCase()}` : item.char;
    svg.appendChild(lbl);
  });

  containerEl.appendChild(svg);
}
