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
  buildStoreZip,
  checkOpfsQuota,
  clearDiscFileHandles,
  clearDiscFolderHandle,
  clearOpfsDiscCache,
  ensureFolderReadPermission,
  ensureHandlesReadPermission,
  formatByteSize,
  loadDiscFileHandles,
  loadDiscFolderHandle,
  loadDiscFromOpfsCache,
  openOpfsCachedDiscEntries,
  saveDiscFileHandles,
  saveDiscFolderHandle,
  saveDiscToOpfsCache,
  waitForAutoLaunchReady,
  type CachedDiscManifest,
  type SavedFiles,
  type SavedFolder,
} from "./handle_store.js";
import {
  createTouchPad,
  describeConnectedGamepads,
  describeQuickLoadResult,
  describeQuickSaveResult,
  formatQuickSlotOption,
} from "./touch_pad.js";
import { createEnhancedWebAudioController } from "./audio_worklet.js";

interface DiscEntry {
  file: File;
  relPath: string;
}
declare global {
  interface Window {
    showDirectoryPicker?(options: { mode: "read" }): Promise<FileSystemDirectoryHandle>;
    showOpenFilePicker?(options?: {
      multiple?: boolean;
      types?: { description?: string; accept: Record<string, string[]> }[];
    }): Promise<FileSystemFileHandle[]>;
  }
}

(function () {
  const DISC_DIR = "/disc";
  const MODS_DIR = "/mods";
  const CATALOGS_DIR = "/catalogs";
  const ACCEPTED_DISC_EXT = [".7z", ".zip", ".cue", ".bin", ".img", ".raw", ".iso", ".bfs"];
  const ACCEPTED_SAVE_EXT = [".mcr", ".mcd", ".srm", ".b3s", ".bof3save"];
  const REVOKE_OBJECT_URL_DELAY_MS = 60_000;
  const engine = document.querySelector<HTMLTemplateElement>("#engine")!.content.querySelector(
    "script",
  )!;
  if (new URLSearchParams(location.search).get("embed") === "studio") {
    installStudio(new URL(engine.getAttribute("src")!, document.baseURI).href);
    return;
  }

  const cache = new BlockCache();
  const workletAudio = createEnhancedWebAudioController({
    processorUrl: "./audio_worklet_processor.js",
  });
  let telemetryTimer: number | undefined;
  let audioPumpRaf: number | undefined;
  let toastTimer: number | undefined;
  let wasPlayingBeforeHide = false;
  const controller = new AbortController();
  window.addEventListener("pagehide", (event) => {
    syncSavesToIndexedDb();
    if (!event.persisted) {
      clearInterval(telemetryTimer);
      if (audioPumpRaf !== undefined) cancelAnimationFrame(audioPumpRaf);
      audioPumpRaf = undefined;
      workletAudio.destroy();
      controller.abort();
      cache.close();
    }
  });
  document.addEventListener("visibilitychange", () => {
    if (document.visibilityState === "hidden") {
      syncSavesToIndexedDb();
      wasPlayingBeforeHide = engineStarted && !isPaused;
      if (wasPlayingBeforeHide) {
        workletAudio.setPaused(true);
      }
    } else if (document.visibilityState === "visible") {
      if (wasPlayingBeforeHide && engineStarted && !isPaused) {
        workletAudio.setPaused(false);
        void resumeWebAudio();
      }
      wasPlayingBeforeHide = false;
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
  let discMountInFlight = false;
  let resolveRuntimeReady!: () => void;
  const runtimeReadyPromise = new Promise<void>((resolve) => {
    resolveRuntimeReady = resolve;
  });
  let resolveSourcesSettled!: () => void;
  const sourcesSettledPromise = new Promise<void>((resolve) => {
    resolveSourcesSettled = resolve;
  });
  let engineStarted = false;
  let isPaused = false;
  let isMuted = false;
  let selectedTurbo = 1;
  let audioArmed = false;
  let barPinned = false;
  let activeModalEl: HTMLElement | null = null;
  let prevModalFocus: HTMLElement | null = null;
  let touchHapticsEnabled = true;
  const devHistory: string[] = [];
  let devHistoryIdx = -1;
  let configuredRuntimeArgs: string[] = [];
  let pendingLaunchMount: EXTRACTOR.Mount | string | null = null;
  let cachedManifest: CachedDiscManifest | null = null;
  let savedFolder: SavedFolder | null = null;
  let savedFiles: SavedFiles | null = null;
  let rememberDiscEnabled = true;
  let autoLaunchCachedEnabled = false;
  let cacheWriteController: AbortController | null = null;
  let syncFsInFlight = false;
  let syncFsQueued = false;
  let syncFsRetryTimer: number | undefined;

  const commandBarEl = document.getElementById("command-bar");
  const barScrollEl = document.getElementById("bar-scroll")!;
  const barSwipeCueEl = document.getElementById("bar-swipe-cue");
  const barRevealBtnEl = document.getElementById("btn-bar-reveal");
  const speedBadgeEl = document.getElementById("speed-badge");
  const exitFullscreenBtnEl = document.getElementById("btn-exit-fullscreen");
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
  const overlayFilesBtnEl = document.getElementById("overlay-files-btn");
  const discFilesBtnEl = document.getElementById("disc-files-btn");
  const discFolderBtnEl = document.getElementById("disc-folder-btn");
  const overlayFolderBtnEl = document.getElementById("overlay-folder-btn");
  const changeDiscBtnEl = document.getElementById("btn-change-disc");
  const forgetCacheBtnEl = document.getElementById("btn-forget-cache");
  const rememberDiscToggleEl = document.querySelector<HTMLInputElement>("#remember-disc-toggle");
  const autoLaunchToggleEl = document.querySelector<HTMLInputElement>("#auto-launch-toggle");
  const cacheQuotaPillEl = document.getElementById("cache-quota-pill");
  const drawerCacheStatusEl = document.getElementById("drawer-cache-status");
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
  const resetModalEl = document.getElementById("reset-modal");
  const resetCancelBtnEl = document.getElementById("btn-reset-cancel");
  const resetConfirmBtnEl = document.getElementById("btn-reset-confirm");
  const quickSlotsGridEl = document.getElementById("quick-slots-grid");
  const padOpacitySliderEl = document.querySelector<HTMLInputElement>("#pad-opacity-slider");
  const padScaleSliderEl = document.querySelector<HTMLInputElement>("#pad-scale-slider");
  const padHapticsToggleEl = document.querySelector<HTMLInputElement>("#pad-haptics-toggle");
  const devCmdInputEl = document.querySelector<HTMLInputElement>("#dev-cmd-input");
  const devRunBtnEl = document.getElementById("btn-dev-run");
  const devConsoleOutEl = document.getElementById("dev-console-out");
  const devChips = Array.from(document.querySelectorAll<HTMLButtonElement>("[data-dev-cmd]"));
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
    syncBarSwipeCue();
  }

  function syncBarSwipeCue() {
    if (!barSwipeCueEl) return;
    const remaining = barScrollEl.scrollWidth - barScrollEl.clientWidth - barScrollEl.scrollLeft;
    barSwipeCueEl.classList.toggle("hidden", remaining <= 6);
  }

  function syncSpeedBadge(factor: number) {
    if (!speedBadgeEl) return;
    if (factor > 1) {
      speedBadgeEl.textContent = `${factor}x`;
      speedBadgeEl.setAttribute("aria-label", `Turbo speed ${factor}x`);
      speedBadgeEl.classList.remove("hidden");
    } else {
      speedBadgeEl.classList.add("hidden");
    }
  }

  function thumbKey(slot: number) {
    return `bof3_qslot_thumb_${slot}`;
  }

  async function saveQuickSlotThumbnail(slot: number) {
    if (!window.Module) return;
    try {
      const blob = await captureRuntimePng(window.Module, canvasEl);
      if (!blob) return;
      const bitmap = await createImageBitmap(blob);
      const off = document.createElement("canvas");
      off.width = 160;
      off.height = 120;
      const ctx = off.getContext("2d");
      if (ctx) {
        ctx.drawImage(bitmap, 0, 0, 160, 120);
        const url = off.toDataURL("image/jpeg", 0.72);
        try {
          localStorage.setItem(thumbKey(slot), url);
        } catch {
          // Quota exceeded; skip thumbnail persistence cleanly.
        }
      }
      bitmap.close();
    } catch {
      // Ignore thumbnail capture errors on headless/unsupported runtimes.
    }
  }

  function performQuickSave(slot: number) {
    const status = window.Module?._engine_web_quick_save?.(slot) ?? -1;
    if (status === 1) {
      void saveQuickSlotThumbnail(slot).then(() => refreshQuickSlotLabels());
      refreshQuickSlotLabels();
      // /saves is mounted with IDBFS { autoPersist: true }, which schedules
      // FS.syncfs(false) automatically on file close; do not start a second
      // concurrent syncfs call here.
    }
    showToast(describeQuickSaveResult(slot, status));
  }

  function performQuickLoad(slot: number) {
    const status = window.Module?._engine_web_quick_load?.(slot) ?? -1;
    showToast(describeQuickLoadResult(slot, status));
    if (status === 1) {
      canvasEl.focus();
    }
  }

  function refreshQuickSlotLabels() {
    const fs = window.Module?.FS;
    const mtimes: (number | null)[] = [];
    for (let i = 0; i < 4; i++) {
      let mtimeMs: number | null = null;
      if (fs && typeof fs.stat === "function") {
        try {
          const info = fs.stat(`${saveDir}/quick_slot_${i}.b3s`) as
            | { size?: number; mtime?: Date | number }
            | undefined;
          if (info && (info.size ?? 0) > 0) {
            mtimeMs = info.mtime instanceof Date ? info.mtime.getTime() : Number(info.mtime ?? Date.now());
          }
        } catch {
          mtimeMs = null;
        }
      }
      mtimes.push(mtimeMs);
      const opt = quickSlotEl?.options[i];
      if (opt) opt.textContent = formatQuickSlotOption(i, mtimeMs);
    }
    if (quickSlotsGridEl) {
      quickSlotsGridEl.replaceChildren();
      for (let i = 0; i < 4; i++) {
        const card = document.createElement("div");
        card.className = "qslot-card";
        let thumbUrl: string | null = null;
        if (mtimes[i] !== null) {
          try {
            thumbUrl = localStorage.getItem(thumbKey(i));
          } catch {
            thumbUrl = null;
          }
        }
        if (thumbUrl) {
          const img = document.createElement("img");
          img.className = "qslot-thumb";
          img.src = thumbUrl;
          img.alt = `Quick Slot ${i + 1} preview`;
          card.appendChild(img);
        } else {
          const empty = document.createElement("div");
          empty.className = "qslot-thumb";
          empty.textContent = mtimes[i] !== null ? "Saved" : "Empty";
          card.appendChild(empty);
        }
        const meta = document.createElement("div");
        meta.className = "qslot-meta";
        meta.textContent = formatQuickSlotOption(i, mtimes[i]);
        card.appendChild(meta);
        const actions = document.createElement("div");
        actions.className = "qslot-actions";
        const saveBtn = document.createElement("button");
        saveBtn.type = "button";
        saveBtn.className = "btn";
        saveBtn.textContent = "Save";
        saveBtn.disabled = !engineStarted;
        saveBtn.addEventListener("click", () => {
          if (quickSlotEl) quickSlotEl.value = String(i);
          performQuickSave(i);
        });
        const loadBtn = document.createElement("button");
        loadBtn.type = "button";
        loadBtn.className = "btn";
        loadBtn.textContent = "Load";
        loadBtn.disabled = !engineStarted;
        loadBtn.addEventListener("click", () => {
          if (quickSlotEl) quickSlotEl.value = String(i);
          performQuickLoad(i);
        });
        actions.append(saveBtn, loadBtn);
        card.appendChild(actions);
        quickSlotsGridEl.appendChild(card);
      }
    }
  }

  function setBarRevealed(revealed: boolean, pin: boolean = false) {
    if (!revealed) barPinned = false;
    else if (pin) barPinned = true;
    document.body.classList.toggle("bar-hovered", revealed || barPinned);
    barRevealBtnEl?.setAttribute("aria-expanded", revealed || barPinned ? "true" : "false");
  }

  function startAudioWorkletPump() {
    if (audioPumpRaf !== undefined) return;
    const step = () => {
      if (engineStarted && window.Module && workletAudio.isReady()) {
        workletAudio.pumpFromModule(window.Module);
      }
      audioPumpRaf = requestAnimationFrame(step);
    };
    audioPumpRaf = requestAnimationFrame(step);
  }

  function updateAudioUnlockIndicator() {
    if (!audioUnlockBtnEl) return;
    const ctx = window.Module?.SDL3?.audioContext;
    const running = workletAudio.isRunning() || Boolean(ctx && ctx.state === "running");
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

  async function resumeWorkletAudio(): Promise<"running" | "suspended" | null> {
    if (window.Module) workletAudio.bindModule(window.Module);
    const workletOk = workletAudio.isReady()
      ? await workletAudio.resume()
      : await workletAudio.start();
    if (!workletOk) return null;
    workletAudio.setMuted(isMuted);
    workletAudio.setPaused(isPaused);
    if (window.Module) workletAudio.bindModule(window.Module);
    startAudioWorkletPump();
    updateAudioUnlockIndicator();
    return workletAudio.isRunning() ? "running" : "suspended";
  }

  async function resumeWebAudio(): Promise<"running" | "suspended" | "uninitialized"> {
    try {
      const workletState = await resumeWorkletAudio();
      if (workletState) return workletState;
      const ctx = window.Module?.SDL3?.audioContext;
      if (!ctx) {
        updateAudioUnlockIndicator();
        return "uninitialized";
      }
      const needsResume = ctx.state === "suspended" || (ctx.state as string) === "interrupted";
      if (needsResume && typeof ctx.resume === "function") await ctx.resume();
      if (needsResume && (ctx.state as string) === "running") {
        window.Module?._engine_web_set_muted?.(muteBtnEl?.classList.contains("active") ? 1 : 0);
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
    drawerBtnEl?.setAttribute("aria-expanded", String(open));
    if (drawerEl) drawerEl.inert = !open;
    syncTouchPad();
  }

  function applyAspectClass(aspect: string) {
    canvasWrapEl.classList.remove(
      "aspect-4-3",
      "aspect-16-9",
      "aspect-16-10",
      "aspect-21-9",
      "aspect-32-9",
      "aspect-auto",
    );
    if (aspect === "16:9") canvasWrapEl.classList.add("aspect-16-9");
    else if (aspect === "16:10") canvasWrapEl.classList.add("aspect-16-10");
    else if (aspect === "21:9") canvasWrapEl.classList.add("aspect-21-9");
    else if (aspect === "32:9") canvasWrapEl.classList.add("aspect-32-9");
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
        syncSpeedBadge(eng.turbo);
        if (eng.muted !== isMuted && muteBtnEl) {
          isMuted = eng.muted;
          muteBtnEl.textContent = isMuted ? "Unmute" : "Mute";
          muteBtnEl.classList.toggle("active", isMuted);
        }
        if (volumeSliderEl && Number.isFinite(eng.volume)) {
          const pct = Math.round(Math.max(0, Math.min(1, eng.volume)) * 100);
          if (document.activeElement !== volumeSliderEl && Number(volumeSliderEl.value) !== pct) {
            volumeSliderEl.value = String(pct);
          }
        }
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
          refreshQuickSlotLabels();
        }
        window.Module.removeRunDependency?.("idbfs");
      });
    } catch (err) {
      setPill(savesStatusEl, "IDBFS: ready", true);
      appendLog("IDBFS mount skipped: " + err);
      window.Module.removeRunDependency?.("idbfs");
    }
  }

  function syncSavesToIndexedDb(onDone?: (err: unknown) => void) {
    if (saveBackend === "memory") return;
    const fs = window.Module?.FS as
      | (typeof window.Module.FS & { syncFSRequests?: number; __bof3SyncInFlight?: boolean })
      | undefined;
    if (!fs) return;
    if (syncFsInFlight || fs.__bof3SyncInFlight || (fs.syncFSRequests ?? 0) > 0) {
      syncFsQueued = true;
      if (syncFsRetryTimer === undefined && !syncFsInFlight) {
        syncFsRetryTimer = window.setTimeout(() => {
          syncFsRetryTimer = undefined;
          if (syncFsQueued) {
            syncFsQueued = false;
            syncSavesToIndexedDb(onDone);
          }
        }, 120);
      }
      return;
    }
    syncFsInFlight = true;
    fs.syncfs(false, (err) => {
      syncFsInFlight = false;
      onDone?.(err);
      if (syncFsQueued) {
        syncFsQueued = false;
        syncSavesToIndexedDb();
      }
    });
  }

  function flushSaves() {
    if (saveBackend === "memory") {
      showToast("Memory backend active; use Export save.");
      return;
    }
    if (!window.Module || !window.Module.FS) return;
    syncSavesToIndexedDb((err) => {
      if (err) {
        setPill(savesStatusEl, "IDBFS: sync failed", false, true);
        appendLog("IDBFS save error: " + formatError(err));
      } else {
        setPill(savesStatusEl, "IDBFS: synced", true);
        appendLog("Synced " + saveDir + " to IndexedDB.");
        showToast("Saves synced to IndexedDB");
      }
    });
  }

  function formatError(err: unknown): string {
    if (err instanceof Error && err.message) return err.message;
    if (err && typeof err === "object") {
      const rec = err as { message?: unknown; name?: unknown; errno?: unknown };
      if (typeof rec.message === "string" && rec.message) return rec.message;
      if (typeof rec.name === "string" && typeof rec.errno === "number") {
        return `${rec.name} (errno ${rec.errno})`;
      }
    }
    return String(err);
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
    const discPath = typeof mount === "string"
      ? mount
      : mount.cuePath || mount.bfsPath || mount.dirPath || DISC_DIR;
    const args = SOURCES.buildBrowserLaunchArgs({
      discFlag: typeof mount === "string" ? "--disc-url" : "--disc",
      discPath,
      saveDir,
      preset: presetSelectEl?.value,
      aspect: aspectSelectEl?.value,
      extraArgs: configuredRuntimeArgs,
    });
    setOverlayStatus("Starting engine...", "Booting " + discPath);
    appendLog("Launching engine: bof3-enhanced " + args.join(" "));
    engineStarted = true;
    try {
      await launch(window.Module, args);
    } catch (err) {
      engineStarted = false;
      const msg = formatError(err);
      clearInterval(telemetryTimer);
      telemetryTimer = undefined;
      setPill(discStatusEl, "Boot failed", false, true);
      setPill(telemetryPillEl, "Error", false, true);
      setOverlayStatus("Engine failed to start", msg, true);
      appendLog("Engine boot failed: " + msg);
      return;
    }
    hideOverlay();
    document.body.classList.add("theater-active");
    syncBarSwipeCue();
    setDrawerOpen(false);
    setEngineControlsEnabled(true);
    // Sync any pre-launch audio/turbo controls into the freshly booted engine.
    if (isMuted) window.Module._engine_web_set_muted?.(1);
    if (volumeSliderEl) {
      const vol = Number(volumeSliderEl.value) / 100;
      if (vol < 0.999) window.Module._engine_web_set_volume?.(vol);
    }
    if (selectedTurbo !== 1) window.Module._engine_web_set_turbo?.(selectedTurbo);
    syncSpeedBadge(selectedTurbo);
    refreshQuickSlotLabels();
    startTelemetryLoop();
    canvasEl.focus();
    void resumeWebAudio();
  }

  function reportMountedDisc(mount: EXTRACTOR.Mount) {
    if (!mount) return;
    const targetLabel = mount.cuePath || mount.bfsPath || mount.dirPath || DISC_DIR;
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

  async function waitForRuntimeReady(reason: string) {
    if (runtimeReady) return;
    setOverlayStatus("Waiting for WebAssembly runtime...", reason);
    appendLog("Waiting for WebAssembly runtime: " + reason);
    await runtimeReadyPromise;
  }

  async function applySourcesConfig() {
    if (sourcesReady) return;
    sourcesReady = true;
    const querySrc = new URLSearchParams(location.search).get("sources")?.trim() || "";
    const metaSrc = document.querySelector<HTMLMetaElement>('meta[name="bof3-sources"]')?.content.trim() || "";
    const targetUrl = querySrc || metaSrc || "./sources.toml";
    try {
      const result = await SOURCES.loadSourcesToml(targetUrl);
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
    } finally {
      resolveSourcesSettled();
    }
  }

  async function refreshCacheQuotaBadge(activeLabel?: string) {
    if (activeLabel) {
      setPill(cacheQuotaPillEl, activeLabel, true);
      if (drawerCacheStatusEl) drawerCacheStatusEl.textContent = "Browser cache: " + activeLabel;
      return;
    }
    const quota = await checkOpfsQuota();
    if (!quota.supported) {
      setPill(cacheQuotaPillEl, "Cache: IDB handles only", false);
      if (drawerCacheStatusEl) {
        drawerCacheStatusEl.textContent = "OPFS unavailable; using browser handle fallback.";
      }
      return;
    }
    const availText = quota.quota > 0 ? ` (${formatByteSize(quota.available)} free)` : "";
    if (cachedManifest) {
      const label = `Cached: ${formatByteSize(cachedManifest.totalBytes)}${availText}`;
      setPill(cacheQuotaPillEl, label, true);
      if (drawerCacheStatusEl) {
        drawerCacheStatusEl.textContent = `Cached "${cachedManifest.name}" (${formatByteSize(cachedManifest.totalBytes)}) in OPFS${availText}.`;
      }
    } else {
      const label = `Cache: empty${availText}`;
      setPill(cacheQuotaPillEl, label, false);
      if (drawerCacheStatusEl) {
        drawerCacheStatusEl.textContent = `Browser cache empty${availText}.`;
      }
    }
  }

  function scheduleOpfsCacheSave(
    entries: DiscEntry[],
    meta: { name: string; kind: "image" | "folder"; entryPath: string },
  ) {
    if (!rememberDiscEnabled || entries.length === 0) return;
    const totalBytes = entries.reduce((sum, e) => sum + e.file.size, 0);
    if (totalBytes <= 0) return;
    cacheWriteController?.abort();
    const ctrl = new AbortController();
    cacheWriteController = ctrl;
    void checkOpfsQuota(totalBytes).then(async (quota) => {
      if (ctrl.signal.aborted || !quota.supported) return;
      if (!quota.enough) {
        appendLog(
          `Skipping OPFS disc cache: need ${formatByteSize(totalBytes)}, available ${formatByteSize(quota.available)}.`,
        );
        return;
      }
      let lastPct = -1;
      try {
        const manifest = await saveDiscToOpfsCache(
          entries.map((e) => ({ relPath: e.relPath || e.file.name, file: e.file })),
          meta,
          {
            signal: ctrl.signal,
            onProgress(written, total) {
              const pct = total > 0 ? Math.min(100, Math.round((written / total) * 100)) : 100;
              if (pct !== lastPct && (pct === 100 || pct - lastPct >= 5)) {
                lastPct = pct;
                void refreshCacheQuotaBadge(`Caching disc: ${pct}%`);
              }
            },
          },
        );
        if (manifest && !ctrl.signal.aborted) {
          cachedManifest = manifest;
          renderSavedFolderBanner();
          await refreshCacheQuotaBadge();
          appendLog(
            `Cached "${manifest.name}" (${formatByteSize(manifest.totalBytes)}, ${manifest.files.length} file(s)) in OPFS.`,
          );
        }
      } catch (err) {
        if (!ctrl.signal.aborted) {
          appendLog("OPFS disc cache skipped: " + err);
          await refreshCacheQuotaBadge();
        }
      }
    });
  }

  async function writeDiscEntries(
    entryList: DiscEntry[],
    opts: { fromOpfsCache?: boolean; displayName?: string } = {},
  ) {
    if (discMountInFlight || engineStarted) return;
    discMountInFlight = true;
    setDrawerOpen(false);
    try {
      const validEntries = (entryList || []).filter((entry) => Boolean(entry && entry.file));
      await waitForRuntimeReady("Preparing virtual filesystem before mounting disc.");
      if (engineStarted) return;
      const extractedPrefix = EXTRACTOR.detectExtractedDiscRoot(
        validEntries.map((entry) => entry.relPath || entry.file.webkitRelativePath || entry.file.name),
      );
      if (extractedPrefix !== null) {
        if (!ensureDir(DISC_DIR)) {
          const msg = "Runtime filesystem is not ready yet.";
          appendLog(msg);
          setOverlayStatus("Runtime not ready", msg, true);
          return;
        }
        discListEl.innerHTML = "";
        try {
          const createdDirs = new Set<string>([DISC_DIR]);
          const cachedEntries: DiscEntry[] = [];
          let mountedCount = 0;
          let totalBytes = 0;
          const prefixSlash = extractedPrefix ? extractedPrefix + "/" : "";
          for (const entry of validEntries) {
            const rawRel = entry.relPath || entry.file.webkitRelativePath || entry.file.name;
            let safeRel = "";
            try {
              safeRel = sanitizeRelativePath(rawRel);
            } catch {
              continue;
            }
            if (prefixSlash && !safeRel.startsWith(prefixSlash)) continue;
            const target = DISC_DIR + "/" + safeRel;
            const parent = parentDirOf(target);
            if (parent && !createdDirs.has(parent)) {
              ensureDir(parent);
              createdDirs.add(parent);
            }
            if (entry.file.size === 0) {
              window.Module.FS.writeFile(target, new Uint8Array(0));
            } else if (window.Module.bof3Streaming) {
              cache.mount(window.Module.FS, target, local(entry.file));
            } else {
              window.Module.FS.writeFile(target, new Uint8Array(await entry.file.arrayBuffer()));
            }
            cachedEntries.push({ relPath: safeRel, file: entry.file });
            totalBytes += entry.file.size;
            mountedCount += 1;
            if (mountedCount <= 20) {
              addListItem(discListEl, target + " (" + entry.file.size.toLocaleString() + " bytes)");
            }
          }
          if (mountedCount > 20) {
            addListItem(discListEl, `... and ${mountedCount - 20} more extracted disc files`);
          }
          const dirPath = extractedPrefix ? DISC_DIR + "/" + extractedPrefix : DISC_DIR;
          if (!opts.fromOpfsCache) {
            scheduleOpfsCacheSave(cachedEntries, {
              name: opts.displayName || extractedPrefix || "Extracted disc",
              kind: "folder",
              entryPath: extractedPrefix,
            });
          }
          reportMountedDisc({
            cuePath: null,
            bfsPath: null,
            dirPath,
            tracks: [{ name: extractedPrefix || ".", path: dirPath, type: "EXTRACTED", bytes: totalBytes }],
            totalBytes,
            format: "extracted",
            fromExtractedCache: false,
          });
        } catch (err) {
          hideProgress();
          const msg = formatError(err);
          setPill(discStatusEl, "Disc load error", false, true);
          setOverlayStatus("Disc load failed", msg, true);
          appendLog("Disc load failed: " + msg);
        }
        return;
      }

      const entries = validEntries.filter((entry) =>
        hasExtension(entry.relPath || entry.file.name, ACCEPTED_DISC_EXT)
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
            if (!opts.fromOpfsCache) {
              scheduleOpfsCacheSave([{ relPath: file.name, file }], {
                name: opts.displayName || file.name,
                kind: "image",
                entryPath: file.name,
              });
            }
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
        if (!opts.fromOpfsCache) {
          const primary = entries.find((e) => /\.cue$/i.test(e.relPath || e.file.name)) ?? entries[0];
          scheduleOpfsCacheSave(entries, {
            name: opts.displayName || primary.file.name,
            kind: "image",
            entryPath: primary.relPath || primary.file.name,
          });
        }
        reportMountedDisc({ ...mount, format: "local", fromExtractedCache: false });
      } catch (err) {
        hideProgress();
        const msg = formatError(err);
        setPill(discStatusEl, "Disc load error", false, true);
        setOverlayStatus("Disc load failed", msg, true);
        appendLog("Disc load failed: " + msg);
      }
    } finally {
      discMountInFlight = false;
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
    if (cachedManifest) {
      resumeFolderBtnEl.textContent =
        `Play Cached Disc (${cachedManifest.name}, ${formatByteSize(cachedManifest.totalBytes)})`;
      resumeBannerEl.classList.remove("hidden");
    } else if (savedFolder) {
      resumeFolderBtnEl.textContent = "Resume " + savedFolder.name;
      resumeBannerEl.classList.remove("hidden");
    } else if (savedFiles) {
      resumeFolderBtnEl.textContent = "Resume " + savedFiles.name;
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
    await writeDiscEntries(entries, { displayName: rootHandle.name || "Disc folder" });
  }

  async function launchFromFileHandles(handles: FileSystemFileHandle[]) {
    const entries: DiscEntry[] = [];
    for (const handle of handles) {
      const file = await handle.getFile();
      entries.push({ relPath: file.name, file });
    }
    await saveDiscFileHandles(handles);
    const primary = handles.find((h) => /\.cue$/i.test(h.name)) ?? handles[0];
    savedFiles = { name: primary.name || "Disc image", handles, savedAt: Date.now() };
    renderSavedFolderBanner();
    await writeDiscEntries(entries, { displayName: primary.name });
  }

  async function pickDiscFiles() {
    resumeWebAudio();
    if (typeof window.showOpenFilePicker === "function") {
      try {
        const handles = await window.showOpenFilePicker({
          multiple: true,
          types: coarsePointer ? undefined : [{
            description: "PS1 disc images and archives",
            accept: { "application/octet-stream": ACCEPTED_DISC_EXT },
          }],
        });
        if (handles.length > 0) {
          await launchFromFileHandles(handles);
          return;
        }
      } catch (err) {
        if (err instanceof DOMException && err.name === "AbortError") return;
        appendLog("File picker API unavailable (" + err + "); falling back to file input.");
      }
    }
    discInputEl.value = "";
    discInputEl.click();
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

  async function resumeCachedOrSavedDisc() {
    resumeWebAudio();
    if (cachedManifest) {
      const entries = await openOpfsCachedDiscEntries(cachedManifest);
      if (entries && entries.length > 0) {
        appendLog(`Resuming cached disc "${cachedManifest.name}" from OPFS (${entries.length} file(s)).`);
        await writeDiscEntries(entries, { fromOpfsCache: true, displayName: cachedManifest.name });
        return;
      }
      appendLog("Cached OPFS disc is incomplete; clearing cache.");
      await clearOpfsDiscCache();
      cachedManifest = null;
      renderSavedFolderBanner();
      await refreshCacheQuotaBadge();
    }
    if (savedFolder) {
      try {
        const granted = await ensureFolderReadPermission(savedFolder.handle);
        if (!granted) {
          showToast("Folder read permission denied");
          return;
        }
        await launchFromDirectoryHandle(savedFolder.handle);
        return;
      } catch (err) {
        appendLog("Cannot resume folder: " + err);
        showToast("Saved folder unavailable; pick again");
      }
    }
    if (savedFiles) {
      try {
        const granted = await ensureHandlesReadPermission(savedFiles.handles);
        if (!granted) {
          showToast("File read permission denied");
          return;
        }
        await launchFromFileHandles(savedFiles.handles);
        return;
      } catch (err) {
        appendLog("Cannot resume files: " + err);
        showToast("Saved files unavailable; pick again");
      }
    }
  }

  async function forgetAllCachedDiscs() {
    cacheWriteController?.abort();
    cacheWriteController = null;
    await Promise.all([clearOpfsDiscCache(), clearDiscFolderHandle(), clearDiscFileHandles()]);
    cachedManifest = null;
    savedFolder = null;
    savedFiles = null;
    renderSavedFolderBanner();
    await refreshCacheQuotaBadge();
    showToast("Cleared cached disc");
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
    if (items && items.length > 0) {
      const firstHandleFn = (items[0] as DataTransferItem & {
        getAsFileSystemHandle?: () => Promise<FileSystemHandle | null>;
      }).getAsFileSystemHandle;
      if (typeof firstHandleFn === "function") {
        try {
          const handlePromises: Promise<FileSystemHandle | null>[] = [];
          for (const item of items) {
            const fn = (item as DataTransferItem & {
              getAsFileSystemHandle?: () => Promise<FileSystemHandle | null>;
            }).getAsFileSystemHandle;
            if (typeof fn === "function") handlePromises.push(fn.call(item));
          }
          const handles = (await Promise.all(handlePromises)).filter(
            (h): h is FileSystemHandle => Boolean(h),
          );
          const dir = handles.find((h): h is FileSystemDirectoryHandle => h.kind === "directory");
          if (dir) {
            await launchFromDirectoryHandle(dir);
            return;
          }
          const files = handles.filter((h): h is FileSystemFileHandle => h.kind === "file");
          if (files.length > 0) {
            await launchFromFileHandles(files);
            return;
          }
        } catch {
          // Fall through to webkitGetAsEntry / FileList handling.
        }
      }
    }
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
    await waitForRuntimeReady("Preparing save filesystem before importing save.");
    if (!ensureDir(saveDir)) return;
    const target = saveDir + "/" + file.name;
    const data = new Uint8Array(await file.arrayBuffer());
    window.Module.FS.writeFile(target, data);
    appendLog("Imported save file: " + target);
    flushSaves();
  }

  function triggerDeferredDownload(blob: Blob, filename: string) {
    const url = URL.createObjectURL(blob);
    const link = document.createElement("a");
    link.href = url;
    link.download = filename;
    link.click();
    window.setTimeout(() => URL.revokeObjectURL(url), REVOKE_OBJECT_URL_DELAY_MS);
  }

  function collectSaveEntries(names: string[]): { name: string; data: Uint8Array }[] {
    const entries: { name: string; data: Uint8Array }[] = [];
    for (const name of names) {
      try {
        entries.push({ name, data: window.Module!.FS!.readFile(saveDir + "/" + name) });
      } catch (err) {
        appendLog("Skipping unreadable save " + name + ": " + err);
      }
    }
    return entries;
  }

  function exportSaveFile() {
    if (!runtimeReady || !window.Module || !window.Module.FS) {
      showToast("Runtime filesystem is not ready yet");
      return;
    }
    let candidates: string[] = [];
    try {
      candidates = window.Module.FS.readdir(saveDir)
        .filter((name) => hasExtension(name, ACCEPTED_SAVE_EXT))
        .sort();
    } catch (err) {
      appendLog("Cannot read " + saveDir + ": " + err);
      return;
    }
    if (candidates.length === 0) {
      showToast("No save files found in " + saveDir);
      return;
    }
    if (candidates.length === 1) {
      const chosen = candidates[0];
      const bytes = window.Module.FS.readFile(saveDir + "/" + chosen);
      triggerDeferredDownload(new Blob([bytes], { type: "application/octet-stream" }), chosen);
      showToast("Exported " + chosen);
      return;
    }
    const entries = collectSaveEntries(candidates);
    if (entries.length === 0) {
      showToast("No readable save files found in " + saveDir);
      return;
    }
    const archive = buildStoreZip(entries);
    triggerDeferredDownload(new Blob([archive], { type: "application/zip" }), "bof3-saves.zip");
    showToast(`Exported ${entries.length} save files (bof3-saves.zip)`);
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
        workletAudio.bindModule(window.Module);
        resolveRuntimeReady();
        void applySourcesConfig();
        if (pendingLaunchMount) void launchEngine(pendingLaunchMount);
      },
    } satisfies Partial<Runtime>,
  });
  const script = document.createElement("script");
  script.src = engine.getAttribute("src")!;
  document.body.append(script);

  // Restore Tier 1 OPFS cached disc + Tier 2 IDB handles + persisted preferences
  try {
    const savedRemember = localStorage.getItem("bof3_remember_disc");
    const savedAuto = localStorage.getItem("bof3_auto_launch_cache");
    if (savedRemember !== null) rememberDiscEnabled = savedRemember !== "0";
    if (savedAuto !== null) autoLaunchCachedEnabled = savedAuto === "1";
  } catch {
    // Storage unavailable; keep defaults.
  }
  if (rememberDiscToggleEl) rememberDiscToggleEl.checked = rememberDiscEnabled;
  if (autoLaunchToggleEl) autoLaunchToggleEl.checked = autoLaunchCachedEnabled;
  rememberDiscToggleEl?.addEventListener("change", () => {
    rememberDiscEnabled = rememberDiscToggleEl.checked;
    try { localStorage.setItem("bof3_remember_disc", rememberDiscEnabled ? "1" : "0"); } catch {}
  });
  autoLaunchToggleEl?.addEventListener("change", () => {
    autoLaunchCachedEnabled = autoLaunchToggleEl.checked;
    try { localStorage.setItem("bof3_auto_launch_cache", autoLaunchCachedEnabled ? "1" : "0"); } catch {}
  });

  void Promise.all([
    loadDiscFromOpfsCache(),
    loadDiscFolderHandle(),
    loadDiscFileHandles(),
    checkOpfsQuota(),
  ]).then(async ([manifest, folder, files, quota]) => {
    cachedManifest = manifest;
    savedFolder = folder;
    savedFiles = files;
    if (!quota.supported && localStorage.getItem("bof3_remember_disc") === null) {
      rememberDiscEnabled = false;
      if (rememberDiscToggleEl) rememberDiscToggleEl.checked = false;
    }
    renderSavedFolderBanner();
    await refreshCacheQuotaBadge();
    let skipAuto = false;
    try {
      skipAuto = sessionStorage.getItem("bof3_skip_autolaunch") === "1";
      sessionStorage.removeItem("bof3_skip_autolaunch");
    } catch {}
    if (manifest && autoLaunchCachedEnabled && !skipAuto) {
      if (!runtimeReady) {
        setOverlayStatus(
          "Waiting for WebAssembly runtime...",
          `Preparing cached disc "${manifest.name}" for auto-launch...`,
        );
      }
      const ready = await waitForAutoLaunchReady({
        runtimeReady: runtimeReadyPromise,
        sourcesSettled: sourcesSettledPromise,
        canLaunch: () =>
          Boolean(
            cachedManifest && autoLaunchCachedEnabled && !activeConfig && !engineStarted &&
              !discMountInFlight,
          ),
      });
      if (ready) {
        void resumeCachedOrSavedDisc();
      }
    }
  });

  // Touch gamepad + persisted opacity/scale/haptics preferences
  function applyTouchPadPrefs() {
    if (touchPadRootEl) {
      const opacity = Number(padOpacitySliderEl?.value || "100") / 100;
      const scale = Number(padScaleSliderEl?.value || "100") / 100;
      touchPadRootEl.style.setProperty("--pad-opacity", String(Math.max(0.35, Math.min(1, opacity))));
      touchPadRootEl.style.setProperty("--pad-scale", String(Math.max(0.8, Math.min(1.25, scale))));
    }
    touchHapticsEnabled = padHapticsToggleEl ? padHapticsToggleEl.checked : true;
  }
  try {
    const savedOpacity = localStorage.getItem("bof3_pad_opacity");
    const savedScale = localStorage.getItem("bof3_pad_scale");
    const savedHaptics = localStorage.getItem("bof3_pad_haptics");
    if (savedOpacity && padOpacitySliderEl) padOpacitySliderEl.value = savedOpacity;
    if (savedScale && padScaleSliderEl) padScaleSliderEl.value = savedScale;
    if (savedHaptics !== null && padHapticsToggleEl) padHapticsToggleEl.checked = savedHaptics !== "0";
  } catch {
    // Storage unavailable; keep defaults.
  }
  applyTouchPadPrefs();
  padOpacitySliderEl?.addEventListener("input", () => {
    applyTouchPadPrefs();
    try { localStorage.setItem("bof3_pad_opacity", padOpacitySliderEl.value); } catch {}
  });
  padScaleSliderEl?.addEventListener("input", () => {
    applyTouchPadPrefs();
    try { localStorage.setItem("bof3_pad_scale", padScaleSliderEl.value); } catch {}
  });
  padHapticsToggleEl?.addEventListener("change", () => {
    applyTouchPadPrefs();
    try { localStorage.setItem("bof3_pad_haptics", padHapticsToggleEl.checked ? "1" : "0"); } catch {}
  });

  const touchPad = touchPadRootEl
    ? createTouchPad(
      touchPadRootEl,
      (mask) => window.Module?._engine_web_set_virtual_pad?.(mask),
      { haptics: () => touchHapticsEnabled },
    )
    : null;
  const coarsePointer = window.matchMedia("(pointer: coarse)").matches;
  let padEnabled = coarsePointer;
  function syncTouchPad() {
    const body = document.body.classList;
    const playing = body.contains("theater-active") && !body.contains("drawer-open") && !activeModalEl && !isPaused;
    const visible = padEnabled && playing;
    if (touchPad && touchPad.isVisible() !== visible) touchPad.setVisible(visible);
    touchPadBtnEl?.classList.toggle("active", padEnabled);
    touchPadBtnEl?.setAttribute("aria-pressed", String(padEnabled));
  }
  syncTouchPad();
  refreshQuickSlotLabels();

  // Keep --bar-h synced with actual rendered command-bar height
  syncCommandBarHeight();
  if (commandBarEl && typeof ResizeObserver !== "undefined") {
    const barObserver = new ResizeObserver(() => syncCommandBarHeight());
    barObserver.observe(commandBarEl);
  }
  window.addEventListener("resize", syncCommandBarHeight);
  barScrollEl.addEventListener("scroll", syncBarSwipeCue, { passive: true });
  barSwipeCueEl?.addEventListener("click", () => {
    barScrollEl.scrollBy({ left: 180, behavior: "smooth" });
  });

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
    barScrollEl.scrollLeft = 0;
    if (playPauseBtnEl && !playPauseBtnEl.disabled) {
      playPauseBtnEl.focus();
    } else {
      drawerBtnEl?.focus();
    }
  });
  if (drawerEl) drawerEl.inert = !document.body.classList.contains("drawer-open");

  // Wire controls
  function focusGameplay() {
    if (document.body.classList.contains("theater-active") && barPinned) {
      setBarRevealed(false, false);
    }
    void resumeWebAudio();
    canvasEl.focus();
  }
  canvasEl.addEventListener("pointerdown", focusGameplay);
  touchPadRootEl?.addEventListener("pointerdown", focusGameplay);
  canvasEl.addEventListener("keydown", () => void resumeWebAudio());

  playPauseBtnEl?.addEventListener("click", () => {
    if (!engineStarted) return;
    isPaused = !isPaused;
    syncTouchPad();
    workletAudio.setPaused(isPaused);
    window.Module?._engine_web_set_paused?.(isPaused ? 1 : 0);
    playPauseBtnEl.textContent = isPaused ? "Resume" : "Pause";
    playPauseBtnEl.classList.toggle("active", isPaused);
    if (!isPaused) canvasEl.focus();
  });

  function openModal(modal: HTMLElement | null, focusTarget: HTMLElement | null) {
    if (!modal) return;
    if (activeModalEl && activeModalEl !== modal) activeModalEl.classList.add("hidden");
    prevModalFocus = document.activeElement instanceof HTMLElement ? document.activeElement : null;
    activeModalEl = modal;
    syncTouchPad();
    if (commandBarEl) commandBarEl.inert = true;
    if (barRevealBtnEl) barRevealBtnEl.inert = true;
    if (stageEl) stageEl.inert = true;
    modal.classList.remove("hidden");
    focusTarget?.focus();
  }

  function closeActiveModal() {
    if (!activeModalEl) return;
    activeModalEl.classList.add("hidden");
    activeModalEl = null;
    syncTouchPad();
    if (commandBarEl) commandBarEl.inert = false;
    if (barRevealBtnEl) barRevealBtnEl.inert = false;
    if (stageEl) stageEl.inert = false;
    prevModalFocus?.focus();
    prevModalFocus = null;
  }

  resetBtnEl?.addEventListener("click", () => {
    if (!engineStarted) return;
    openModal(resetModalEl, resetCancelBtnEl);
  });
  resetCancelBtnEl?.addEventListener("click", closeActiveModal);
  resetModalEl?.addEventListener("click", (event) => {
    if (event.target === resetModalEl) closeActiveModal();
  });
  resetConfirmBtnEl?.addEventListener("click", () => {
    isPaused = false;
    closeActiveModal();
    if (playPauseBtnEl) {
      playPauseBtnEl.textContent = "Pause";
      playPauseBtnEl.classList.remove("active");
    }
    workletAudio.setPaused(false);
    workletAudio.reset();
    window.Module?._engine_web_set_paused?.(0);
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
      syncSpeedBadge(factor);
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
    workletAudio.setMuted(isMuted);
    window.Module?._engine_web_set_muted?.(isMuted ? 1 : 0);
    muteBtnEl.textContent = isMuted ? "Unmute" : "Mute";
    muteBtnEl.classList.toggle("active", isMuted);
  });

  volumeSliderEl?.addEventListener("input", () => {
    const vol = Number(volumeSliderEl.value) / 100;
    window.Module?._engine_web_set_volume?.(vol);
  });

  quickSaveBtnEl?.addEventListener("click", () => {
    performQuickSave(Number(quickSlotEl?.value || "0"));
  });

  quickLoadBtnEl?.addEventListener("click", () => {
    performQuickLoad(Number(quickSlotEl?.value || "0"));
  });

  screenshotBtnEl?.addEventListener("click", () => {
    if (!window.Module) return;
    void captureRuntimePng(window.Module, canvasEl).then((blob) => {
      if (!blob) {
        showToast("Screenshot unavailable");
        return;
      }
      triggerDeferredDownload(blob, "bof3-screenshot-" + Date.now() + ".png");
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

  function runDevConsoleCommand(raw: string) {
    const cmd = raw.trim();
    if (!cmd) return;
    if (devHistory[devHistory.length - 1] !== cmd) devHistory.push(cmd);
    devHistoryIdx = devHistory.length;
    const appendDev = (text: string) => {
      if (!devConsoleOutEl) return;
      devConsoleOutEl.textContent += text + "\n";
      devConsoleOutEl.scrollTop = devConsoleOutEl.scrollHeight;
    };
    appendDev("> " + cmd);
    if (!engineStarted || !window.Module?.ccall) {
      appendDev("[error] Start a game before running dev console commands.");
      return;
    }
    try {
      const json = String(window.Module.ccall("engine_web_dev_exec", "string", ["string"], [cmd]) || "");
      const parsed = JSON.parse(json) as { ok?: boolean; lines?: { severity?: string; text?: string }[] };
      for (const line of parsed.lines || []) {
        appendDev(line.severity && line.severity !== "info" ? `[${line.severity}] ${line.text ?? ""}` : String(line.text ?? ""));
      }
    } catch (err) {
      appendDev("[error] " + String(err));
    }
  }

  devRunBtnEl?.addEventListener("click", () => {
    if (!devCmdInputEl) return;
    const cmd = devCmdInputEl.value;
    devCmdInputEl.value = "";
    runDevConsoleCommand(cmd);
  });
  devCmdInputEl?.addEventListener("keydown", (event) => {
    if (event.key === "Enter") {
      event.preventDefault();
      const cmd = devCmdInputEl.value;
      devCmdInputEl.value = "";
      runDevConsoleCommand(cmd);
    } else if (event.key === "ArrowUp" && devHistory.length > 0) {
      event.preventDefault();
      devHistoryIdx = Math.max(0, devHistoryIdx - 1);
      devCmdInputEl.value = devHistory[devHistoryIdx] ?? "";
    } else if (event.key === "ArrowDown" && devHistory.length > 0) {
      event.preventDefault();
      devHistoryIdx = Math.min(devHistory.length, devHistoryIdx + 1);
      devCmdInputEl.value = devHistory[devHistoryIdx] ?? "";
    }
  });
  for (const chip of devChips) {
    chip.addEventListener("click", () => runDevConsoleCommand(chip.dataset.devCmd || ""));
  }

  function updateGamepadStatus() {
    if (gamepadStatusEl) gamepadStatusEl.textContent = describeConnectedGamepads();
  }

  controlsBtnEl?.addEventListener("click", () => {
    updateGamepadStatus();
    openModal(controlsModalEl, controlsCloseBtnEl);
  });
  controlsCloseBtnEl?.addEventListener("click", closeActiveModal);
  controlsModalEl?.addEventListener("click", (event) => {
    if (event.target === controlsModalEl) closeActiveModal();
  });
  window.addEventListener("keydown", (event) => {
    if (activeModalEl) {
      if (event.key === "Escape") {
        event.preventDefault();
        closeActiveModal();
        return;
      }
      if (event.key === "Tab") {
        const focusables = Array.from(
          activeModalEl.querySelectorAll<HTMLElement>(
            'button:not([disabled]), [href], input:not([disabled]), select:not([disabled]), textarea:not([disabled]), [tabindex]:not([tabindex="-1"])',
          ),
        );
        if (focusables.length > 0) {
          const first = focusables[0];
          const last = focusables[focusables.length - 1];
          const active = document.activeElement as HTMLElement | null;
          if (event.shiftKey && (!active || active === first || !activeModalEl.contains(active))) {
            event.preventDefault();
            last.focus();
          } else if (!event.shiftKey && (!active || active === last || !activeModalEl.contains(active))) {
            event.preventDefault();
            first.focus();
          }
        }
      }
      return;
    }
    if (event.key === "Escape" && document.body.classList.contains("drawer-open")) {
      event.preventDefault();
      setDrawerOpen(false);
      drawerBtnEl?.focus();
    }
  });
  window.addEventListener("gamepadconnected", (event) => {
    updateGamepadStatus();
    showToast("Gamepad connected: " + (event.gamepad?.id || "Controller"));
  });
  window.addEventListener("gamepaddisconnected", () => {
    updateGamepadStatus();
    showToast("Gamepad disconnected");
  });

  touchPadBtnEl?.addEventListener("click", () => {
    padEnabled = !padEnabled;
    syncTouchPad();
  });

  function syncFullscreenButton() {
    const active = Boolean(document.fullscreenElement);
    if (fullscreenBtnEl) {
      fullscreenBtnEl.textContent = active ? "Exit Full" : "Full";
      fullscreenBtnEl.setAttribute("aria-label", active ? "Exit fullscreen" : "Toggle fullscreen");
      fullscreenBtnEl.setAttribute("aria-pressed", active ? "true" : "false");
      fullscreenBtnEl.classList.toggle("active", active);
    }
    exitFullscreenBtnEl?.classList.toggle("hidden", !active);
  }
  document.addEventListener("fullscreenchange", syncFullscreenButton);

  function exitFullscreenNow() {
    if (!document.fullscreenElement) return;
    void document.exitFullscreen().catch(() => showToast("Cannot exit fullscreen"));
  }
  exitFullscreenBtnEl?.addEventListener("click", exitFullscreenNow);

  fullscreenBtnEl?.addEventListener("click", () => {
    if (document.fullscreenElement) {
      exitFullscreenNow();
    } else if (typeof document.documentElement.requestFullscreen === "function") {
      void document.documentElement.requestFullscreen().catch(() => showToast("Fullscreen denied or unavailable"));
    } else {
      showToast("Fullscreen denied or unavailable");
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

  // Mobile document providers can hide CUE/BIN files with unknown MIME types.
  // writeDiscEntries validates the selected names before mounting.
  if (coarsePointer) discInputEl.removeAttribute("accept");
  if (!("webkitdirectory" in discFolderInputEl) && !window.showDirectoryPicker) {
    overlayFolderBtnEl?.classList.add("hidden");
    discFolderBtnEl?.classList.add("hidden");
  }
  discInputEl.addEventListener("change", () => {
    resumeWebAudio();
    void writeDiscFiles(discInputEl.files);
  });
  overlayFilesBtnEl?.addEventListener("click", () => void pickDiscFiles());
  discFilesBtnEl?.addEventListener("click", () => void pickDiscFiles());
  discFolderBtnEl?.addEventListener("click", () => void pickDiscFolder());
  overlayFolderBtnEl?.addEventListener("click", () => void pickDiscFolder());
  resumeFolderBtnEl?.addEventListener("click", () => void resumeCachedOrSavedDisc());
  forgetFolderBtnEl?.addEventListener("click", () => void forgetAllCachedDiscs());
  forgetCacheBtnEl?.addEventListener("click", () => void forgetAllCachedDiscs());
  changeDiscBtnEl?.addEventListener("click", () => {
    if (engineStarted) {
      try { sessionStorage.setItem("bof3_skip_autolaunch", "1"); } catch {}
      location.reload();
    } else {
      void pickDiscFiles();
    }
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
