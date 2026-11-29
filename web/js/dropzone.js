export function setupDropzone({ zoneEl, inputEl, onFilesSelected }) {
  const activate = (on) => {
    zoneEl.classList.toggle("drag-over", on);
  };

  zoneEl.addEventListener("click", () => inputEl.click());
  zoneEl.addEventListener("keydown", (e) => {
    if (e.key === "Enter" || e.key === " ") {
      e.preventDefault();
      inputEl.click();
    }
  });

  zoneEl.addEventListener("dragover", (e) => {
    e.preventDefault();
    activate(true);
  });
  zoneEl.addEventListener("dragleave", () => activate(false));
  zoneEl.addEventListener("drop", (e) => {
    e.preventDefault();
    activate(false);
    if (e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files.length > 0) {
      onFilesSelected(Array.from(e.dataTransfer.files));
    }
  });

  inputEl.addEventListener("change", () => {
    if (inputEl.files && inputEl.files.length > 0) {
      onFilesSelected(Array.from(inputEl.files));
    }
  });
}
