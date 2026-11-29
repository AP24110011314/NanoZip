# NanoZip: Website Design

The site is called **NanoZip**, served by the C++ server at `http://127.0.0.1:8080`. Plain HTML, CSS and JavaScript (ES modules), no build step, no framework.

## 1. Pages

| Route | File | Purpose |
|---|---|---|
| `/` | `index.html` | Compress / decompress workspace |
| `/analyze` | `analyze.html` | Huffman Lab: histogram, code table, tree, playground |
| `/history` | `history.html` | Past operations with stats |
| `/benchmark` | `benchmark.html` | NanoZip vs gzip/zip/bzip2/xz charts |
| `/learn` | `learn.html` | Short interactive Huffman tutorial |
| `/about` | in `learn.html` | Project, format, credits |

Shared header: logo, nav tabs, theme toggle. Footer: version, link to docs.

## 2. Home page (`/`)

Layout, top to bottom:

1. **Hero:** "Small files. Zero loss." plus a one-line description.
2. **Mode switch:** Compress | Decompress | Text.
3. **Drop zone:** large dashed area, click or drag. Accepts many files (becomes `.nzar`). Shows file name, size, type icon.
4. **Options panel (collapsible):** algorithm (Auto, Huffman, LZ77+Huffman, Stored), block size, RLE toggle, password field.
5. **Live estimate:** "Estimated saving: ~41%" appears after selecting a file (`/estimate`).
6. **Action button:** Compress (or Decompress).
7. **Progress card:** bar, stage label (Analyzing, Building tree, Encoding, Writing, Verifying), Cancel button.
8. **Result card:** original size, compressed size, space saved, percent, ratio, bits per byte, time, throughput; before/after bar; Download button; "Open in Huffman Lab" link; "Verify" button.
9. **Text mode:** textarea, shows bit stream length and saving live, download `.nzip`.

Stat tiles use exactly the brief's formulas:
`saved = original − compressed`, `percent = saved / original × 100`, `ratio = original / compressed`.

If the result is larger than the input, show an amber notice: "This file is too small or too random to benefit. NanoZip kept it in stored mode."

## 3. Huffman Lab (`/analyze`)

| Panel | Details |
|---|---|
| Input | Upload a file or type text (limit large files to a sampled first MB for display) |
| Frequency histogram | Sorted bars, hover shows byte, char, count, percent |
| Code table | Symbol, frequency, code length, code, bits used; sort and filter; export CSV/JSON |
| Tree viewer | SVG, zoom and pan, left edge 0, right edge 1, leaf labels, path highlight on hover |
| Step builder | Play / pause / step / reset, speed slider; each step highlights the two merged nodes and the priority queue contents |
| Playground | Type a string → see each character's code and the concatenated bits, grouped into bytes |
| Metrics | Entropy, average code length, efficiency, fixed 8-bit total vs Huffman total |
| Hex viewer | Annotated first bytes of a `.nzip` (magic, flags, sizes, CRC, table) |

Large alphabets: collapse leaves under a threshold into "others" in the tree view, but keep the table complete.

## 4. History page

Table with search and sort; columns: time, operation, name, original, compressed, % saved, algorithm. Row actions: re-download (if still within TTL), delete. "Clear all" asks for confirmation.

## 5. Benchmark page

Upload a file or press "Run sample corpus". Bar charts (SVG): compressed size per tool, compress time, decompress time. Notes any tool that is missing from the machine.

## 6. Learn page

Sections: what is compression, lossless vs lossy, frequencies, building the tree, canonical codes, why tiny files grow, limits. Each section embeds a small interactive widget reusing Lab components.

## 7. Visual identity

| Element | Choice |
|---|---|
| Name | NanoZip |
| Tagline | Small files. Zero loss. |
| Logo | Compact "NZ" monogram binary tree glyph (SVG), subtle float + hover sparkle |
| Primary color | Indigo `#4F46E5` (`#818CF8` in dark mode) |
| Accent | Teal `#14B8A6` for savings, amber `#F59E0B` for warnings, red `#EF4444` for errors |
| Neutrals | Zinc/obsidian scale; true black dark-mode background `#000000` with dark charcoal glass panels (`#0C0C0F` / `#141418`) |
| Glassmorphism | Fixed 4-blob pastel/glow aurora canvas (`transform`/`opacity` loops + subtle inline SVG grain) beneath `backdrop-filter: blur(20px) saturate(165%)` top-level cards and `blur(24px) saturate(180%)` floating sticky header, with `@supports not (backdrop-filter: blur(1px))` opaque fallback |
| Contrast | Text contrast >= 4.5:1 on every frosted glass panel in both themes |
| Fonts | System UI stack for text, `ui-monospace` for codes and bits |
| Style | Rounded 14px glass cards, generous bottom spacing above dock, soft layered shadows |

### Theme Initialization (Zero-Flash Dark Mode)

1. `web/js/theme-init.js` loads synchronously as a classic script (`no defer`, `no module`) in `<head>` **before** all stylesheets, immediately sets `html.classList.add("no-transitions")`, reads `localStorage["nanozip-theme"]` (wrapped in `try/catch`) with `matchMedia("(prefers-color-scheme: dark)")` fallback, and assigns `document.documentElement.dataset.theme` + `style.colorScheme`.
2. `web/css/base.css` sets dark CSS variables under both `:root[data-theme="dark"]` and `@media (prefers-color-scheme: dark) { :root:not([data-theme="light"]) { ... } }`, sets solid `background-color` on `html`, enables `@view-transition { navigation: auto; }`, and suppresses transitions while `html.no-transitions` is set.
3. `web/js/theme.js` syncs `#theme-toggle` on load and removes `no-transitions` via double `requestAnimationFrame` after `DOMContentLoaded` so color crossfades run only on explicit toggle clicks.

### Motion Rules & Reduced Motion

- Animate **only `transform` and `opacity`** (`auroraDrift1..4`, staggered `riseIn` via CSS `--i`, sliding `.nav-pill`, cursor spotlight via `--mx`/`--my`, button shimmer sweep, dropzone breathe/bob, progress flow, count-up stat tiles, histogram `scaleY` stagger, tree SVG `stroke-dashoffset` edge draw & merge node pulse).
- Avoid nesting `backdrop-filter` inside child elements to sustain 60 fps scrolling.
- Under `@media (prefers-reduced-motion: reduce)`, drifting blobs, spotlight, shimmer sweep, idle dropzone bob, logo float, node pulse, and number count-up are disabled, leaving clean opacity state changes.

### Mobile-First Breakpoints, Layout & Gestures

- **Viewport & safe areas**: Every page includes `<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">` and applies `env(safe-area-inset-*)` padding on the header, main bottom gutter, sticky mobile CTA bar, toasts, and bottom-sheet modals.
- **Mobile-first breakpoints**: Base styles target small phones (`>= 320px`) with zero horizontal page scroll (`scrollWidth <= innerWidth`), scaling upward via `min-width`: `480px` (large phone), `768px` (tablet & desktop header bar), `1024px` (laptop), `1280px` (wide).
- **Navigation**: Under `768px`, links collapse into a frosted slide-down sheet (`#mobile-nav-drawer` with `aria-expanded`, `aria-controls`, focus trap, body scroll lock, outside-tap & Escape dismissal, and `>= 48px` links). At `>= 768px`, the horizontal nav bar + sliding pill restore automatically.
- **Touch & input ergonomics**: All interactive controls meet `>= 44x44` CSS px (`touch-action: manipulation`, `-webkit-tap-highlight-color: transparent`); inputs/selects/textareas use `font-size >= 16px` to prevent iOS Safari focus zoom; hover spotlight and hover-only styles are gated inside `@media (hover: hover) and (pointer: fine)`; dropzone shows *"Tap to choose files"* on touch devices and drag copy on fine pointers.
- **Responsive tables & charts**: Under `640px`, History rows stack into cards with a bottom-sheet Clear-All confirmation (`max-height: 85dvh`); Huffman Lab hides detail columns (`Byte`, `Total Bits`) behind a toggle under `480px` with sticky first column; Benchmark SVG bar charts use `viewBox` + compact mobile tool labels plus a *Table View Only* toggle.
- **Tree touch gestures**: `.tree-viewport` uses `touch-action: none` with Pointer Events for one-finger drag pan, two-finger pinch zoom, double-tap fit reset, `+`/`-`/`Fit` buttons, and automatic fit-to-width on load and resize/orientation change.
- **Mobile GPU budget**: Under `768px`, blur drops (`--glass-blur: 12px`), aurora simplifies to 2 blobs, and child tiles/tables stay flat translucent surfaces without nested `backdrop-filter`.

## 8. Frontend code structure

```
web/
├── index.html …            # one HTML file per page (+ theme-init.js first in <head>)
├── css/
│   ├── base.css            # tokens, dark mode, @view-transition, reset, typography
│   ├── glass.css           # aurora background, glass panels, spotlight, nav pill, fallbacks
│   ├── motion.css          # transform/opacity keyframes, stagger, Lab animations, reduced motion
│   ├── components.css      # header/footer, cards, buttons, dropzone, progress, tiles
│   └── pages.css           # page layouts, charts, tables, lab inspectors
├── js/
│   ├── theme-init.js       # sync blocking pre-paint theme setter (<head>)
│   ├── theme.js            # toggle handler & post-paint transition unlock
│   ├── fx.js               # stagger (--i), spotlight (--mx/--my), nav pill, count-up
│   ├── api.js              # fetch wrappers, error mapping
│   ├── events.js           # SSE helper with reconnect
│   ├── dropzone.js
│   ├── stats.js            # formatting only (bytes, %, ratio)
│   ├── tree-view.js        # SVG tree layout, animations & row highlight sync
│   ├── histogram.js
│   ├── charts.js           # simple SVG bar charts
│   └── pages/ home.js analyze.js history.js benchmark.js learn.js
└── assets/ logo.svg favicon.svg icons/
```

Rules: strict CSP (`no inline <script>`, `no inline <style>`, `no style="..."` attributes, `no inline event handlers`), escape all filenames via `textContent`, no external CDNs.

## 9. UX states

Every async action needs: idle, loading, success, error, and cancelled states. Errors display the API `message` and `hint` and never a raw stack trace.

## 10. Accessibility

- All controls reachable by keyboard; visible focus ring.
- Progress uses `role="progressbar"` with `aria-valuenow`.
- Tree and chart have text alternatives (table view toggle).
- Color is never the only signal; contrast ratio ≥ 4.5:1.
- Respect `prefers-reduced-motion` by disabling tree animation.

## 11. Browser support

Latest Safari, Chrome, Firefox, Edge. Uses `fetch`, `EventSource`, ES modules, and SVG only.

## 12. Frontend acceptance checklist

- [x] Drag and drop works for one file and for multiple files (with "Tap to choose files" on touch screens).
- [x] Progress updates and Cancel stops the job.
- [x] Result stats match CLI output for the same file.
- [x] Downloaded `.nzip` decompresses identically in the CLI.
- [x] Tree builder animation matches the code table; hovering code rows highlights the matching path; pinch/pan/double-tap & Fit controls work on touch viewports.
- [x] Dark mode renders with zero light flash on cold load/navigation (including Slow 3G).
- [x] Zero horizontal overflow (`scrollWidth <= innerWidth`) across `320px–1440px`, `>= 44x44` tap targets, and responsive History cards / Benchmark Table toggle work.
- [x] Reduced motion (`prefers-reduced-motion: reduce`) disables ambient/spotlight/shimmer animations.
- [x] Strict CSP holds: zero inline `<script>`, zero inline `style`, zero external CDNs.
- [x] No request ever targets port 5000 or 7000.
