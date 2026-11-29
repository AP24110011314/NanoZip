const NAV_PREV_KEY = "nanozip-nav-prev";

export function prefersReducedMotion() {
  return Boolean(
    window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches
  );
}

export function initStagger(root = document) {
  const reduced = prefersReducedMotion();
  const targets = root.querySelectorAll(".hero, .card, .stat-tile");
  targets.forEach((el, idx) => {
    el.style.setProperty("--i", String(Math.min(idx, 12)));
    if (!reduced) {
      el.classList.add("stagger-ready");
    }
  });
}

export function initSpotlight(root = document) {
  if (prefersReducedMotion()) return;
  const targets = root.querySelectorAll(".card, .btn, .dropzone");
  targets.forEach((el) => {
    if (el.dataset.spotlightBound) return;
    el.dataset.spotlightBound = "1";
    let rafId = 0;
    let nextX = "50%";
    let nextY = "50%";
    el.addEventListener("pointermove", (e) => {
      const rect = el.getBoundingClientRect();
      nextX = `${(e.clientX - rect.left).toFixed(1)}px`;
      nextY = `${(e.clientY - rect.top).toFixed(1)}px`;
      if (!rafId) {
        rafId = requestAnimationFrame(() => {
          el.style.setProperty("--mx", nextX);
          el.style.setProperty("--my", nextY);
          rafId = 0;
        });
      }
    });
  });
}

export function initNavPill() {
  const nav = document.querySelector(".nav-links");
  if (!nav) return;
  const links = Array.from(nav.querySelectorAll(".nav-link"));
  const active = links.find((l) => l.classList.contains("active")) || links[0];
  if (!active) return;

  let pill = nav.querySelector(".nav-pill");
  if (!pill) {
    pill = document.createElement("span");
    pill.className = "nav-pill";
    pill.setAttribute("aria-hidden", "true");
    nav.prepend(pill);
  }

  const moveTo = (target, animate = true) => {
    const navRect = nav.getBoundingClientRect();
    const r = target.getBoundingClientRect();
    const x = r.left - navRect.left;
    const y = r.top - navRect.top;
    if (!animate || prefersReducedMotion()) {
      const prevTrans = pill.style.transition;
      pill.style.transition = "none";
      pill.style.width = `${r.width.toFixed(1)}px`;
      pill.style.height = `${r.height.toFixed(1)}px`;
      pill.style.transform = `translate3d(${x.toFixed(1)}px, ${y.toFixed(1)}px, 0)`;
      pill.style.opacity = "1";
      void pill.offsetWidth;
      pill.style.transition = prevTrans;
    } else {
      pill.style.width = `${r.width.toFixed(1)}px`;
      pill.style.height = `${r.height.toFixed(1)}px`;
      pill.style.transform = `translate3d(${x.toFixed(1)}px, ${y.toFixed(1)}px, 0)`;
      pill.style.opacity = "1";
    }
  };

  let startedFromPrev = false;
  try {
    const prevHref = sessionStorage.getItem(NAV_PREV_KEY);
    sessionStorage.removeItem(NAV_PREV_KEY);
    if (prevHref) {
      const prevEl = links.find((l) => l.getAttribute("href") === prevHref);
      if (prevEl && prevEl !== active) {
        moveTo(prevEl, false);
        requestAnimationFrame(() => moveTo(active, true));
        startedFromPrev = true;
      }
    }
  } catch {}

  if (!startedFromPrev) {
    moveTo(active, false);
  }

  for (const link of links) {
    link.addEventListener("mouseenter", () => moveTo(link, true));
    link.addEventListener("focus", () => moveTo(link, true));
    link.addEventListener("click", () => {
      try {
        sessionStorage.setItem(NAV_PREV_KEY, active.getAttribute("href") || "");
      } catch {}
    });
  }
  nav.addEventListener("mouseleave", () => moveTo(active, true));
  window.addEventListener("resize", () => moveTo(active, false), { passive: true });
}

export function animateCountUp(el, targetVal, formatter, durationMs = 520) {
  if (!el) return;
  const target = Number(targetVal) || 0;
  if (prefersReducedMotion() || durationMs <= 0) {
    el.textContent = formatter(target);
    return;
  }
  const start = performance.now();
  const step = (now) => {
    const p = Math.min(1, (now - start) / durationMs);
    const eased = 1 - Math.pow(1 - p, 3);
    el.textContent = formatter(target * eased);
    if (p < 1) {
      requestAnimationFrame(step);
    } else {
      el.textContent = formatter(target);
    }
  };
  requestAnimationFrame(step);
}

export function initCommonFx() {
  const run = () => {
    initStagger();
    initSpotlight();
    initNavPill();
  };
  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", run, { once: true });
  } else {
    run();
  }
}

initCommonFx();
