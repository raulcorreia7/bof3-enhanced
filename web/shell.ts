import * as SOURCES from "./sources.js";
import * as EXTRACTOR from "./archive_extractor.js";
import { BlockCache, local, type Source } from "./sources.js";
import { installStudio, launch, type Runtime } from "./studio.js";

interface DiscEntry {
  file: File;
  relPath: string;
}
declare global {
  interface Window {
    showDirectoryPicker?(options: { mode: "read" }): Promise<FileSystemDirectoryHandle>;
  }
}

(function () {
  const DISC_DIR = "/disc";
  const MODS_DIR = "/mods";
  const CATALOGS_DIR = "/catalogs";
  const ACCEPTED_DISC_EXT = [".7z", ".zip", ".cue", ".bin", ".img", ".raw", ".iso", ".bfs"];
  const ACCEPTED_SAVE_EXT = [".mcr", ".mcd", ".srm", ".bof3save"];
  const engine = document.querySelector<HTMLTemplateElement>("#engine")!.content.querySelector(
    "script",
  )!;
  if (new URLSearchParams(location.search).get("embed") === "studio") {
    installStudio(new URL(engine.getAttribute("src")!, document.baseURI).href);
    return;
  }
  const cache = new BlockCache();
  let telemetryTimer: number | undefined;
  const controller = new AbortController();
  window.addEventListener("pagehide", (event) => {
    if (!event.persisted) {
      clearInterval(telemetryTimer);
      controller.abort();
      cache.close();
    }
  });
  const canvasEl = document.querySelector<HTMLCanvasElement>("#canvas")!;
  canvasEl.oncontextmenu = (event) => event.preventDefault();

  let saveDir = "/saves";
  let defaultCard = "card1.mcr";
  let saveBackend = "idbfs";
  let activeConfig: SOURCES.Config | null = null;
  let sourcesReady = false;
  let runtimeReady = false;
  let engineStarted = false;
  let configuredRuntimeArgs: string[] = [];
  let pendingLaunchMount: EXTRACTOR.Mount | string | null = null;

  const logEl = document.getElementById("console-log");
  const sourcesStatusEl = document.getElementById("sources-status");
  const discStatusEl = document.getElementById("disc-status");
  const savesStatusEl = document.getElementById("saves-status");
  const discListEl = document.querySelector<HTMLElement>("#disc-files")!;
  const modsListEl = document.getElementById("mods-list");
  const progressWrapEl = document.getElementById("progress-wrap");
  const progressLabelEl = document.getElementById("progress-label");
  const progressPctEl = document.getElementById("progress-pct");
  const progressEl = document.querySelector<HTMLProgressElement>("#load-progress")!;
  const dropZoneEl = document.getElementById("drop-zone");
  const dropOverlayEl = document.getElementById("drop-overlay");
  const overlayTitleEl = document.getElementById("overlay-title");
  const overlayHintEl = document.getElementById("overlay-hint");
  const discInputEl = document.querySelector<HTMLInputElement>("#disc-input")!;
  const discFolderBtnEl = document.getElementById("disc-folder-btn");
  const discFolderInputEl = document.querySelector<HTMLInputElement>("#disc-folder-input")!;
  const importSaveEl = document.querySelector<HTMLInputElement>("#import-save")!;
  const exportSaveEl = document.getElementById("export-save");
  const syncSavesEl = document.getElementById("sync-saves");

  function appendLog(line: string) {
    if (!logEl) {
      return;
    }
    logEl.textContent += line + "\n";
    logEl.scrollTop = logEl.scrollHeight;
  }

  function setPill(el: HTMLElement | null, text: string, ok: boolean, isError: boolean = false) {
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

  function setOverlayStatus(title: string, hint: string, isError: boolean = false) {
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

  function parentDirOf(path: string) {
    const idx = path.lastIndexOf("/");
    return idx > 0 ? path.slice(0, idx) : "";
  }

  function sanitizeRelativePath(rawPath: string) {
    return EXTRACTOR.sanitizeArchivePath(rawPath);
  }

  function stageTrack(name: string, source: Source) {
    if (!window.Module.bof3Streaming) throw new Error("Engine lacks the asynchronous filesystem adapter");
    const rel = sanitizeRelativePath(name);
    const path = DISC_DIR + "/" + rel;
    ensureDir(parentDirOf(path));
    cache.mount(window.Module.FS, path, source);
    addListItem(discListEl, path + " (streaming)");
    return { rel, path, bytes: source.size };
  }

  function setProgress(label: string, received: number, total: number, fromCache: boolean = false) {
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

  function hasExtension(name: string, allowed: string[]) {
    const lower = name.toLowerCase();
    return allowed.some((ext) => lower.endsWith(ext));
  }

  function fileNameFromURL(url: string, fallback: string) {
    try {
      const clean = url.split("?")[0].split("#")[0];
      const base = clean.slice(clean.lastIndexOf("/") + 1);
      return base || fallback;
    } catch (err) {
      return fallback;
    }
  }

  function addListItem(listEl: HTMLElement | null, text: string) {
    if (!listEl) {
      return;
    }
    const li = document.createElement("li");
    li.textContent = text;
    listEl.appendChild(li);
  }

  function ensureDir(path: string) {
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

  async function launchEngine(mount: EXTRACTOR.Mount | string) {
    if (!mount) {
      return;
    }
    if (engineStarted) {
      appendLog("Engine is already running; reload the page to boot a different disc.");
      return;
    }
    if (!runtimeReady || !window.Module || typeof window.Module.callMain !== "function") {
      pendingLaunchMount = mount;
      setOverlayStatus(
        "Waiting for WebAssembly runtime...",
        "Your disc is queued to boot automatically.",
      );
      appendLog("Disc mounted; waiting for WebAssembly runtime before launching.");
      return;
    }
    pendingLaunchMount = null;
    const discPath = typeof mount === "string" ? mount : mount.cuePath || mount.bfsPath || DISC_DIR;
    const args = [typeof mount === "string" ? "--disc-url" : "--disc", discPath].concat(configuredRuntimeArgs);
    setOverlayStatus("Starting engine...", "Booting " + discPath);
    appendLog("Launching engine: bof3-enhanced " + args.join(" "));
    engineStarted = true;
    try {
      await launch(window.Module, args);
    } catch (err) {
      const msg = String(err instanceof Error ? err.message : err);
      clearInterval(telemetryTimer);
      setPill(discStatusEl, "Boot failed", false, true);
      setOverlayStatus("Engine failed to start", msg, true);
      appendLog("Engine boot failed: " + msg);
      return;
    }
    hideOverlay();
    if (canvasEl && typeof canvasEl.focus === "function") {
      canvasEl.focus();
    }
    resumeWebAudio();
  }

  function reportMountedDisc(mount: EXTRACTOR.Mount) {
    if (!telemetryTimer && cache.telemetry().totalBytes) {
      telemetryTimer = window.setInterval(() => {
        const { bytesStreamed, totalBytes, requests, cacheHitRate } = cache.telemetry();
        setPill(
          discStatusEl,
          Math.ceil(bytesStreamed / 1024) + " / " + Math.ceil(totalBytes / 1024) +
            " KiB, " + requests + " reads, " + Math.round(100 * cacheHitRate) + "% hits",
          true,
        );
      }, 1000);
    }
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
        cacheNote,
    );
    setPill(discStatusEl, mount.tracks.length + " track(s) mounted", true);
    launchEngine(mount);
  }

  async function stageRemoteDisc(disc: SOURCES.Config["disc"]) {
    if (!disc.url && !disc.manifest) {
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
        const source = await SOURCES.streamTrack(item.url, name, item.sha256, controller.signal, disc.cache);
        if (source) {
          stagedFiles.push(stageTrack(name, source));
          continue;
        }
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
      const mount = EXTRACTOR.resolveDiscMount(window.Module.FS, stagedFiles, {
        mountRoot: DISC_DIR,
        entryCue: disc.entry_cue || "",
      });
      reportMountedDisc({ ...mount, format: "manifest", fromExtractedCache: false });
      return;
    }

    const native = window.Module._engine_native_http && !disc.sha256 &&
      ["iso", "auto"].includes(disc.format) && SOURCES.nativeDisc(disc.url);
    if (native) {
      await launchEngine(native);
      return;
    }
    const name = /\/api\/v1\/disc\/range$/.test(disc.url)
      ? "track.bin"
      : fileNameFromURL(disc.url, "disc.iso");
    const source = ["iso", "auto"].includes(disc.format) &&
      await SOURCES.streamTrack(disc.url, name, disc.sha256, controller.signal, disc.cache);
    if (source) {
      const mount = EXTRACTOR.resolveDiscMount(window.Module.FS, [stageTrack(name, source)]);
      reportMountedDisc({ ...mount, format: "range" });
      return;
    }
    const bytes = await SOURCES.fetchWithProgress(disc.url, {
      cacheMode: disc.cache,
      sha256: disc.sha256 || "",
      onProgress: function (recv, total, cached) {
        setProgress(name, recv, total, cached);
      },
    });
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
  }

  async function stageRemoteModsAndCatalogs(config: SOURCES.Config) {
    if (!modsListEl) {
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
        const target = MODS_DIR + "/" + sanitizeRelativePath(name);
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
        const target = CATALOGS_DIR + "/" + sanitizeRelativePath(cat.id + ".toml");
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
    if (sourcesReady) {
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
          ").",
      );
      setPill(sourcesStatusEl, "sources.toml: schema 1", true);
      await stageRemoteModsAndCatalogs(activeConfig);
      await stageRemoteDisc(activeConfig.disc);
    } catch (err) {
      hideProgress();
      setPill(sourcesStatusEl, "sources.toml: error", false);
      appendLog("Failed loading sources.toml: " + err);
    }
  }

  async function writeDiscEntries(entryList: DiscEntry[]) {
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
        if (window.Module.bof3Streaming && /\.(iso|bin|img|raw)$/i.test(relPath)) {
          stagedFiles.push(stageTrack(relPath, local(file)));
          continue;
        }
        const data = new Uint8Array(await file.arrayBuffer());
        const fmt = EXTRACTOR.detectArchiveFormat(file.name, data, "auto");
        if (fmt === "7z" || fmt === "zip") {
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
      const mount = EXTRACTOR.resolveDiscMount(window.Module.FS, stagedFiles, {
        mountRoot: DISC_DIR,
        entryCue: activeConfig ? activeConfig.disc.entry_cue : "",
      });
      reportMountedDisc({ ...mount, format: "local", fromExtractedCache: false });
    } catch (err) {
      hideProgress();
      const msg = String(err instanceof Error ? err.message : err);
      setPill(discStatusEl, "Disc load error", false, true);
      setOverlayStatus("Disc load failed", msg, true);
      appendLog("Disc load failed: " + msg);
    }
  }

  async function writeDiscFiles(fileList: FileList | null) {
    const entries = Array.from(fileList || []).map((file) => ({
      relPath: file.webkitRelativePath || file.name,
      file,
    }));
    await writeDiscEntries(entries);
  }

  async function collectDirectoryHandle(
    dirHandle: FileSystemDirectoryHandle,
    prefix: string,
    out: DiscEntry[],
  ) {
    for await (const entry of dirHandle.values()) {
      const relPath = prefix ? prefix + "/" + entry.name : entry.name;
      if (entry.kind === "file") {
        const file = await (entry as FileSystemFileHandle).getFile();
        out.push({ relPath, file });
      } else if (entry.kind === "directory") {
        await collectDirectoryHandle(entry as FileSystemDirectoryHandle, relPath, out);
      }
    }
  }

  async function pickDiscFolder() {
    resumeWebAudio();
    if (typeof window.showDirectoryPicker === "function") {
      try {
        const rootHandle = await window.showDirectoryPicker({ mode: "read" });
        const entries: DiscEntry[] = [];
        await collectDirectoryHandle(rootHandle, rootHandle.name || "", entries);
        await writeDiscEntries(entries);
        return;
      } catch (err) {
        if (err instanceof DOMException && err.name === "AbortError") {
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

  function readAllDirectoryEntries(dirReader: FileSystemDirectoryReader) {
    return new Promise<FileSystemEntry[]>((resolve, reject) => {
      const all: FileSystemEntry[] = [];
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

  function readFileFromEntry(fileEntry: FileSystemFileEntry) {
    return new Promise<File>((resolve, reject) => {
      fileEntry.file(resolve, reject);
    });
  }

  async function collectFileSystemEntry(entry: FileSystemEntry, prefix: string, out: DiscEntry[]) {
    if (!entry) {
      return;
    }
    const relPath = prefix ? prefix + "/" + entry.name : entry.name;
    if (entry.isFile) {
      const file = await readFileFromEntry(entry as FileSystemFileEntry);
      out.push({ relPath, file });
    } else if (entry.isDirectory) {
      const children = await readAllDirectoryEntries((entry as FileSystemDirectoryEntry).createReader());
      for (const child of children) {
        await collectFileSystemEntry(child, relPath, out);
      }
    }
  }

  async function handleDropDataTransfer(dataTransfer: DataTransfer | null) {
    if (!dataTransfer) {
      return;
    }
    const items = dataTransfer.items;
    if (items && items.length > 0 && typeof items[0].webkitGetAsEntry === "function") {
      const roots: FileSystemEntry[] = [];
      for (const item of items) {
        const entry = item.webkitGetAsEntry();
        if (entry) {
          roots.push(entry);
        }
      }
      if (roots.length > 0) {
        const entries: DiscEntry[] = [];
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

  async function importSaveFile(file: File) {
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

  Object.assign(window, {
    Module: {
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
    } satisfies Partial<Runtime>,
  });
  const script = document.createElement("script");
  script.src = engine.getAttribute("src")!;
  document.body.append(script);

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
