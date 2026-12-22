"use strict";

(function () {
  const DISC_DIR = "/disc";
  const MODS_DIR = "/mods";
  const CATALOGS_DIR = "/catalogs";
  const ACCEPTED_DISC_EXT = [".7z", ".zip", ".cue", ".bin", ".iso", ".bfs"];
  const ACCEPTED_SAVE_EXT = [".mcr", ".mcd", ".srm", ".bof3save"];
  const SOURCES = window.BOF3Sources;
  const EXTRACTOR = window.BOF3ArchiveExtractor;

  let saveDir = "/saves";
  let defaultCard = "card1.mcr";
  let saveBackend = "idbfs";
  let activeConfig = null;
  let sourcesReady = false;

  const logEl = document.getElementById("console-log");
  const sourcesStatusEl = document.getElementById("sources-status");
  const discStatusEl = document.getElementById("disc-status");
  const savesStatusEl = document.getElementById("saves-status");
  const discListEl = document.getElementById("disc-files");
  const modsListEl = document.getElementById("mods-list");
  const progressWrapEl = document.getElementById("progress-wrap");
  const progressLabelEl = document.getElementById("progress-label");
  const progressPctEl = document.getElementById("progress-pct");
  const progressEl = document.getElementById("load-progress");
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

  function setProgress(label, received, total, fromCache) {
    if (!progressWrapEl || !progressEl || !progressLabelEl || !progressPctEl) {
      return;
    }
    progressWrapEl.classList.remove("hidden");
    const suffix = fromCache ? " (cached)" : "";
    progressLabelEl.textContent = label + suffix;
    if (total > 0) {
      const pct = Math.min(100, Math.round((received / total) * 100));
      progressEl.value = pct;
      progressPctEl.textContent = pct + "%";
    } else {
      progressEl.removeAttribute("value");
      progressPctEl.textContent = Math.round(received / 1024) + " KiB";
    }
  }

  function hideProgress() {
    if (progressWrapEl) {
      progressWrapEl.classList.add("hidden");
    }
  }

  function hasExtension(name, allowed) {
    const lower = name.toLowerCase();
    return allowed.some((ext) => lower.endsWith(ext));
  }

  function fileNameFromURL(url, fallback) {
    try {
      const clean = url.split("?")[0].split("#")[0];
      const base = clean.slice(clean.lastIndexOf("/") + 1);
      return base || fallback;
    } catch (err) {
      return fallback;
    }
  }

  function addListItem(listEl, text) {
    if (!listEl) {
      return;
    }
    const li = document.createElement("li");
    li.textContent = text;
    listEl.appendChild(li);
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
    if (saveBackend === "memory") {
      ensureDir(saveDir);
      setPill(savesStatusEl, "Saves: memory", true);
      appendLog("Using ephemeral in-memory saves at " + saveDir);
      return;
    }
    if (!window.Module || !window.Module.FS || !window.Module.IDBFS) {
      setPill(savesStatusEl, "IDBFS: unavailable", false);
      return;
    }
    if (!ensureDir(saveDir)) {
      return;
    }
    try {
      window.Module.FS.mount(window.Module.IDBFS, { autoPersist: true }, saveDir);
      window.Module.FS.syncfs(true, function (err) {
        if (err) {
          setPill(savesStatusEl, "IDBFS: error", false);
          appendLog("IDBFS load error: " + err);
        } else {
          setPill(savesStatusEl, "IDBFS: ready", true);
          appendLog("Mounted persistent saves at " + saveDir);
        }
      });
    } catch (err) {
      setPill(savesStatusEl, "IDBFS: ready", true);
      appendLog("IDBFS mount skipped: " + err);
    }
  }

  function flushSaves() {
    if (saveBackend === "memory") {
      appendLog("Memory backend active; use Export save to download.");
      return;
    }
    if (!window.Module || !window.Module.FS) {
      return;
    }
    window.Module.FS.syncfs(false, function (err) {
      if (err) {
        setPill(savesStatusEl, "IDBFS: sync failed", false);
        appendLog("IDBFS save error: " + err);
      } else {
        setPill(savesStatusEl, "IDBFS: synced", true);
        appendLog("Synced " + saveDir + " to IndexedDB.");
      }
    });
  }

  function reportMountedDisc(mount) {
    if (!mount) {
      return;
    }
    const targetLabel = mount.cuePath || mount.bfsPath || DISC_DIR;
    const cacheNote = mount.fromExtractedCache ? " (extracted cache hit)" : "";
    appendLog(
      "Mounted " +
        targetLabel +
        " [" +
        mount.format +
        ", " +
        mount.tracks.length +
        " track(s), " +
        mount.totalBytes.toLocaleString() +
        " bytes]" +
        cacheNote
    );
    setPill(discStatusEl, mount.tracks.length + " track(s) mounted", true);
    if (dropOverlayEl) {
      dropOverlayEl.classList.add("hidden");
    }
  }

  async function stageRemoteDisc(disc) {
    if (!SOURCES || (!disc.url && !disc.manifest)) {
      return;
    }
    if (!ensureDir(DISC_DIR)) {
      return;
    }
    discListEl.innerHTML = "";
    if (disc.manifest) {
      const manifestBytes = await SOURCES.fetchWithProgress(disc.manifest, {
        cacheMode: disc.cache,
        onProgress: function (recv, total, cached) {
          setProgress("disc manifest", recv, total, cached);
        },
      });
      const parsed = JSON.parse(new TextDecoder().decode(manifestBytes));
      if (!parsed || !Array.isArray(parsed.files)) {
        throw new Error("Disc manifest must contain a files array");
      }
      const stagedFiles = [];
      for (const item of parsed.files) {
        const name = item.name || fileNameFromURL(item.url, "disc.bin");
        const bytes = await SOURCES.fetchWithProgress(item.url, {
          cacheMode: disc.cache,
          sha256: item.sha256 || "",
          onProgress: function (recv, total, cached) {
            setProgress(name, recv, total, cached);
          },
        });
        const safeRel = EXTRACTOR ? EXTRACTOR.sanitizeArchivePath(name) : name;
        const target = DISC_DIR + "/" + safeRel;
        window.Module.FS.writeFile(target, bytes);
        stagedFiles.push({ rel: safeRel, path: target, bytes: bytes.byteLength });
        addListItem(discListEl, target + " (" + bytes.byteLength.toLocaleString() + " bytes)");
      }
      hideProgress();
      if (EXTRACTOR) {
        const mount = EXTRACTOR.resolveDiscMount(window.Module.FS, stagedFiles, {
          mountRoot: DISC_DIR,
          entryCue: disc.entry_cue || "",
        });
        reportMountedDisc({ ...mount, format: "manifest", fromExtractedCache: false });
      } else {
        setPill(discStatusEl, stagedFiles.length + " remote disc file(s) staged", true);
        if (dropOverlayEl) {
          dropOverlayEl.classList.add("hidden");
        }
      }
      return;
    }

    const name = fileNameFromURL(disc.url, "disc.iso");
    const bytes = await SOURCES.fetchWithProgress(disc.url, {
      cacheMode: disc.cache,
      sha256: disc.sha256 || "",
      onProgress: function (recv, total, cached) {
        setProgress(name, recv, total, cached);
      },
    });
    if (EXTRACTOR) {
      const mount = await EXTRACTOR.extractAndMountDisc({
        bytes,
        name,
        format: disc.format || "auto",
        sha256: disc.sha256 || "",
        entryCue: disc.entry_cue || "",
        extractorWasmUrl: disc.extractor_wasm_url || "",
        cacheMode: disc.cache,
        fs: window.Module.FS,
        mountRoot: DISC_DIR,
        onProgress: function (recv, total, cached) {
          setProgress("extract: " + name, recv, total, cached);
        },
      });
      for (const staged of mount.stagedFiles) {
        addListItem(discListEl, staged.path + " (" + staged.bytes.toLocaleString() + " bytes)");
      }
      hideProgress();
      reportMountedDisc(mount);
      return;
    }

    const target = DISC_DIR + "/" + name;
    window.Module.FS.writeFile(target, bytes);
    addListItem(discListEl, target + " (" + bytes.byteLength.toLocaleString() + " bytes)");
    hideProgress();
    setPill(discStatusEl, "1 remote disc file staged", true);
    if (dropOverlayEl) {
      dropOverlayEl.classList.add("hidden");
    }
  }

  async function stageRemoteModsAndCatalogs(config) {
    if (!SOURCES || !modsListEl) {
      return;
    }
    modsListEl.innerHTML = "";
    const enabledMods = config.mods.filter((m) => m.enabled);
    if (enabledMods.length > 0 && ensureDir(MODS_DIR)) {
      for (const mod of enabledMods) {
        const bytes = await SOURCES.fetchWithProgress(mod.url, {
          cacheMode: config.disc.cache,
          sha256: mod.sha256,
          onProgress: function (recv, total, cached) {
            setProgress("mod: " + mod.id, recv, total, cached);
          },
        });
        const name = fileNameFromURL(mod.url, mod.id + ".pk4");
        const target = MODS_DIR + "/" + name;
        window.Module.FS.writeFile(target, bytes);
        addListItem(modsListEl, "mod: " + mod.id + " -> " + target);
        appendLog("Staged mod: " + target);
      }
    }
    if (config.catalogs.length > 0 && ensureDir(CATALOGS_DIR)) {
      for (const cat of config.catalogs) {
        const bytes = await SOURCES.fetchWithProgress(cat.url, {
          cacheMode: config.disc.cache,
          sha256: cat.sha256,
          onProgress: function (recv, total, cached) {
            setProgress("catalog: " + cat.id, recv, total, cached);
          },
        });
        const target = CATALOGS_DIR + "/" + cat.id + ".toml";
        window.Module.FS.writeFile(target, bytes);
        addListItem(modsListEl, "catalog: " + cat.id + " -> " + target);
        appendLog("Staged catalog: " + target);
      }
    }
    hideProgress();
    if (enabledMods.length === 0 && config.catalogs.length === 0) {
      addListItem(modsListEl, "No enabled remote mods or catalogs.");
    }
  }

  async function applySourcesConfig() {
    if (!SOURCES || sourcesReady) {
      return;
    }
    sourcesReady = true;
    try {
      const result = await SOURCES.loadSourcesToml("./sources.toml");
      if (!result.found) {
        setPill(sourcesStatusEl, "sources.toml: local mode", false);
        appendLog("No ./sources.toml found; using local drag-and-drop / file picker.");
        return;
      }
      if (!result.config || result.errors.length > 0) {
        setPill(sourcesStatusEl, "sources.toml: invalid", false);
        for (const err of result.errors) {
          appendLog("sources.toml error: " + err);
        }
        return;
      }
      activeConfig = result.config;
      saveDir = activeConfig.saves.mount;
      defaultCard = activeConfig.saves.default_card;
      saveBackend = activeConfig.saves.backend;
      const runtimeArgs = SOURCES.buildRuntimeArgs(activeConfig.runtime);
      if (runtimeArgs.length > 0 && Array.isArray(window.Module.arguments)) {
        window.Module.arguments.push(...runtimeArgs);
      }
      appendLog(
        "Loaded sources.toml (schema=" +
          activeConfig.schema +
          ", renderer=" +
          activeConfig.runtime.renderer +
          ", locale=" +
          activeConfig.runtime.locale +
          ")."
      );
      setPill(sourcesStatusEl, "sources.toml: schema 1", true);
      await stageRemoteDisc(activeConfig.disc);
      await stageRemoteModsAndCatalogs(activeConfig);
    } catch (err) {
      hideProgress();
      setPill(sourcesStatusEl, "sources.toml: error", false);
      appendLog("Failed loading sources.toml: " + err);
    }
  }

  async function writeDiscFiles(fileList) {
    const files = Array.from(fileList || []).filter((f) =>
      hasExtension(f.name, ACCEPTED_DISC_EXT)
    );
    if (files.length === 0) {
      appendLog("No supported disc files (.7z, .zip, .cue, .bin, .iso, .bfs) selected.");
      return;
    }
    if (!ensureDir(DISC_DIR)) {
      appendLog("Runtime filesystem is not ready yet.");
      return;
    }
    discListEl.innerHTML = "";
    try {
      const stagedFiles = [];
      for (const file of files) {
        const data = new Uint8Array(await file.arrayBuffer());
        const fmt = EXTRACTOR ? EXTRACTOR.detectArchiveFormat(file.name, data, "auto") : "iso";
        if (EXTRACTOR && (fmt === "7z" || fmt === "zip")) {
          const mount = await EXTRACTOR.extractAndMountDisc({
            bytes: data,
            name: file.name,
            format: fmt,
            entryCue: activeConfig ? activeConfig.disc.entry_cue : "",
            extractorWasmUrl: activeConfig ? activeConfig.disc.extractor_wasm_url : "",
            cacheMode: activeConfig ? activeConfig.disc.cache : "indexeddb",
            fs: window.Module.FS,
            mountRoot: DISC_DIR,
            onProgress: function (recv, total, cached) {
              setProgress("extract: " + file.name, recv, total, cached);
            },
          });
          for (const staged of mount.stagedFiles) {
            addListItem(discListEl, staged.path + " (" + staged.bytes.toLocaleString() + " bytes)");
          }
          hideProgress();
          reportMountedDisc(mount);
          return;
        }
        const safeRel = EXTRACTOR ? EXTRACTOR.sanitizeArchivePath(file.name) : file.name;
        const target = DISC_DIR + "/" + safeRel;
        window.Module.FS.writeFile(target, data);
        stagedFiles.push({ rel: safeRel, path: target, bytes: data.byteLength });
        addListItem(discListEl, target + " (" + file.size.toLocaleString() + " bytes)");
        appendLog("Loaded local disc file: " + target);
      }
      if (EXTRACTOR) {
        const mount = EXTRACTOR.resolveDiscMount(window.Module.FS, stagedFiles, {
          mountRoot: DISC_DIR,
          entryCue: activeConfig ? activeConfig.disc.entry_cue : "",
        });
        reportMountedDisc({ ...mount, format: "local", fromExtractedCache: false });
      } else {
        setPill(discStatusEl, files.length + " disc file(s) staged", true);
        if (dropOverlayEl) {
          dropOverlayEl.classList.add("hidden");
        }
      }
    } catch (err) {
      hideProgress();
      setPill(discStatusEl, "Disc load error", false);
      appendLog("Disc load failed: " + err);
    }
  }

  async function importSaveFile(file) {
    if (!file || !hasExtension(file.name, ACCEPTED_SAVE_EXT)) {
      appendLog("Select a .mcr, .mcd, .srm, or .bof3save file.");
      return;
    }
    if (!ensureDir(saveDir)) {
      return;
    }
    const target = saveDir + "/" + file.name;
    const data = new Uint8Array(await file.arrayBuffer());
    window.Module.FS.writeFile(target, data);
    appendLog("Imported save file: " + target);
    flushSaves();
  }

  function exportSaveFile() {
    if (!window.Module || !window.Module.FS) {
      appendLog("Runtime filesystem is not ready yet.");
      return;
    }
    let candidates = [];
    try {
      candidates = window.Module.FS.readdir(saveDir).filter((name) =>
        hasExtension(name, ACCEPTED_SAVE_EXT)
      );
    } catch (err) {
      appendLog("Cannot read " + saveDir + ": " + err);
      return;
    }
    const chosen = candidates.includes(defaultCard) ? defaultCard : candidates[0];
    if (!chosen) {
      appendLog("No save files found in " + saveDir + ".");
      return;
    }
    const bytes = window.Module.FS.readFile(saveDir + "/" + chosen);
    const blob = new Blob([bytes], { type: "application/octet-stream" });
    const url = URL.createObjectURL(blob);
    const link = document.createElement("a");
    link.href = url;
    link.download = chosen;
    link.click();
    URL.revokeObjectURL(url);
    appendLog("Exported save file: " + chosen);
  }

  window.Module = {
    canvas: document.getElementById("canvas"),
    arguments: [],
    print: appendLog,
    printErr: function (text) {
      appendLog("[stderr] " + text);
    },
    preRun: [mountIDBFS],
    onRuntimeInitialized: function () {
      applySourcesConfig();
    },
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
