"use strict";

(function () {
  const DISC_DIR = "/disc";
  const SAVE_DIR = "/saves";
  const DEFAULT_CARD = "card1.mcr";
  const ACCEPTED_DISC_EXT = [".cue", ".bin", ".iso"];
  const ACCEPTED_SAVE_EXT = [".mcr", ".mcd", ".srm"];

  const logEl = document.getElementById("console-log");
  const discStatusEl = document.getElementById("disc-status");
  const savesStatusEl = document.getElementById("saves-status");
  const discListEl = document.getElementById("disc-files");
  const dropZoneEl = document.getElementById("drop-zone");
  const dropOverlayEl = document.getElementById("drop-overlay");
  const discInputEl = document.getElementById("disc-input");
  const importSaveEl = document.getElementById("import-save");
  const exportSaveEl = document.getElementById("export-save");
  const syncSavesEl = document.getElementById("sync-saves");

  function appendLog(line) {
    if (!logEl) {
      return;
    }
    logEl.textContent += line + "\n";
    logEl.scrollTop = logEl.scrollHeight;
  }

  function setPill(el, text, ok) {
    if (!el) {
      return;
    }
    el.textContent = text;
    el.className = ok ? "pill pill-ok" : "pill pill-muted";
  }

  function hasExtension(name, allowed) {
    const lower = name.toLowerCase();
    return allowed.some((ext) => lower.endsWith(ext));
  }

  function ensureDir(path) {
    if (!window.Module || !window.Module.FS) {
      return false;
    }
    try {
      window.Module.FS.mkdirTree(path);
      return true;
    } catch (err) {
      appendLog("FS error creating " + path + ": " + err);
      return false;
    }
  }

  function mountIDBFS() {
    if (!window.Module || !window.Module.FS || !window.Module.IDBFS) {
      setPill(savesStatusEl, "IDBFS: unavailable", false);
      return;
    }
    if (!ensureDir(SAVE_DIR)) {
      return;
    }
    try {
      window.Module.FS.mount(window.Module.IDBFS, { autoPersist: true }, SAVE_DIR);
      window.Module.FS.syncfs(true, function (err) {
        if (err) {
          setPill(savesStatusEl, "IDBFS: error", false);
          appendLog("IDBFS load error: " + err);
        } else {
          setPill(savesStatusEl, "IDBFS: ready", true);
          appendLog("Mounted persistent saves at " + SAVE_DIR);
        }
      });
    } catch (err) {
      setPill(savesStatusEl, "IDBFS: ready", true);
      appendLog("IDBFS mount skipped: " + err);
    }
  }

  function flushSaves() {
    if (!window.Module || !window.Module.FS) {
      return;
    }
    window.Module.FS.syncfs(false, function (err) {
      if (err) {
        setPill(savesStatusEl, "IDBFS: sync failed", false);
        appendLog("IDBFS save error: " + err);
      } else {
        setPill(savesStatusEl, "IDBFS: synced", true);
        appendLog("Synced " + SAVE_DIR + " to IndexedDB.");
      }
    });
  }

  async function writeDiscFiles(fileList) {
    const files = Array.from(fileList || []).filter((f) =>
      hasExtension(f.name, ACCEPTED_DISC_EXT)
    );
    if (files.length === 0) {
      appendLog("No supported disc files (.cue, .bin, .iso) selected.");
      return;
    }
    if (!ensureDir(DISC_DIR)) {
      appendLog("Runtime filesystem is not ready yet.");
      return;
    }
    discListEl.innerHTML = "";
    for (const file of files) {
      const data = new Uint8Array(await file.arrayBuffer());
      const target = DISC_DIR + "/" + file.name;
      window.Module.FS.writeFile(target, data);
      const li = document.createElement("li");
      li.textContent = target + " (" + file.size.toLocaleString() + " bytes)";
      discListEl.appendChild(li);
      appendLog("Loaded local disc file: " + target);
    }
    setPill(discStatusEl, files.length + " disc file(s) staged", true);
    dropOverlayEl.classList.add("hidden");
  }

  async function importSaveFile(file) {
    if (!file || !hasExtension(file.name, ACCEPTED_SAVE_EXT)) {
      appendLog("Select a .mcr, .mcd, or .srm memory card file.");
      return;
    }
    if (!ensureDir(SAVE_DIR)) {
      return;
    }
    const target = SAVE_DIR + "/" + file.name;
    const data = new Uint8Array(await file.arrayBuffer());
    window.Module.FS.writeFile(target, data);
    appendLog("Imported memory card: " + target);
    flushSaves();
  }

  function exportSaveFile() {
    if (!window.Module || !window.Module.FS) {
      appendLog("Runtime filesystem is not ready yet.");
      return;
    }
    let candidates = [];
    try {
      candidates = window.Module.FS.readdir(SAVE_DIR).filter((name) =>
        hasExtension(name, ACCEPTED_SAVE_EXT)
      );
    } catch (err) {
      appendLog("Cannot read " + SAVE_DIR + ": " + err);
      return;
    }
    const chosen = candidates.includes(DEFAULT_CARD) ? DEFAULT_CARD : candidates[0];
    if (!chosen) {
      appendLog("No memory card files found in " + SAVE_DIR + ".");
      return;
    }
    const bytes = window.Module.FS.readFile(SAVE_DIR + "/" + chosen);
    const blob = new Blob([bytes], { type: "application/octet-stream" });
    const url = URL.createObjectURL(blob);
    const link = document.createElement("a");
    link.href = url;
    link.download = chosen;
    link.click();
    URL.revokeObjectURL(url);
    appendLog("Exported memory card: " + chosen);
  }

  window.Module = {
    canvas: document.getElementById("canvas"),
    print: appendLog,
    printErr: function (text) {
      appendLog("[stderr] " + text);
    },
    preRun: [mountIDBFS],
  };

  if (discInputEl) {
    discInputEl.addEventListener("change", function () {
      writeDiscFiles(discInputEl.files);
    });
  }
  if (importSaveEl) {
    importSaveEl.addEventListener("change", function () {
      if (importSaveEl.files && importSaveEl.files[0]) {
        importSaveFile(importSaveEl.files[0]);
      }
    });
  }
  if (exportSaveEl) {
    exportSaveEl.addEventListener("click", exportSaveFile);
  }
  if (syncSavesEl) {
    syncSavesEl.addEventListener("click", flushSaves);
  }
  if (dropZoneEl) {
    dropZoneEl.addEventListener("dragover", function (event) {
      event.preventDefault();
      dropZoneEl.classList.add("drag-over");
    });
    dropZoneEl.addEventListener("dragleave", function () {
      dropZoneEl.classList.remove("drag-over");
    });
    dropZoneEl.addEventListener("drop", function (event) {
      event.preventDefault();
      dropZoneEl.classList.remove("drag-over");
      if (event.dataTransfer && event.dataTransfer.files) {
        writeDiscFiles(event.dataTransfer.files);
      }
    });
  }
})();
