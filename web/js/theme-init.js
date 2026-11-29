(function () {
  var root = document.documentElement;
  root.classList.add("no-transitions");
  var theme = "";
  try {
    theme = localStorage.getItem("nanozip-theme") || "";
  } catch (e) {}
  if (theme !== "light" && theme !== "dark") {
    theme =
      window.matchMedia && window.matchMedia("(prefers-color-scheme: dark)").matches
        ? "dark"
        : "light";
  }
  root.dataset.theme = theme;
  root.style.colorScheme = theme;
})();
