const SVG_NS = "http://www.w3.org/2000/svg";

// Collapse leaves beyond maxLeaves into an "others" summary node for readable SVG display
function collapseTree(node, maxLeaves = 24) {
  if (!node) return null;

  const leaves = [];
  function collect(n) {
    if (!n) return;
    if (!n.left && !n.right) {
      leaves.push(n);
    } else {
      collect(n.left);
      collect(n.right);
    }
  }
  collect(node);

  if (leaves.length <= maxLeaves) {
    return node;
  }

  const sorted = [...leaves].sort((a, b) => b.weight - a.weight);
  const keepIds = new Set(sorted.slice(0, maxLeaves - 1).map((l) => l.id));
  const othersWeight = sorted.slice(maxLeaves - 1).reduce((s, l) => s + l.weight, 0);

  function prune(n) {
    if (!n) return null;
    if (!n.left && !n.right) {
      return keepIds.has(n.id) ? { ...n } : null;
    }
    const l = prune(n.left);
    const r = prune(n.right);
    if (l && r) return { ...n, left: l, right: r };
    return l || r;
  }

  const pruned = prune(node);
  return {
    id: -999,
    weight: node.weight,
    symbol: null,
    char: "*",
    left: pruned,
    right: {
      id: -998,
      weight: othersWeight,
      symbol: null,
      char: `others (${leaves.length - (maxLeaves - 1)})`,
      left: null,
      right: null,
    },
  };
}

export function renderHuffmanTree(containerEl, rawTree, options = {}) {
  containerEl.replaceChildren();
  if (!rawTree) {
    const p = document.createElement("p");
    p.className = "muted";
    p.textContent = "Provide non-empty input to visualize the Huffman tree.";
    containerEl.appendChild(p);
    return null;
  }

  const defaultMax = window.innerWidth < 480 ? 12 : options.maxLeaves || 24;
  const tree = collapseTree(rawTree, Math.min(options.maxLeaves || 24, defaultMax));
  const highlightIds = new Set(options.highlightIds || []);

  let leafIndex = 0;
  let maxDepth = 0;
  const nodes = [];
  const edges = [];

  function layout(node, depth, pathIds, pathBits) {
    if (!node) return 0;
    maxDepth = Math.max(maxDepth, depth);
    const curPath = [...pathIds, node.id];
    const isLeaf = !node.left && !node.right;
    let x = 0;
    if (isLeaf) {
      x = leafIndex * 76 + 48;
      leafIndex += 1;
    } else {
      const lx = node.left ? layout(node.left, depth + 1, curPath, `${pathBits}0`) : 0;
      const rx = node.right ? layout(node.right, depth + 1, curPath, `${pathBits}1`) : lx;
      x = node.left && node.right ? (lx + rx) / 2 : lx || rx;
    }
    const y = depth * 74 + 42;
    const item = { node, x, y, depth, isLeaf, curPath, pathBits };
    nodes.push(item);

    if (node.left) {
      const leftItem = nodes.find((n) => n.node === node.left);
      if (leftItem) edges.push({ from: item, to: leftItem, bit: "0" });
    }
    if (node.right) {
      const rightItem = nodes.find((n) => n.node === node.right);
      if (rightItem) edges.push({ from: item, to: rightItem, bit: "1" });
    }
    return x;
  }

  layout(tree, 0, [], "");

  const svgW = Math.max(400, leafIndex * 76 + 40);
  const svgH = Math.max(240, (maxDepth + 1) * 74 + 34);

  const viewport = document.createElement("div");
  viewport.className = "tree-viewport";
  viewport.setAttribute("tabindex", "0");
  viewport.setAttribute(
    "aria-label",
    "Huffman tree viewer. Drag to pan, pinch to zoom, double-tap to reset fit."
  );

  const svg = document.createElementNS(SVG_NS, "svg");
  svg.setAttribute("viewBox", `0 0 ${svgW} ${svgH}`);
  svg.setAttribute("width", String(svgW));
  svg.setAttribute("height", String(svgH));
  svg.setAttribute("class", "tree-svg");
  svg.setAttribute("role", "img");
  svg.setAttribute("aria-label", "Huffman binary tree");

  const edgeEls = [];
  const nodeEls = [];

  for (const e of edges) {
    const line = document.createElementNS(SVG_NS, "line");
    line.setAttribute("x1", e.from.x.toFixed(1));
    line.setAttribute("y1", e.from.y.toFixed(1));
    line.setAttribute("x2", e.to.x.toFixed(1));
    line.setAttribute("y2", e.to.y.toFixed(1));
    line.setAttribute("class", "tree-edge");
    svg.appendChild(line);

    const mx = (e.from.x + e.to.x) / 2 + (e.bit === "0" ? -9 : 9);
    const my = (e.from.y + e.to.y) / 2 - 4;
    const bitText = document.createElementNS(SVG_NS, "text");
    bitText.setAttribute("x", mx.toFixed(1));
    bitText.setAttribute("y", my.toFixed(1));
    bitText.setAttribute("text-anchor", "middle");
    bitText.setAttribute("class", "tree-bit");
    bitText.textContent = e.bit;
    svg.appendChild(bitText);

    edgeEls.push({ line, childId: e.to.node.id });
  }

  for (const item of nodes) {
    const g = document.createElementNS(SVG_NS, "g");
    g.setAttribute("class", "tree-node-group");
    g.setAttribute("tabindex", "0");

    const circle = document.createElementNS(SVG_NS, "circle");
    circle.setAttribute("cx", item.x.toFixed(1));
    circle.setAttribute("cy", item.y.toFixed(1));
    circle.setAttribute("r", item.isLeaf ? "19" : "16");
    let cls = item.isLeaf ? "tree-leaf" : "tree-internal";
    if (highlightIds.has(item.node.id)) {
      cls += " tree-highlight";
    }
    circle.setAttribute("class", cls);
    g.appendChild(circle);

    const wTxt = document.createElementNS(SVG_NS, "text");
    wTxt.setAttribute("x", item.x.toFixed(1));
    wTxt.setAttribute("y", (item.y + 4).toFixed(1));
    wTxt.setAttribute("text-anchor", "middle");
    wTxt.setAttribute("class", "tree-weight");
    wTxt.textContent = String(item.node.weight);
    g.appendChild(wTxt);

    if (item.isLeaf) {
      const sTxt = document.createElementNS(SVG_NS, "text");
      sTxt.setAttribute("x", item.x.toFixed(1));
      sTxt.setAttribute("y", (item.y + 34).toFixed(1));
      sTxt.setAttribute("text-anchor", "middle");
      sTxt.setAttribute("class", "tree-symbol");
      sTxt.textContent = item.node.char;
      g.appendChild(sTxt);
    }

    const highlightPath = () => {
      const pathSet = new Set(item.curPath);
      for (const ee of edgeEls) {
        ee.line.classList.toggle("tree-edge-active", pathSet.has(ee.childId));
      }
      for (const ne of nodeEls) {
        ne.circle.classList.toggle("tree-path-active", pathSet.has(ne.id));
      }
      if (options.onHover) {
        options.onHover(item.node, item.pathBits);
      }
    };
    const clearHighlight = () => {
      for (const ee of edgeEls) ee.line.classList.remove("tree-edge-active");
      for (const ne of nodeEls) ne.circle.classList.remove("tree-path-active");
    };

    g.addEventListener("mouseenter", highlightPath);
    g.addEventListener("click", (e) => {
      e.stopPropagation();
      highlightPath();
    });
    g.addEventListener("focus", highlightPath);
    g.addEventListener("mouseleave", clearHighlight);
    g.addEventListener("blur", clearHighlight);

    nodeEls.push({
      circle,
      id: item.node.id,
      symbol: item.node.symbol,
      isLeaf: item.isLeaf,
      highlightPath,
    });
    svg.appendChild(g);
  }

  viewport.appendChild(svg);
  containerEl.appendChild(viewport);

  // Pan & pinch-zoom transform state (respects options.zoom override + fit-to-width)
  let scale = 1;
  let panX = 0;
  let panY = 0;

  const applyTransform = () => {
    svg.style.transform = `translate3d(${panX.toFixed(1)}px, ${panY.toFixed(1)}px, 0) scale(${scale.toFixed(3)})`;
    viewport.style.height = `${Math.max(250, Math.min(480, Math.round(svgH * scale + 20)))}px`;
  };

  const fitToWidth = () => {
    const avail = Math.max(260, viewport.clientWidth - 12);
    const fitScale = Math.min(1.15, Math.max(0.45, avail / svgW));
    scale = fitScale * (options.zoom || 1);
    scale = Math.min(2.6, Math.max(0.4, scale));
    panX = Math.max(0, (avail - svgW * scale) / 2);
    panY = 6;
    applyTransform();
  };

  // Pointer pan + two-finger pinch zoom + double-tap reset
  const pointers = new Map();
  let lastPinchDist = 0;
  let lastPinchMid = null;
  let dragLast = null;
  let lastTapMs = 0;

  const dist = (a, b) => Math.hypot(a.x - b.x, a.y - b.y);
  const mid = (a, b) => ({ x: (a.x + b.x) / 2, y: (a.y + b.y) / 2 });

  viewport.addEventListener("pointerdown", (e) => {
    viewport.setPointerCapture(e.pointerId);
    pointers.set(e.pointerId, { x: e.clientX, y: e.clientY });

    const now = performance.now();
    if (pointers.size === 1 && now - lastTapMs < 300) {
      lastTapMs = 0;
      fitToWidth();
      return;
    }
    if (pointers.size === 1) {
      lastTapMs = now;
      dragLast = { x: e.clientX, y: e.clientY };
    } else if (pointers.size === 2) {
      const [p1, p2] = Array.from(pointers.values());
      lastPinchDist = dist(p1, p2);
      lastPinchMid = mid(p1, p2);
      dragLast = null;
    }
  });

  viewport.addEventListener("pointermove", (e) => {
    if (!pointers.has(e.pointerId)) return;
    pointers.set(e.pointerId, { x: e.clientX, y: e.clientY });

    if (pointers.size === 2) {
      const [p1, p2] = Array.from(pointers.values());
      const curDist = dist(p1, p2);
      const curMid = mid(p1, p2);
      if (lastPinchDist > 5 && lastPinchMid) {
        const factor = curDist / lastPinchDist;
        const nextScale = Math.min(2.6, Math.max(0.4, scale * factor));
        const rect = viewport.getBoundingClientRect();
        const originX = curMid.x - rect.left;
        const originY = curMid.y - rect.top;
        panX = originX - ((originX - panX) * nextScale) / scale + (curMid.x - lastPinchMid.x);
        panY = originY - ((originY - panY) * nextScale) / scale + (curMid.y - lastPinchMid.y);
        scale = nextScale;
        applyTransform();
      }
      lastPinchDist = curDist;
      lastPinchMid = curMid;
    } else if (pointers.size === 1 && dragLast) {
      panX += e.clientX - dragLast.x;
      panY += e.clientY - dragLast.y;
      dragLast = { x: e.clientX, y: e.clientY };
      applyTransform();
    }
  });

  const endPointer = (e) => {
    pointers.delete(e.pointerId);
    if (pointers.size < 2) {
      lastPinchDist = 0;
      lastPinchMid = null;
    }
    if (pointers.size === 1) {
      dragLast = Array.from(pointers.values())[0];
    } else {
      dragLast = null;
    }
  };
  viewport.addEventListener("pointerup", endPointer);
  viewport.addEventListener("pointercancel", endPointer);
  viewport.addEventListener("dblclick", fitToWidth);

  const onResize = () => {
    if (!svg.isConnected) {
      window.removeEventListener("resize", onResize);
      return;
    }
    fitToWidth();
  };
  window.addEventListener("resize", onResize, { passive: true });
  requestAnimationFrame(fitToWidth);

  svg.__fitTree = fitToWidth;
  svg.__zoomBy = (factor) => {
    const next = Math.min(2.6, Math.max(0.4, scale * factor));
    scale = next;
    applyTransform();
  };
  svg.__highlightSymbol = (byteVal, active) => {
    for (const ee of edgeEls) ee.line.classList.remove("tree-edge-active");
    for (const ne of nodeEls) ne.circle.classList.remove("tree-path-active");
    if (!active) return;
    const target = nodeEls.find((ne) => ne.isLeaf && ne.symbol === byteVal);
    if (target) {
      target.highlightPath();
    }
  };

  return svg;
}
