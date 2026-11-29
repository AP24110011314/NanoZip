const STORAGE_KEY = "nanozip-theme";

function syncToggleButton(theme) {
  const btn = document.getElementById("theme-toggle");
  if (btn) {
    btn.textContent = theme === "dark" ? "Light mode" : "Dark mode";
    btn.setAttribute("aria-pressed", theme === "dark" ? "true" : "false");
  }
}

function enableTransitionsAfterPaint() {
  const release = () => {
    requestAnimationFrame(() => {
      requestAnimationFrame(() => {
        document.documentElement.classList.remove("no-transitions");
      });
    });
  };
  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", release, { once: true });
  } else {
    release();
  }
}

export function initTheme() {
  const root = document.documentElement;
  const current = root.dataset.theme === "dark" ? "dark" : "light";
  syncToggleButton(current);
  enableTransitionsAfterPaint();

  const btn = document.getElementById("theme-toggle");
  if (btn) {
    btn.addEventListener("click", () => {
      const next = root.dataset.theme === "dark" ? "light" : "dark";
      root.dataset.theme = next;
      root.style.colorScheme = next;
      try {
        localStorage.setItem(STORAGE_KEY, next);
      } catch {}
      syncToggleButton(next);
    });
  }
}
