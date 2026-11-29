#!/usr/bin/env python3
"""Verify strict CSP hygiene, dark-mode theme-init ordering, and CSS guards across web/."""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
WEB = ROOT / "web"

HTML_PAGES = ["index.html", "analyze.html", "history.html", "benchmark.html", "learn.html"]


def fail(msg: str) -> None:
    print(f"FAIL: {msg}", file=sys.stderr)
    sys.exit(1)


def main() -> None:
    for name in HTML_PAGES:
        p = WEB / name
        text = p.read_text(encoding="utf-8")

        if "<style" in text.lower():
            fail(f"{name} contains inline <style>")
        if re.search(r"\sstyle\s*=", text, re.IGNORECASE):
            fail(f"{name} contains inline style= attribute (violates strict CSP style-src 'self')")
        if re.search(r"\son[a-z]+\s*=", text, re.IGNORECASE):
            fail(f"{name} contains inline event handler")
        if re.search(r"https?://", text, re.IGNORECASE):
            fail(f"{name} contains external HTTP/HTTPS URL")
        if 'name="color-scheme"' not in text:
            fail(f"{name} missing <meta name=\"color-scheme\">")
        if 'viewport-fit=cover' not in text:
            fail(f"{name} missing viewport-fit=cover in viewport meta tag")
        if 'name="theme-color"' not in text:
            fail(f"{name} missing <meta name=\"theme-color\">")

        init_idx = text.find('<script src="/js/theme-init.js"></script>')
        css_idx = text.find('<link rel="stylesheet"')
        if init_idx == -1:
            fail(f"{name} missing synchronous <script src=\"/js/theme-init.js\"></script>")
        if css_idx == -1 or init_idx > css_idx:
            fail(f"{name} must load theme-init.js BEFORE any stylesheet")

        # Ensure no inline <script> body anywhere
        for m in re.finditer(r"<script\b([^>]*)>(.*?)</script>", text, re.IGNORECASE | re.DOTALL):
            attrs, body = m.group(1), m.group(2).strip()
            if body or "src=" not in attrs:
                fail(f"{name} contains non-external or inline <script>")

        for css_ref in ("/css/base.css", "/css/glass.css", "/css/motion.css", "/css/components.css", "/css/pages.css"):
            if css_ref not in text:
                fail(f"{name} missing stylesheet {css_ref}")

    base_css = (WEB / "css/base.css").read_text(encoding="utf-8")
    for req in (
        "@view-transition",
        ':root[data-theme="dark"]',
        "@media (prefers-color-scheme: dark)",
        ":root:not([data-theme=\"light\"])",
        "html.no-transitions",
        "@media (prefers-reduced-motion: reduce)",
    ):
        if req not in base_css:
            fail(f"base.css missing {req}")

    glass_css = (WEB / "css/glass.css").read_text(encoding="utf-8")
    if "@supports not (backdrop-filter: blur(1px))" not in glass_css:
        fail("glass.css missing @supports not (backdrop-filter: ...) fallback")

    motion_css = (WEB / "css/motion.css").read_text(encoding="utf-8")
    if "@media (prefers-reduced-motion: reduce)" not in motion_css:
        fail("motion.css missing prefers-reduced-motion media query")

    theme_init = (WEB / "js/theme-init.js").read_text(encoding="utf-8")
    if "nanozip-theme" not in theme_init or "no-transitions" not in theme_init:
        fail("theme-init.js missing nanozip-theme or no-transitions guard")

    for js_path in WEB.rglob("*.js"):
        js_txt = js_path.read_text(encoding="utf-8")
        cleaned = js_txt.replace("http://www.w3.org/2000/svg", "")
        if re.search(r"https?://", cleaned):
            fail(f"{js_path} contains external URL")
        if "innerHTML" in js_txt:
            fail(f"{js_path} uses innerHTML (must use textContent / DOM builders)")

    print("UI_CHECK_OK: All 5 HTML pages, CSS layers, and JS modules pass strict CSP & flash checks.")


if __name__ == "__main__":
    main()
