import * as SOURCES from "./sources.js";
import * as EXTRACTOR from "./archive_extractor.js";
import { BlockCache, local, type Source } from "./sources.js";
import {
  captureRuntimePng,
  installStudio,
  launch,
  readEngineTelemetry,
  type Runtime,
} from "./studio.js";
import {
  clearDiscFolderHandle,
  ensureFolderReadPermission,
  loadDiscFolderHandle,
  saveDiscFolderHandle,
  type SavedFolder,
} from "./handle_store.js";
import { createTouchPad, describeConnectedGamepads } from "./touch_pad.js";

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
  let toastTimer: number | undefined;
  const controller = new AbortController();
  window.addEventListener("pagehide", (event) => {
    if (!event.persisted) {
      clearInterval(telemetryTimer);
      controller.abort();
      cache.close();
    }
  });

  const canvasEl = document.querySelector<HTMLCanvasElement>("#canvas")!;
  const canvasWrapEl = document.querySelector<HTMLElement>("#canvas-wrap")!;
  canvasEl.oncontextmenu = (event) => event.preventDefault();

  let saveDir = "/saves";
  let defaultCard = "card1.mcr";
  let saveBackend = "idbfs";
  let activeConfig: SOURCES.Config | null = null;
  let sourcesReady = false;
  let runtimeReady = false;
  let engineStarted = false;
  let isPaused = false;
  let isMuted = false;
  let selectedTurbo = 1;
  let audioArmed = false;
  let barPinned = false;
  let resetConfirmUntil = 0;
  let resetConfirmTimer: number | undefined;
  let prevModalFocus: HTMLElement | null = null;
  let configuredRuntimeArgs: string[] = [];
  let pendingLaunchMount: EXTRACTOR.Mount | string | null = null;
  let savedFolder: SavedFolder | null = null;

  const commandBarEl = document.getElementById("command-bar");
  const barRevealBtnEl = document.getElementById("btn-bar-reveal");
  const stageEl = document.getElementById("stage");
  const drawerEl = document.getElementById("drawer");
  const logEl = document.getElementById("console-log");
  const telemetryPillEl = document.getElementById("telemetry-pill");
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
  const resumeBannerEl = document.getElementById("resume-banner");
  const resumeFolderBtnEl = document.getElementById("btn-resume-folder");
  const forgetFolderBtnEl = document.getElementById("btn-forget-folder");
  const discInputEl = document.querySelector<HTMLInputElement>("#disc-input")!;
  const discFolderBtnEl = document.getElementById("disc-folder-btn");
  const overlayFolderBtnEl = document.getElementById("overlay-folder-btn");
  const discFolderInputEl = document.querySelector<HTMLInputElement>("#disc-folder-input")!;
  const importSaveEl = document.querySelector<HTMLInputElement>("#import-save")!;
  const exportSaveEl = document.getElementById("export-save");
  const syncSavesEl = document.getElementById("sync-saves");
  const playPauseBtnEl = document.querySelector<HTMLButtonElement>("#btn-play-pause");
  const resetBtnEl = document.querySelector<HTMLButtonElement>("#btn-reset");
  const audioUnlockBtnEl = document.querySelector<HTMLButtonElement>("#btn-audio-unlock");
  const muteBtnEl = document.querySelector<HTMLButtonElement>("#btn-mute");
  const volumeSliderEl = document.querySelector<HTMLInputElement>("#volume-slider");
  const quickSlotEl = document.querySelector<HTMLSelectElement>("#quick-slot");
  const quickSaveBtnEl = document.querySelector<HTMLButtonElement>("#btn-quick-save");
  const quickLoadBtnEl = document.querySelector<HTMLButtonElement>("#btn-quick-load");
  const screenshotBtnEl = document.querySelector<HTMLButtonElement>("#btn-screenshot");
  const presetSelectEl = document.querySelector<HTMLSelectElement>("#preset-select");
  const aspectSelectEl = document.querySelector<HTMLSelectElement>("#aspect-select");
  const controlsBtnEl = document.getElementById("btn-controls");
  const controlsCloseBtnEl = document.getElementById("btn-controls-close");
  const controlsModalEl = document.getElementById("controls-modal");
  const gamepadStatusEl = document.getElementById("gamepad-status");
  const touchPadBtnEl = document.getElementById("btn-touch-pad");
  const touchPadRootEl = document.getElementById("touch-pad");
  const fullscreenBtnEl = document.getElementById("btn-fullscreen");
  const drawerBtnEl = document.getElementById("btn-drawer");
  const drawerCloseBtnEl = document.getElementById("btn-drawer-close");
  const logCopyBtnEl = document.getElementById("btn-log-copy");
  const logClearBtnEl = document.getElementById("btn-log-clear");
  const toastEl = document.getElementById("toast");
  const turboButtons = Array.from(document.querySelectorAll<HTMLButtonElement>("[data-turbo]"));

  function showToast(message: string) {
    if (!toastEl) return;
    toastEl.textContent = message;
    toastEl.classList.remove("hidden");
    clearTimeout(toastTimer);
    toastTimer = window.setTimeout(() => toastEl.classList.add("hidden"), 2400);
  }

  function appendLog(line: string) {
    if (!logEl) return;
    logEl.textContent += line + "\n";
    logEl.scrollTop = logEl.scrollHeight;
  }

  function setPill(el: HTMLElement | null, text: string, ok: boolean, isError: boolean = false) {
    if (!el) return;
    el.textContent = text;
    el.className = isError ? "pill pill-error" : ok ? "pill pill-ok" : "pill pill-muted";
  }

  function setOverlayStatus(title: string, hint: string, isError: boolean = false) {
    if (dropOverlayEl) {
      dropOverlayEl.classList.remove("hidden");
      dropOverlayEl.classList.toggle("error", Boolean(isError));
    }
    if (overlayTitleEl) overlayTitleEl.textContent = title;
    if (overlayHintEl) overlayHintEl.textContent = hint;
  }

  function hideOverlay() {
    if (dropOverlayEl) {
      dropOverlayEl.classList.remove("error");
      dropOverlayEl.classList.add("hidden");
    }
  }

  function syncCommandBarHeight() {
    if (!commandBarEl) return;
    const h = Math.max(44, Math.ceil(commandBarEl.getBoundingClientRect().height));
    document.documentElement.style.setProperty("--bar-h", `${h}px`);
  }

  function setBarRevealed(revealed: boolean, pin: boolean = false) {
    if (!revealed) barPinned = false;
    else if (pin) barPinned = true;
    document.body.classList.toggle("bar-hovered", revealed || barPinned);
    barRevealBtnEl?.setAttribute("aria-expanded", revealed || barPinned ? "true" : "false");
  }

  function updateAudioUnlockIndicator() {
    if (!audioUnlockBtnEl) return;
    const ctx = window.Module?.SDL3?.audioContext;
    const running = Boolean(ctx && ctx.state === "running");
    if (running) {
      audioArmed = false;
      audioUnlockBtnEl.textContent = "Audio On";
      audioUnlockBtnEl.classList.add("active");
    } else if (audioArmed) {
      audioUnlockBtnEl.textContent = "Audio Armed";
      audioUnlockBtnEl.classList.add("active");
    } else {
      audioUnlockBtnEl.textContent = "Audio";
      audioUnlockBtnEl.classList.remove("active");
    }
  }

  async function resumeWebAudio(): Promise<"running" | "suspended" | "uninitialized"> {
    try {
      const ctx = window.Module?.SDL3?.audioContext;
      if (!ctx) {
        updateAudioUnlockIndicator();
        return "uninitialized";
      }
      if (ctx.state === "suspended" && typeof ctx.resume === "function") {
        await ctx.resume();
      }
      updateAudioUnlockIndicator();
      return ctx.state === "running" ? "running" : "suspended";
    } catch {
      updateAudioUnlockIndicator();
      return "suspended";
    }
  }

  function setEngineControlsEnabled(enabled: boolean) {
    for (const btn of [playPauseBtnEl, resetBtnEl, quickSaveBtnEl, quickLoadBtnEl, screenshotBtnEl]) {
      if (btn) btn.disabled = !enabled;
    }
  }

  function setDrawerOpen(open: boolean) {
    document.body.classList.toggle("drawer-open", open);
    if (drawerEl) drawerEl.inert = !open;
  }

  function applyAspectClass(aspect: string) {
    canvasWrapEl.classList.remove("aspect-4-3", "aspect-16-9", "aspect-16-10", "aspect-auto");
    if (aspect === "16:9") canvasWrapEl.classList.add("aspect-16-9");
    else if (aspect === "16:10") canvasWrapEl.classList.add("aspect-16-10");
    else if (aspect === "auto") canvasWrapEl.classList.add("aspect-auto");
    else canvasWrapEl.classList.add("aspect-4-3");
  }

  function startTelemetryLoop() {
    if (telemetryTimer) return;
    telemetryTimer = window.setInterval(() => {
      const stream = cache.telemetry();
      const eng = window.Module ? readEngineTelemetry(window.Module) : null;
      if (stream.totalBytes > 0) {
        setPill(
          discStatusEl,
          Math.ceil(stream.bytesStreamed / 1024) + " / " + Math.ceil(stream.totalBytes / 1024) +
            " KiB (" + Math.round(100 * stream.cacheHitRate) + "% hit)",
          true,
        );
      }
      if (eng) {
        const speedTag = eng.turbo > 1 ? ` | ${eng.turbo}x` : "";
        const status = eng.paused
          ? "Paused"
          : `${eng.fps.toFixed(0)} FPS${speedTag} | ${eng.frameMs.toFixed(1)} ms | ${eng.renderer}`;
        setPill(telemetryPillEl, status, !eng.paused);
      }
      updateAudioUnlockIndicator();
    }, 500);
  }

  function parentDirOf(path: string) {
    const idx = path.lastIndexOf("/");
    return idx > 0 ? path.slice(0, idx) : "";
  }

  function sanitizeRelativePath(rawPath: string) {
    return EXTRACTOR.sanitizeArchivePath(rawPath);
  }

  function stageTrack(name: string, source: Source) {
    if (!window.Module.bof3Streaming) {
      throw new Error("Engine lacks the asynchronous filesystem adapter");
    }
    const rel = sanitizeRelativePath(name);
    const path = DISC_DIR + "/" + rel;
    ensureDir(parentDirOf(path));
    cache.mount(window.Module.FS, path, source);
    addListItem(discListEl, path + " (streaming)");
    return { rel, path, bytes: source.size };
  }

  function setProgress(label: string, received: number, total: number, fromCache: boolean = false) {
    if (!progressWrapEl || !progressEl || !progressLabelEl || !progressPctEl) return;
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
    progressWrapEl?.classList.add("hidden");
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
    } catch {
      return fallback;
    }
  }

  function addListItem(listEl: HTMLElement | null, text: string) {
    if (!listEl) return;
    const li = document.createElement("li");
    li.textContent = text;
    listEl.appendChild(li);
  }

  function ensureDir(path: string) {
    if (!window.Module || !window.Module.FS) return false;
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
    if (!ensureDir(saveDir)) return;
    try {
      window.Module.FS.mount(window.Module.IDBFS, { autoPersist: true }, saveDir);
      window.Module.addRunDependency?.("idbfs");
      window.Module.FS.syncfs(true, (err) => {
        if (err) {
          setPill(savesStatusEl, "IDBFS: error", false, true);
          appendLog("IDBFS load error: " + err);
        } else {
          setPill(savesStatusEl, "IDBFS: ready", true);
          appendLog("Mounted persistent saves at " + saveDir);
        }
        window.Module.removeRunDependency?.("idbfs");
      });
    } catch (err) {
      setPill(savesStatusEl, "IDBFS: ready", true);
      appendLog("IDBFS mount skipped: " + err);
      window.Module.removeRunDependency?.("idbfs");
    }
  }

  function flushSaves() {
    if (saveBackend === "memory") {
      showToast("Memory backend active; use Export save.");
      return;
    }
    if (!window.Module || !window.Module.FS) return;
    window.Module.FS.syncfs(false, (err) => {
      if (err) {
        setPill(savesStatusEl, "IDBFS: sync failed", false, true);
        appendLog("IDBFS save error: " + err);
      } else {
        setPill(savesStatusEl, "IDBFS: synced", true);
        appendLog("Synced " + saveDir + " to IndexedDB.");
        showToast("Saves synced to IndexedDB");
      }
    });
  }

  async function launchEngine(mount: EXTRACTOR.Mount | string) {
    if (!mount) return;
    if (engineStarted) {
      showToast("Reload page to boot a different disc");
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
    const args = [typeof mount === "string" ? "--disc-url" : "--disc", discPath, "--save-dir", saveDir];
    const preset = presetSelectEl?.value;
    if (preset && !configuredRuntimeArgs.includes("--preset") && !configuredRuntimeArgs.includes("--vanilla")) {
      args.push("--preset", preset);
    }
    const aspect = aspectSelectEl?.value;
    if (aspect && aspect !== "4:3" && !configuredRuntimeArgs.includes("--widescreen")) {
      args.push("--widescreen", aspect);
    }
    args.push(...configuredRuntimeArgs);
    setOverlayStatus("Starting engine...", "Booting " + discPath);
    appendLog("Launching engine: bof3-enhanced " + args.join(" "));
    engineStarted = true;
    try {
      await launch(window.Module, args);
    } catch (err) {
      engineStarted = false;
      const msg = String(err instanceof Error ? err.message : err);
      clearInterval(telemetryTimer);
      telemetryTimer = undefined;
      setPill(discStatusEl, "Boot failed", false, true);
      setPill(telemetryPillEl, "Error", false, true);
      setOverlayStatus("Engine failed to start", msg, true);
      appendLog("Engine boot failed: " + msg);
      return;
    }
    hideOverlay();
    setDrawerOpen(false);
    document.body.classList.add("theater-active");
    setEngineControlsEnabled(true);
    // Sync any pre-launch audio/turbo controls into the freshly booted engine.
    if (isMuted) window.Module._engine_web_set_muted?.(1);
    if (volumeSliderEl) {
      const vol = Number(volumeSliderEl.value) / 100;
      if (vol < 0.999) window.Module._engine_web_set_volume?.(vol);
    }
    if (selectedTurbo !== 1) window.Module._engine_web_set_turbo?.(selectedTurbo);
    startTelemetryLoop();
    canvasEl.focus();
    void resumeWebAudio();
  }

  function reportMountedDisc(mount: EXTRACTOR.Mount) {
    if (!mount) return;
    const targetLabel = mount.cuePath || mount.bfsPath || DISC_DIR;
    const cacheNote = mount.fromExtractedCache ? " (extracted cache hit)" : "";
    appendLog(
      "Mounted " + targetLabel + " [" + mount.format + ", " + mount.tracks.length +
        " track(s), " + mount.totalBytes.toLocaleString() + " bytes]" + cacheNote,
    );
    setPill(discStatusEl, mount.tracks.length + " track(s) mounted", true);
    void launchEngine(mount);
  }

  async function stageRemoteDisc(disc: SOURCES.Config["disc"]) {
    if (!disc.url && !disc.manifest) return;
    if (!ensureDir(DISC_DIR)) return;
    discListEl.innerHTML = "";
    if (disc.manifest) {
      const manifestBytes = await SOURCES.fetchWithProgress(disc.manifest, {
        cacheMode: disc.cache,
        onProgress: (recv, total, cached) => setProgress("disc manifest", recv, total, cached),
      });
      const parsed = JSON.parse(new TextDecoder().decode(manifestBytes));
      if (!parsed || !Array.isArray(parsed.files)) {
        throw new Error("Disc manifest must contain a files array");
      }
      const stagedFiles = [];
      for (const item of parsed.files) {
        const name = item.name || fileNameFromURL(item.url, "disc.bin");
        const source = await SOURCES.streamTrack(
          item.url,
          name,
          item.sha256,
          controller.signal,
          disc.cache,
        );
        if (source) {
          stagedFiles.push(stageTrack(name, source));
          continue;
        }
        const bytes = await SOURCES.fetchWithProgress(item.url, {
          cacheMode: disc.cache,
          sha256: item.sha256 || "",
          onProgress: (recv, total, cached) => setProgress(name, recv, total, cached),
        });
        const safeRel = sanitizeRelativePath(name);
        const target = DISC_DIR + "/" + safeRel;
        const parent = parentDirOf(target);
        if (parent) ensureDir(parent);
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
    const name = /\/api\/v1\/disc\/(?:range|bin)$/.test(disc.url)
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
      onProgress: (recv, total, cached) => setProgress(name, recv, total, cached),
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
      onProgress: (recv, total, cached) => setProgress("extract: " + name, recv, total, cached),
    });
    for (const staged of mount.stagedFiles) {
      addListItem(discListEl, staged.path + " (" + staged.bytes.toLocaleString() + " bytes)");
    }
    hideProgress();
    reportMountedDisc(mount);
  }

  async function stageRemoteModsAndCatalogs(config: SOURCES.Config) {
    if (!modsListEl) return;
    modsListEl.innerHTML = "";
    const enabledMods = config.mods.filter((m) => m.enabled);
    if (enabledMods.length > 0 && ensureDir(MODS_DIR)) {
      for (const mod of enabledMods) {
        const bytes = await SOURCES.fetchWithProgress(mod.url, {
          cacheMode: config.disc.cache,
          sha256: mod.sha256,
          onProgress: (recv, total, cached) => setProgress("mod: " + mod.id, recv, total, cached),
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
          onProgress: (recv, total, cached) => setProgress("catalog: " + cat.id, recv, total, cached),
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
    if (sourcesReady) return;
    sourcesReady = true;
    try {
      const result = await SOURCES.loadSourcesToml("./sources.toml");
      if (!result.found) {
        setPill(sourcesStatusEl, "Local mode", false);
        appendLog("No ./sources.toml found; ready for local disc files or folder.");
        return;
      }
      if (!result.config || result.errors.length > 0) {
        setPill(sourcesStatusEl, "sources.toml: invalid", false, true);
        for (const err of result.errors) appendLog("sources.toml error: " + err);
        return;
      }
      activeConfig = result.config;
      saveDir = activeConfig.saves.mount;
      defaultCard = activeConfig.saves.default_card;
      saveBackend = activeConfig.saves.backend;
      configuredRuntimeArgs = SOURCES.buildRuntimeArgs(activeConfig.runtime);
      setPill(sourcesStatusEl, "sources.toml: active", true);
      await stageRemoteModsAndCatalogs(activeConfig);
      await stageRemoteDisc(activeConfig.disc);
    } catch (err) {
      hideProgress();
      setPill(sourcesStatusEl, "sources.toml: error", false, true);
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
            onProgress: (recv, total, cached) =>
              setProgress("extract: " + file.name, recv, total, cached),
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
        if (parent) ensureDir(parent);
        window.Module.FS.writeFile(target, data);
        stagedFiles.push({ rel: safeRel, path: target, bytes: data.byteLength });
        addListItem(discListEl, target + " (" + file.size.toLocaleString() + " bytes)");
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

  function renderSavedFolderBanner() {
    if (!resumeBannerEl || !resumeFolderBtnEl) return;
    if (savedFolder) {
      resumeFolderBtnEl.textContent = "Resume " + savedFolder.name;
      resumeBannerEl.classList.remove("hidden");
    } else {
      resumeBannerEl.classList.add("hidden");
    }
  }

  async function launchFromDirectoryHandle(rootHandle: FileSystemDirectoryHandle) {
    const entries: DiscEntry[] = [];
    await collectDirectoryHandle(rootHandle, rootHandle.name || "", entries);
    await saveDiscFolderHandle(rootHandle);
    savedFolder = { name: rootHandle.name || "Disc folder", handle: rootHandle, savedAt: Date.now() };
    renderSavedFolderBanner();
    await writeDiscEntries(entries);
  }

  async function pickDiscFolder() {
    resumeWebAudio();
    if (typeof window.showDirectoryPicker === "function") {
      try {
        const rootHandle = await window.showDirectoryPicker({ mode: "read" });
        await launchFromDirectoryHandle(rootHandle);
        return;
      } catch (err) {
        if (err instanceof DOMException && err.name === "AbortError") return;
        appendLog("Directory picker unavailable (" + err + "); falling back to folder input.");
      }
    }
    discFolderInputEl.value = "";
    discFolderInputEl.click();
  }

  async function resumeSavedFolder() {
    resumeWebAudio();
    if (!savedFolder) return;
    try {
      const granted = await ensureFolderReadPermission(savedFolder.handle);
      if (!granted) {
        showToast("Folder read permission denied");
        return;
      }
      await launchFromDirectoryHandle(savedFolder.handle);
    } catch (err) {
      appendLog("Cannot resume folder: " + err);
      showToast("Saved folder unavailable; pick again");
    }
  }

  function readAllDirectoryEntries(dirReader: FileSystemDirectoryReader) {
    return new Promise<FileSystemEntry[]>((resolve, reject) => {
      const all: FileSystemEntry[] = [];
      function readBatch() {
        dirReader.readEntries((batch) => {
          if (!batch || batch.length === 0) {
            resolve(all);
            return;
          }
          for (const item of batch) all.push(item);
          readBatch();
        }, reject);
      }
      readBatch();
    });
  }

  function readFileFromEntry(fileEntry: FileSystemFileEntry) {
    return new Promise<File>((resolve, reject) => fileEntry.file(resolve, reject));
  }

  async function collectFileSystemEntry(entry: FileSystemEntry, prefix: string, out: DiscEntry[]) {
    if (!entry) return;
    const relPath = prefix ? prefix + "/" + entry.name : entry.name;
    if (entry.isFile) {
      out.push({ relPath, file: await readFileFromEntry(entry as FileSystemFileEntry) });
    } else if (entry.isDirectory) {
      const children = await readAllDirectoryEntries(
        (entry as FileSystemDirectoryEntry).createReader(),
      );
      for (const child of children) await collectFileSystemEntry(child, relPath, out);
    }
  }

  async function handleDropDataTransfer(dataTransfer: DataTransfer | null) {
    if (!dataTransfer) return;
    const items = dataTransfer.items;
    if (items && items.length > 0 && typeof items[0].webkitGetAsEntry === "function") {
      const roots: FileSystemEntry[] = [];
      for (const item of items) {
        const entry = item.webkitGetAsEntry();
        if (entry) roots.push(entry);
      }
      if (roots.length > 0) {
        const entries: DiscEntry[] = [];
        for (const root of roots) await collectFileSystemEntry(root, "", entries);
        await writeDiscEntries(entries);
        return;
      }
    }
    if (dataTransfer.files) await writeDiscFiles(dataTransfer.files);
  }

  async function importSaveFile(file: File) {
    if (!file || !hasExtension(file.name, ACCEPTED_SAVE_EXT)) {
      showToast("Select a .mcr, .mcd, .srm, or .bof3save file");
      return;
    }
    if (!ensureDir(saveDir)) return;
    const target = saveDir + "/" + file.name;
    const data = new Uint8Array(await file.arrayBuffer());
    window.Module.FS.writeFile(target, data);
    appendLog("Imported save file: " + target);
    flushSaves();
  }

  function exportSaveFile() {
    if (!window.Module || !window.Module.FS) {
      showToast("Runtime filesystem is not ready yet");
      return;
    }
    let candidates: string[] = [];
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
      showToast("No save files found in " + saveDir);
      return;
    }
    const bytes = window.Module.FS.readFile(saveDir + "/" + chosen);
    const url = URL.createObjectURL(new Blob([bytes], { type: "application/octet-stream" }));
    const link = document.createElement("a");
    link.href = url;
    link.download = chosen;
    link.click();
    URL.revokeObjectURL(url);
    showToast("Exported " + chosen);
  }

  // Initialize Emscripten Module
  Object.assign(window, {
    Module: {
      canvas: canvasEl,
      arguments: [],
      noInitialRun: true,
      print: appendLog,
      printErr: (text) => appendLog("[stderr] " + text),
      preRun: [mountIDBFS],
      onRuntimeInitialized: () => {
        runtimeReady = true;
        void applySourcesConfig();
        if (pendingLaunchMount) void launchEngine(pendingLaunchMount);
      },
    } satisfies Partial<Runtime>,
  });
  const script = document.createElement("script");
  script.src = engine.getAttribute("src")!;
  document.body.append(script);

  // Restore saved folder handle for 1-click Resume
  void loadDiscFolderHandle().then((folder) => {
    savedFolder = folder;
    renderSavedFolderBanner();
  });

  // Touch gamepad
  const touchPad = touchPadRootEl
    ? createTouchPad(touchPadRootEl, (mask) => window.Module?._engine_web_set_virtual_pad?.(mask))
    : null;
  if (touchPad && window.matchMedia?.("(pointer: coarse)").matches) {
    touchPad.setVisible(true);
    touchPadBtnEl?.classList.add("active");
  }

  // Keep --bar-h synced with actual rendered command-bar height
  syncCommandBarHeight();
  if (commandBarEl && typeof ResizeObserver !== "undefined") {
    const barObserver = new ResizeObserver(() => syncCommandBarHeight());
    barObserver.observe(commandBarEl);
  }
  window.addEventListener("resize", syncCommandBarHeight);

  // Theater toolbar reveal: mouse hover near top edge + touch reveal pill
  window.addEventListener("mousemove", (event) => {
    if (!document.body.classList.contains("theater-active") || document.body.classList.contains("drawer-open")) {
      return;
    }
    const barBottom = (commandBarEl?.getBoundingClientRect().height || 48) + 20;
    if (event.clientY <= 16) {
      setBarRevealed(true, false);
    } else if (!barPinned && event.clientY > barBottom) {
      setBarRevealed(false, false);
    }
  });
  commandBarEl?.addEventListener("mouseenter", () => {
    if (document.body.classList.contains("theater-active")) setBarRevealed(true, false);
  });
  commandBarEl?.addEventListener("mouseleave", () => {
    if (document.body.classList.contains("theater-active") && !barPinned) {
      setBarRevealed(false, false);
    }
  });
  barRevealBtnEl?.addEventListener("click", () => {
    setBarRevealed(true, true);
    if (commandBarEl) commandBarEl.scrollLeft = 0;
    if (playPauseBtnEl && !playPauseBtnEl.disabled) {
      playPauseBtnEl.focus();
    } else {
      drawerBtnEl?.focus();
    }
  });
  if (drawerEl) drawerEl.inert = !document.body.classList.contains("drawer-open");

  // Wire controls
  canvasEl.addEventListener("pointerdown", () => {
    if (document.body.classList.contains("theater-active") && barPinned) {
      setBarRevealed(false, false);
    }
    void resumeWebAudio();
    canvasEl.focus();
  });
  canvasEl.addEventListener("keydown", () => void resumeWebAudio());

  playPauseBtnEl?.addEventListener("click", () => {
    if (!engineStarted) return;
    isPaused = !isPaused;
    window.Module?._engine_web_set_paused?.(isPaused ? 1 : 0);
    playPauseBtnEl.textContent = isPaused ? "Resume" : "Pause";
    playPauseBtnEl.classList.toggle("active", isPaused);
    if (!isPaused) canvasEl.focus();
  });

  function clearResetConfirm() {
    resetConfirmUntil = 0;
    clearTimeout(resetConfirmTimer);
    if (resetBtnEl) {
      resetBtnEl.textContent = "Reset";
      resetBtnEl.classList.remove("active");
    }
  }

  resetBtnEl?.addEventListener("click", () => {
    if (!engineStarted) return;
    const now = Date.now();
    if (now > resetConfirmUntil) {
      resetConfirmUntil = now + 3000;
      resetBtnEl.textContent = "Confirm?";
      resetBtnEl.classList.add("active");
      showToast("Click Reset again to confirm");
      clearTimeout(resetConfirmTimer);
      resetConfirmTimer = window.setTimeout(clearResetConfirm, 3000);
      return;
    }
    clearResetConfirm();
    isPaused = false;
    if (playPauseBtnEl) {
      playPauseBtnEl.textContent = "Pause";
      playPauseBtnEl.classList.remove("active");
    }
    window.Module?._engine_web_reset?.();
    showToast("Game reset");
    canvasEl.focus();
  });

  for (const btn of turboButtons) {
    btn.addEventListener("click", () => {
      const factor = Number(btn.dataset.turbo || "1");
      selectedTurbo = factor;
      for (const b of turboButtons) b.classList.toggle("active", b === btn);
      window.Module?._engine_web_set_turbo?.(factor);
      showToast("Speed " + factor + "x");
    });
  }

  audioUnlockBtnEl?.addEventListener("click", () => {
    void resumeWebAudio().then((state) => {
      if (state === "running") {
        showToast("Audio unlocked");
      } else if (state === "uninitialized") {
        audioArmed = true;
        updateAudioUnlockIndicator();
        showToast("Audio armed for launch");
      } else {
        showToast("Audio blocked by browser; click again");
      }
    });
  });

  muteBtnEl?.addEventListener("click", () => {
    isMuted = !isMuted;
    window.Module?._engine_web_set_muted?.(isMuted ? 1 : 0);
    muteBtnEl.textContent = isMuted ? "Unmute" : "Mute";
    muteBtnEl.classList.toggle("active", isMuted);
  });

  volumeSliderEl?.addEventListener("input", () => {
    const vol = Number(volumeSliderEl.value) / 100;
    window.Module?._engine_web_set_volume?.(vol);
  });

  quickSaveBtnEl?.addEventListener("click", () => {
    const slot = Number(quickSlotEl?.value || "0");
    const ok = window.Module?._engine_web_quick_save?.(slot) === 1;
    showToast(ok ? "Saved Quick Slot " + (slot + 1) : "Quick save unavailable");
  });

  quickLoadBtnEl?.addEventListener("click", () => {
    const slot = Number(quickSlotEl?.value || "0");
    const status = window.Module?._engine_web_quick_load?.(slot) ?? -1;
    if (status === 1) {
      showToast("Loaded Quick Slot " + (slot + 1));
      canvasEl.focus();
    } else if (status === 0) {
      showToast("Quick Slot " + (slot + 1) + " is empty");
    } else {
      showToast("Quick Slot " + (slot + 1) + " failed to restore");
    }
  });

  screenshotBtnEl?.addEventListener("click", () => {
    if (!window.Module) return;
    void captureRuntimePng(window.Module, canvasEl).then((blob) => {
      if (!blob) {
        showToast("Screenshot unavailable");
        return;
      }
      const url = URL.createObjectURL(blob);
      const link = document.createElement("a");
      link.href = url;
      link.download = "bof3-screenshot-" + Date.now() + ".png";
      link.click();
      URL.revokeObjectURL(url);
      showToast("Saved PNG screenshot");
    });
  });

  presetSelectEl?.addEventListener("change", () => {
    if (engineStarted && window.Module?.ccall) {
      window.Module.ccall("engine_web_set_preset", null, ["string"], [presetSelectEl.value]);
      showToast("Preset: " + presetSelectEl.value);
    }
  });

  aspectSelectEl?.addEventListener("change", () => {
    applyAspectClass(aspectSelectEl.value);
    if (engineStarted && window.Module?.ccall) {
      window.Module.ccall("engine_web_set_aspect", null, ["string"], [aspectSelectEl.value]);
      showToast("Aspect: " + aspectSelectEl.value);
    }
  });

  function updateGamepadStatus() {
    if (gamepadStatusEl) gamepadStatusEl.textContent = describeConnectedGamepads();
  }

  function openControlsModal() {
    if (!controlsModalEl) return;
    prevModalFocus = document.activeElement instanceof HTMLElement ? document.activeElement : null;
    updateGamepadStatus();
    if (commandBarEl) commandBarEl.inert = true;
    if (stageEl) stageEl.inert = true;
    controlsModalEl.classList.remove("hidden");
    controlsCloseBtnEl?.focus();
  }

  function closeControlsModal() {
    if (!controlsModalEl) return;
    controlsModalEl.classList.add("hidden");
    if (commandBarEl) commandBarEl.inert = false;
    if (stageEl) stageEl.inert = false;
    prevModalFocus?.focus();
    prevModalFocus = null;
  }

  controlsBtnEl?.addEventListener("click", openControlsModal);
  controlsCloseBtnEl?.addEventListener("click", closeControlsModal);
  controlsModalEl?.addEventListener("click", (event) => {
    if (event.target === controlsModalEl) closeControlsModal();
  });
  window.addEventListener("keydown", (event) => {
    if (event.key === "Escape" && controlsModalEl && !controlsModalEl.classList.contains("hidden")) {
      closeControlsModal();
    }
  });
  window.addEventListener("gamepadconnected", updateGamepadStatus);
  window.addEventListener("gamepaddisconnected", updateGamepadStatus);

  touchPadBtnEl?.addEventListener("click", () => {
    if (!touchPad) return;
    const next = !touchPad.isVisible();
    touchPad.setVisible(next);
    touchPadBtnEl.classList.toggle("active", next);
  });

  function syncFullscreenButton() {
    if (!fullscreenBtnEl) return;
    const active = Boolean(document.fullscreenElement);
    fullscreenBtnEl.textContent = active ? "Exit Full" : "Full";
    fullscreenBtnEl.classList.toggle("active", active);
  }
  document.addEventListener("fullscreenchange", syncFullscreenButton);

  fullscreenBtnEl?.addEventListener("click", () => {
    if (document.fullscreenElement) {
      void document.exitFullscreen().catch(() => showToast("Cannot exit fullscreen"));
    } else if (typeof document.documentElement.requestFullscreen === "function") {
      void document.documentElement.requestFullscreen().catch(() => showToast("Fullscreen unavailable"));
    } else {
      showToast("Fullscreen unavailable");
    }
  });

  drawerBtnEl?.addEventListener("click", () => {
    setDrawerOpen(!document.body.classList.contains("drawer-open"));
  });
  drawerCloseBtnEl?.addEventListener("click", () => setDrawerOpen(false));

  logCopyBtnEl?.addEventListener("click", () => {
    if (!logEl) return;
    void navigator.clipboard?.writeText(logEl.textContent || "").then(
      () => showToast("Log copied"),
      () => showToast("Copy failed"),
    );
  });
  logClearBtnEl?.addEventListener("click", () => {
    if (logEl) logEl.textContent = "";
  });

  discInputEl.addEventListener("change", () => {
    resumeWebAudio();
    void writeDiscFiles(discInputEl.files);
  });
  discFolderBtnEl?.addEventListener("click", () => void pickDiscFolder());
  overlayFolderBtnEl?.addEventListener("click", () => void pickDiscFolder());
  resumeFolderBtnEl?.addEventListener("click", () => void resumeSavedFolder());
  forgetFolderBtnEl?.addEventListener("click", () => {
    void clearDiscFolderHandle().then(() => {
      savedFolder = null;
      renderSavedFolderBanner();
      showToast("Forgot saved folder");
    });
  });
  discFolderInputEl.addEventListener("change", () => {
    resumeWebAudio();
    void writeDiscFiles(discFolderInputEl.files);
  });
  importSaveEl.addEventListener("change", () => {
    if (importSaveEl.files && importSaveEl.files[0]) void importSaveFile(importSaveEl.files[0]);
  });
  exportSaveEl?.addEventListener("click", exportSaveFile);
  syncSavesEl?.addEventListener("click", flushSaves);

  if (dropZoneEl) {
    dropZoneEl.addEventListener("dragover", (event) => {
      event.preventDefault();
      dropZoneEl.classList.add("drag-over");
    });
    dropZoneEl.addEventListener("dragleave", () => dropZoneEl.classList.remove("drag-over"));
    dropZoneEl.addEventListener("drop", (event) => {
      event.preventDefault();
      dropZoneEl.classList.remove("drag-over");
      resumeWebAudio();
      void handleDropDataTransfer(event.dataTransfer);
    });
  }
})();
