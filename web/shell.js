"use strict";

(function () {
  const DISC_DIR = "/disc";
  const MODS_DIR = "/mods";
  const CATALOGS_DIR = "/catalogs";
  const ACCEPTED_DISC_EXT = [".7z", ".zip", ".cue", ".bin", ".img", ".raw", ".iso", ".bfs"];
  const ACCEPTED_SAVE_EXT = [".mcr", ".mcd", ".srm", ".bof3save"];
  const SOURCES = window.BOF3Sources;
  const EXTRACTOR = window.BOF3ArchiveExtractor;

  let saveDir = "/saves";
  let defaultCard = "card1.mcr";
  let saveBackend = "idbfs";
  let activeConfig = null;
  let sourcesReady = false;
  let runtimeReady = false;
  let engineStarted = false;
  let configuredRuntimeArgs = [];
  let pendingLaunchMount = null;

  const canvasEl = document.getElementById("canvas");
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
  const overlayTitleEl = document.getElementById("overlay-title");
  const overlayHintEl = document.getElementById("overlay-hint");
  const discInputEl = document.getElementById("disc-input");
  const discFolderBtnEl = document.getElementById("disc-folder-btn");
  const discFolderInputEl = document.getElementById("disc-folder-input");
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

  function setPill(el, text, ok, isError) {
    if (!el) {
      return;
    }
    el.textContent = text;
    if (isError) {
      el.className = "pill pill-error";
    } else {
      el.className = ok ? "pill pill-ok" : "pill pill-muted";
    }
  }

  function setOverlayStatus(title, hint, isError) {
    if (dropOverlayEl) {
      dropOverlayEl.classList.remove("hidden");
      dropOverlayEl.classList.toggle("error", Boolean(isError));
    }
    if (overlayTitleEl && title !== undefined) {
      overlayTitleEl.textContent = title;
    }
    if (overlayHintEl && hint !== undefined) {
      overlayHintEl.textContent = hint;
    }
  }

  function hideOverlay() {
    if (dropOverlayEl) {
      dropOverlayEl.classList.remove("error");
      dropOverlayEl.classList.add("hidden");
    }
  }

  function resumeWebAudio() {
    try {
      const ctx = window.Module && window.Module.SDL3 && window.Module.SDL3.audioContext;
      if (ctx && ctx.state === "suspended" && typeof ctx.resume === "function") {
        ctx.resume().catch(function () {});
      }
    } catch (err) {
      // Ignore autoplay resume errors until the next user gesture.
    }
  }

  function parentDirOf(path) {
    const idx = path.lastIndexOf("/");
    return idx > 0 ? path.slice(0, idx) : "";
  }

  function sanitizeRelativePath(rawPath) {
    const clean = String(rawPath || "")
      .replace(/\\/g, "/")
      .replace(/^(\.\/)+/, "")
      .replace(/^\/+/, "");
    return EXTRACTOR ? EXTRACTOR.sanitizeArchivePath(clean) : clean;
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

  function launchEngine(mount) {
    if (!mount) {
      return;
    }
    if (engineStarted) {
      appendLog("Engine is already running; reload the page to boot a different disc.");
      return;
    }
    if (!runtimeReady || !window.Module || typeof window.Module.callMain !== "function") {
      pendingLaunchMount = mount;
      setOverlayStatus("Waiting for WebAssembly runtime...", "Your disc is queued to boot automatically.");
      appendLog("Disc mounted; waiting for WebAssembly runtime before launching.");
      return;
    }
    pendingLaunchMount = null;
    const discPath = mount.cuePath || mount.bfsPath || DISC_DIR;
    const args = ["--disc", discPath].concat(configuredRuntimeArgs);
    setOverlayStatus("Starting engine...", "Booting " + discPath);
    appendLog("Launching engine: bof3-enhanced " + args.join(" "));
    try {
      window.Module.callMain(args);
    } catch (err) {
      if (err === "unwind" || (err && err.name === "ExitStatus" && err.status === 0)) {
        // Normal Emscripten main-loop unwind.
      } else {
        const msg = String(err && err.message ? err.message : err);
        setPill(discStatusEl, "Boot failed", false, true);
        setOverlayStatus("Engine failed to start", msg, true);
        appendLog("Engine boot failed: " + msg);
        return;
      }
    }
    engineStarted = true;
    hideOverlay();
    if (canvasEl && typeof canvasEl.focus === "function") {
      canvasEl.focus();
    }
    resumeWebAudio();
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
    launchEngine(mount);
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
        const safeRel = sanitizeRelativePath(name);
        const target = DISC_DIR + "/" + safeRel;
        const parent = parentDirOf(target);
        if (parent) {
          ensureDir(parent);
        }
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
      configuredRuntimeArgs = SOURCES.buildRuntimeArgs(activeConfig.runtime);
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

  async function writeDiscEntries(entryList) {
    const entries = (entryList || []).filter((entry) =>
      entry && entry.file && hasExtension(entry.relPath || entry.file.name, ACCEPTED_DISC_EXT)
    );
    if (entries.length === 0) {
      const msg = "No supported disc files (.7z, .zip, .cue, .bin, .img, .raw, .iso, .bfs) found.";
      appendLog(msg);
      setOverlayStatus("No supported disc files found", msg, true);
      return;
    }
    if (!ensureDir(DISC_DIR)) {
      const msg = "Runtime filesystem is not ready yet.";
      appendLog(msg);
      setOverlayStatus("Runtime not ready", msg, true);
      return;
    }
    discListEl.innerHTML = "";
    try {
      const stagedFiles = [];
      for (const entry of entries) {
        const file = entry.file;
        const relPath = entry.relPath || file.webkitRelativePath || file.name;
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
        const safeRel = sanitizeRelativePath(relPath);
        const target = DISC_DIR + "/" + safeRel;
        const parent = parentDirOf(target);
        if (parent) {
          ensureDir(parent);
        }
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
        setPill(discStatusEl, entries.length + " disc file(s) staged", true);
      }
    } catch (err) {
      hideProgress();
      const msg = String(err && err.message ? err.message : err);
      setPill(discStatusEl, "Disc load error", false, true);
      setOverlayStatus("Disc load failed", msg, true);
      appendLog("Disc load failed: " + msg);
    }
  }

  async function writeDiscFiles(fileList) {
    const entries = Array.from(fileList || []).map((file) => ({
      relPath: file.webkitRelativePath || file.name,
      file,
    }));
    await writeDiscEntries(entries);
  }

  async function collectDirectoryHandle(dirHandle, prefix, out) {
    for await (const entry of dirHandle.values()) {
      const relPath = prefix ? prefix + "/" + entry.name : entry.name;
      if (entry.kind === "file") {
        const file = await entry.getFile();
        out.push({ relPath, file });
      } else if (entry.kind === "directory") {
        await collectDirectoryHandle(entry, relPath, out);
      }
    }
  }

  async function pickDiscFolder() {
    resumeWebAudio();
    if (typeof window.showDirectoryPicker === "function") {
      try {
        const rootHandle = await window.showDirectoryPicker({ mode: "read" });
        const entries = [];
        await collectDirectoryHandle(rootHandle, rootHandle.name || "", entries);
        await writeDiscEntries(entries);
        return;
      } catch (err) {
        if (err && err.name === "AbortError") {
          return;
        }
        appendLog("Directory picker unavailable (" + err + "); falling back to folder input.");
      }
    }
    if (discFolderInputEl) {
      discFolderInputEl.value = "";
      discFolderInputEl.click();
    }
  }

  function readAllDirectoryEntries(dirReader) {
    return new Promise((resolve, reject) => {
      const all = [];
      function readBatch() {
        dirReader.readEntries(function (batch) {
          if (!batch || batch.length === 0) {
            resolve(all);
            return;
          }
          for (const item of batch) {
            all.push(item);
          }
          readBatch();
        }, reject);
      }
      readBatch();
    });
  }

  function readFileFromEntry(fileEntry) {
    return new Promise((resolve, reject) => {
      fileEntry.file(resolve, reject);
    });
  }

  async function collectFileSystemEntry(entry, prefix, out) {
    if (!entry) {
      return;
    }
    const relPath = prefix ? prefix + "/" + entry.name : entry.name;
    if (entry.isFile) {
      const file = await readFileFromEntry(entry);
      out.push({ relPath, file });
    } else if (entry.isDirectory) {
      const children = await readAllDirectoryEntries(entry.createReader());
      for (const child of children) {
        await collectFileSystemEntry(child, relPath, out);
      }
    }
  }

  async function handleDropDataTransfer(dataTransfer) {
    if (!dataTransfer) {
      return;
    }
    const items = dataTransfer.items;
    if (items && items.length > 0 && typeof items[0].webkitGetAsEntry === "function") {
      const roots = [];
      for (const item of items) {
        const entry = item.webkitGetAsEntry();
        if (entry) {
          roots.push(entry);
        }
      }
      if (roots.length > 0) {
        const entries = [];
        for (const root of roots) {
          await collectFileSystemEntry(root, "", entries);
        }
        await writeDiscEntries(entries);
        return;
      }
    }
    if (dataTransfer.files) {
      await writeDiscFiles(dataTransfer.files);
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
    canvas: canvasEl,
    arguments: [],
    noInitialRun: true,
    print: appendLog,
    printErr: function (text) {
      appendLog("[stderr] " + text);
    },
    preRun: [mountIDBFS],
    onRuntimeInitialized: function () {
      runtimeReady = true;
      applySourcesConfig();
      if (pendingLaunchMount) {
        launchEngine(pendingLaunchMount);
      }
    },
  };

  if (canvasEl) {
    canvasEl.addEventListener("pointerdown", resumeWebAudio);
    canvasEl.addEventListener("keydown", resumeWebAudio);
  }
  if (discInputEl) {
    discInputEl.addEventListener("change", function () {
      resumeWebAudio();
      writeDiscFiles(discInputEl.files);
    });
  }
  if (discFolderBtnEl) {
    discFolderBtnEl.addEventListener("click", pickDiscFolder);
  }
  if (discFolderInputEl) {
    discFolderInputEl.addEventListener("change", function () {
      resumeWebAudio();
      writeDiscFiles(discFolderInputEl.files);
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
      resumeWebAudio();
      handleDropDataTransfer(event.dataTransfer);
    });
  }
})();
