const NAV_PREV_KEY = "nanozip-nav-prev";

export function prefersReducedMotion() {
  return Boolean(
    window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches
  );
}

export function isFinePointer() {
  return Boolean(
    window.matchMedia && window.matchMedia("(hover: hover) and (pointer: fine)").matches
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
  if (prefersReducedMotion() || !isFinePointer()) return;
  const targets = root.querySelectorAll(".card, .btn, .dropzone");
  targets.forEach((el) => {
    if (el.dataset.spotlightBound) return;
    el.dataset.spotlightBound = "1";
    let rafId = 0;
    let nextX = "50%";
    let nextY = "50%";
    el.addEventListener("pointermove", (e) => {
      if (e.pointerType !== "mouse") return;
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

let updateNavPillFn = null;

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
    const style = window.getComputedStyle(nav);
    if (style.display === "none") {
      pill.style.opacity = "0";
      return;
    }
    const navRect = nav.getBoundingClientRect();
    const r = target.getBoundingClientRect();
    if (r.width === 0 || r.height === 0) return;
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

  updateNavPillFn = (animate = false) => moveTo(active, animate);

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
    if (isFinePointer()) {
      link.addEventListener("mouseenter", () => moveTo(link, true));
    }
    link.addEventListener("focus", () => moveTo(link, true));
    link.addEventListener("click", () => {
      try {
        sessionStorage.setItem(NAV_PREV_KEY, active.getAttribute("href") || "");
      } catch {}
    });
  }
  if (isFinePointer()) {
    nav.addEventListener("mouseleave", () => moveTo(active, true));
  }
  window.addEventListener("resize", () => moveTo(active, false), { passive: true });
}

export function initMobileNav() {
  const menuBtn = document.getElementById("nav-menu-btn");
  const drawer = document.getElementById("mobile-nav-drawer");
  const backdrop = document.getElementById("nav-backdrop");
  if (!menuBtn || !drawer) return;

  const links = Array.from(drawer.querySelectorAll("a"));

  const close = (restoreFocus = false) => {
    if (!drawer.classList.contains("nav-open")) return;
    drawer.classList.remove("nav-open");
    if (backdrop) backdrop.classList.add("hidden");
    document.body.classList.remove("nav-scroll-lock");
    menuBtn.setAttribute("aria-expanded", "false");
    menuBtn.setAttribute("aria-label", "Open navigation menu");
    if (updateNavPillFn) updateNavPillFn(false);
    if (restoreFocus) menuBtn.focus();
  };

  const open = () => {
    drawer.classList.add("nav-open");
    if (backdrop) backdrop.classList.remove("hidden");
    document.body.classList.add("nav-scroll-lock");
    menuBtn.setAttribute("aria-expanded", "true");
    menuBtn.setAttribute("aria-label", "Close navigation menu");
    requestAnimationFrame(() => {
      if (updateNavPillFn) updateNavPillFn(false);
    });
    if (links[0]) links[0].focus();
  };

  menuBtn.addEventListener("click", () => {
    if (drawer.classList.contains("nav-open")) {
      close(false);
    } else {
      open();
    }
  });

  if (backdrop) {
    backdrop.addEventListener("click", () => close(true));
  }

  for (const l of links) {
    l.addEventListener("click", () => close(false));
  }

  document.addEventListener("keydown", (e) => {
    if (!drawer.classList.contains("nav-open")) return;
    if (e.key === "Escape") {
      e.preventDefault();
      close(true);
      return;
    }
    if (e.key === "Tab") {
      const focusables = [menuBtn, ...links];
      const idx = focusables.indexOf(document.activeElement);
      if (e.shiftKey) {
        if (idx <= 0) {
          e.preventDefault();
          focusables[focusables.length - 1].focus();
        }
      } else if (idx === focusables.length - 1 || idx === -1) {
        e.preventDefault();
        focusables[0].focus();
      }
    }
  });

  window.addEventListener(
    "resize",
    () => {
      if (window.innerWidth >= 768) {
        close(false);
      }
    },
    { passive: true }
  );
}

function attachSwipeDismiss(el, onDismiss) {
  let startX = 0;
  let startY = 0;
  let tracking = false;
  el.addEventListener("pointerdown", (e) => {
    if (e.pointerType === "mouse" && e.button !== 0) return;
    startX = e.clientX;
    startY = e.clientY;
    tracking = true;
  });
  el.addEventListener("pointermove", (e) => {
    if (!tracking) return;
    const dx = e.clientX - startX;
    const dy = e.clientY - startY;
    if (Math.abs(dx) > 12 || dy > 12) {
      el.style.transform = `translate3d(${dx.toFixed(0)}px, ${Math.max(0, dy).toFixed(0)}px, 0)`;
      el.style.opacity = String(Math.max(0.2, 1 - Math.abs(dx) / 220));
    }
  });
  const end = (e) => {
    if (!tracking) return;
    tracking = false;
    const dx = e.clientX - startX;
    const dy = e.clientY - startY;
    if (Math.abs(dx) > 90 || dy > 65) {
      onDismiss();
    } else {
      el.style.transform = "";
      el.style.opacity = "";
    }
  };
  el.addEventListener("pointerup", end);
  el.addEventListener("pointercancel", () => {
    tracking = false;
    el.style.transform = "";
    el.style.opacity = "";
  });
}

export function showToast(message, variant = "info", durationMs = 4500) {
  let region = document.getElementById("toast-region");
  if (!region) {
    region = document.createElement("div");
    region.id = "toast-region";
    region.className = "toast-region";
    region.setAttribute("aria-live", "polite");
    document.body.appendChild(region);
  }

  const item = document.createElement("div");
  item.className = `toast-item notice-${variant}`;
  item.setAttribute("role", variant === "error" ? "alert" : "status");

  const txt = document.createElement("span");
  txt.textContent = message;

  const closeBtn = document.createElement("button");
  closeBtn.type = "button";
  closeBtn.className = "btn btn-sm toast-close";
  closeBtn.setAttribute("aria-label", "Dismiss notification");
  closeBtn.textContent = "×";

  const dismiss = () => {
    item.remove();
  };
  closeBtn.addEventListener("click", dismiss);
  attachSwipeDismiss(item, dismiss);

  item.append(txt, closeBtn);
  region.appendChild(item);

  if (durationMs > 0) {
    setTimeout(dismiss, durationMs);
  }
}

export function enableNoticeSwipe(noticeEl) {
  if (!noticeEl || noticeEl.dataset.swipeBound) return;
  noticeEl.dataset.swipeBound = "1";
  attachSwipeDismiss(noticeEl, () => {
    noticeEl.classList.add("hidden");
    noticeEl.style.transform = "";
    noticeEl.style.opacity = "";
  });
}

export function openConfirmSheet({ title, message, confirmLabel = "Confirm", onConfirm }) {
  const prevFocus = document.activeElement;
  const backdrop = document.createElement("div");
  backdrop.className = "modal-backdrop";

  const sheet = document.createElement("div");
  sheet.className = "modal-sheet";
  sheet.setAttribute("role", "dialog");
  sheet.setAttribute("aria-modal", "true");
  sheet.setAttribute("aria-labelledby", "confirm-sheet-title");

  const handle = document.createElement("div");
  handle.className = "modal-handle";
  handle.setAttribute("aria-hidden", "true");

  const h2 = document.createElement("h2");
  h2.id = "confirm-sheet-title";
  h2.textContent = title;

  const p = document.createElement("p");
  p.className = "muted";
  p.textContent = message;

  const actions = document.createElement("div");
  actions.className = "modal-actions";

  const cancelBtn = document.createElement("button");
  cancelBtn.type = "button";
  cancelBtn.className = "btn btn-sm btn-block-mobile";
  cancelBtn.textContent = "Cancel";

  const okBtn = document.createElement("button");
  okBtn.type = "button";
  okBtn.className = "btn btn-sm btn-danger btn-block-mobile";
  okBtn.textContent = confirmLabel;

  actions.append(cancelBtn, okBtn);
  sheet.append(handle, h2, p, actions);
  backdrop.appendChild(sheet);
  document.body.appendChild(backdrop);
  document.body.classList.add("modal-open");

  const cleanup = () => {
    document.body.classList.remove("modal-open");
    backdrop.remove();
    document.removeEventListener("keydown", onKey);
    if (prevFocus && typeof prevFocus.focus === "function") {
      prevFocus.focus();
    }
  };

  const onKey = (e) => {
    if (e.key === "Escape") {
      e.preventDefault();
      cleanup();
    } else if (e.key === "Tab") {
      if (e.shiftKey && document.activeElement === cancelBtn) {
        e.preventDefault();
        okBtn.focus();
      } else if (!e.shiftKey && document.activeElement === okBtn) {
        e.preventDefault();
        cancelBtn.focus();
      }
    }
  };

  cancelBtn.addEventListener("click", cleanup);
  backdrop.addEventListener("click", (e) => {
    if (e.target === backdrop) cleanup();
  });
  okBtn.addEventListener("click", async () => {
    cleanup();
    if (onConfirm) await onConfirm();
  });

  // Swipe handle/sheet down to close on mobile
  let startY = 0;
  let dragging = false;
  sheet.addEventListener("pointerdown", (e) => {
    if (e.target.closest("button")) return;
    startY = e.clientY;
    dragging = true;
  });
  sheet.addEventListener("pointermove", (e) => {
    if (!dragging) return;
    const dy = Math.max(0, e.clientY - startY);
    sheet.style.transform = `translate3d(0, ${dy.toFixed(0)}px, 0)`;
  });
  sheet.addEventListener("pointerup", (e) => {
    if (!dragging) return;
    dragging = false;
    if (e.clientY - startY > 90) {
      cleanup();
    } else {
      sheet.style.transform = "";
    }
  });

  document.addEventListener("keydown", onKey);
  cancelBtn.focus();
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
    initMobileNav();
    initNavPill();
  };
  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", run, { once: true });
  } else {
    run();
  }
}

initCommonFx();
