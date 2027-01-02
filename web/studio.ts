import {
  BlockCache,
  fromPort,
  fromWindow,
  httpURL,
  local,
  nativeDisc,
  remote,
  type Source,
  type StreamFS,
} from "./sources.js";
import { resolveDiscMount, sanitizeArchivePath, type Staged } from "./archive_extractor.js";
import { type Bytes, loadSourcesToml } from "./sources.js";

declare global {
  interface Window {
    Module: Runtime;
  }
}

export interface Runtime {
  canvas: HTMLCanvasElement;
  FS: StreamFS & {
    mount(type: unknown, options: object, path: string): void;
    syncfs(populate: boolean, done: (error: unknown) => void): void;
  };
  IDBFS: unknown;
  HEAPU8?: Uint8Array;
  HEAPF32?: Float32Array;
  UTF8ToString?(ptr: number): string;
  addRunDependency?(id: string): void;
  removeRunDependency?(id: string): void;
  SDL3?: { audioContext?: AudioContext };
  _engine_native_http?: () => number;
  _engine_web_audio_enable_worklet?: (sampleRate: number) => number;
  _engine_web_audio_worklet_active?: () => number;
  _engine_web_audio_sample_rate?: () => number;
  _engine_web_audio_scratch_ptr?: () => number;
  _engine_web_audio_ready_frames?: () => number;
  _engine_web_audio_pull_f32?: (maxFrames: number) => number;
  _engine_web_set_paused?: (paused: number) => void;
  _engine_web_is_paused?: () => number;
  _engine_web_reset?: () => void;
  _engine_web_set_turbo?: (factor: number) => void;
  _engine_web_set_muted?: (muted: number) => void;
  _engine_web_set_volume?: (volume: number) => void;
  _engine_web_quick_save?: (slot: number) => number;
  _engine_web_quick_load?: (slot: number) => number;
  _engine_web_set_preset?: (presetPtr: number) => void;
  _engine_web_set_aspect?: (aspectPtr: number) => void;
  _engine_web_set_virtual_pad?: (buttons: number) => void;
  _engine_web_capture_rgba?: () => number;
  _engine_web_capture_width?: () => number;
  _engine_web_capture_height?: () => number;
  _engine_web_get_telemetry?: () => number;
  _engine_web_dev_exec?: (cmdPtr: number) => number;
  ccall?(name: string, returnType: string | null, argTypes: string[], args: unknown[]): unknown;
  bof3Streaming?: () => Promise<number> | undefined;
  callMain(args: string[]): number | undefined;
  arguments: string[];
  noInitialRun: boolean;
  print(text: string): void;
  printErr(text: string): void;
  preRun: (() => void)[];
  onRuntimeInitialized(): void;
  onAbort?(reason: unknown): void;
}

export interface EngineTelemetry {
  fps: number;
  frameMs: number;
  gpuName: string;
  renderer: string;
  vsyncs: number;
  frames: number;
  paused: boolean;
  turbo: number;
  muted: boolean;
  volume: number;
  area?: number;
  mode?: number;
  scenario?: number;
  field?: boolean;
}

export function readEngineTelemetry(runtime: Runtime): EngineTelemetry | null {
  if (!runtime._engine_web_get_telemetry || !runtime.UTF8ToString) return null;
  try {
    const ptr = runtime._engine_web_get_telemetry();
    if (!ptr) return null;
    const raw = runtime.UTF8ToString(ptr);
    if (!raw) return null;
    return JSON.parse(raw) as EngineTelemetry;
  } catch {
    return null;
  }
}

export function captureRuntimePng(
  runtime: Runtime,
  canvas: HTMLCanvasElement,
): Promise<Blob | null> {
  if (
    runtime._engine_web_capture_rgba &&
    runtime._engine_web_capture_width &&
    runtime._engine_web_capture_height &&
    runtime.HEAPU8
  ) {
    try {
      const ptr = runtime._engine_web_capture_rgba();
      const width = runtime._engine_web_capture_width();
      const height = runtime._engine_web_capture_height();
      if (ptr && width > 0 && height > 0) {
        const bytes = new Uint8ClampedArray(width * height * 4);
        bytes.set(runtime.HEAPU8.subarray(ptr, ptr + width * height * 4));
        const off = document.createElement("canvas");
        off.width = width;
        off.height = height;
        const ctx = off.getContext("2d");
        if (ctx) {
          ctx.putImageData(new ImageData(bytes, width, height), 0, 0);
          return new Promise<Blob | null>((resolve) => off.toBlob(resolve, "image/png"));
        }
      }
    } catch {
      // Fall through to canvas.toBlob.
    }
  }
  return new Promise<Blob | null>((resolve) => canvas.toBlob(resolve, "image/png"));
}

// callMain returns during an Asyncify unwind. Only the completed boot can report success.
export async function launch(runtime: Runtime, args: string[]) {
  try {
    const initial = runtime.callMain(args);
    const status = await (runtime.bof3Streaming?.() ?? initial);
    if (status) throw new Error("Engine exited with status " + status);
  } catch (error) {
    if (
      error === "unwind" ||
      (error && typeof error === "object" && "status" in error && error.status === 0)
    ) return;
    throw error;
  }
}

interface Entry {
  name: string;
  size: number;
  file?: Blob;
  handle?: FileSystemFileHandle;
  url?: string;
  bytes?: Bytes | ArrayBuffer;
}
interface Inputs {
  disc: Entry & { kind?: string; files?: Entry[]; totalBytes?: number; manifestType?: string };
  mods?: Entry[];
  modIds?: string[];
  saves?: Entry[];
  assets?: Entry[];
  serverUrl?: string;
}
interface Spell {
  abilityId?: number;
  bmagicId?: number;
  auraIndex?: number;
}
interface Scene extends Spell {
  sliceId?: string;
  stateUrl?: string;
  state?: ArrayBuffer | Bytes;
  area?: string | number;
  encounter?: string | number;
  spell?: Spell | number;
  settings?: Record<string, unknown>;
  videoSettings?: Record<string, unknown>;
  preset?: string;
  aspect?: string;
}
interface Manifest {
  id: string;
  assets?: { pack: string; path: string }[];
  state?: { size: number } | null;
}
interface WindowTransport {
  parent: Window;
  origin: string;
  hostWindow?: Pick<Window, "addEventListener" | "removeEventListener">;
}

function safe(name: string) {
  const path = sanitizeArchivePath(name);
  if (
    /["\x00-\x1f:%]/.test(path) ||
    path.split("/").some((part) => ["__proto__", "constructor", "prototype"].includes(part))
  ) {
    throw new Error("Invalid input path");
  }
  return path;
}

export function validateInputs(inputs: Inputs) {
  const { disc, mods = [], assets = [], saves = [] } = inputs;
  if (!disc) throw new Error("Missing disc metadata");
  for (const entries of [disc.files ?? [], mods, assets, saves]) {
    if (!Array.isArray(entries)) throw new Error("Invalid input list");
    for (const entry of entries) safe(entry.name);
  }
  if (disc.name) safe(disc.name);
}

const PRESET_ALIASES: Record<string, string> = {
  balanced: "enhanced",
  classic: "vanilla",
  retro: "vanilla",
};

export function launchOptions(scene: Scene) {
  const args: string[] = [];
  if (scene.preset) {
    const normalized = PRESET_ALIASES[scene.preset] ?? scene.preset;
    if (["vanilla", "enhanced", "smooth", "steam-deck", "modern-hd"].includes(normalized)) {
      args.push("--preset", normalized);
    } else if (["crisp_hd", "hd2d", "hd2d_plus", "diorama", "custom"].includes(normalized)) {
      args.push("--set", "video.scene_preset=" + normalized);
    } else throw new Error("Invalid preset");
  }
  if (scene.aspect) {
    if (!["off", "auto", "16:9", "16:10", "21:9", "32:9", "4:3"].includes(scene.aspect)) {
      throw new Error("Invalid aspect ratio");
    }
    args.push("--widescreen", scene.aspect === "4:3" ? "off" : scene.aspect);
  }
  for (const [key, value] of Object.entries({ ...scene.videoSettings, ...scene.settings })) {
    if (key === "renderer" || value === undefined || value === null) continue;
    if (
      !/^(?:(?:video|display|audio)\.)?[a-z][a-z0-9_]*$/.test(key) ||
      !["number", "boolean", "string"].includes(typeof value) || !/^[\w.:-]{1,100}$/.test(String(value))
    ) {
      throw new Error("Invalid setting");
    }
    args.push("--set", (key.includes(".") ? key : "video." + key) + "=" + value);
  }
  return args;
}

export function preview(scene: Scene) {
  const spell = typeof scene.spell === "number" ? { abilityId: scene.spell } : scene.spell ?? scene;
  const choices = [
    ["preview_ability", spell.abilityId],
    ["preview_bmagic", spell.bmagicId],
    ["preview_aura", spell.auraIndex],
    ["preview_encounter", scene.encounter],
    ["preview_area", scene.area],
  ] as const;
  for (const [key, value] of choices) {
    if (value == null || value === "") continue;
    const raw = String(value);
    if (/[\r\n\x00-\x1f]/.test(raw)) {
      throw new Error("Scene requires a snapshot or numeric catalog ID");
    }
    const match = /^(?:(?:area|fight|battle|encounter)[_/])?(\d+)$/i.exec(raw);
    if (!match) {
      // Studio metadata often passes human-readable track slugs (e.g. "chrysm-lasers").
      if (/^[a-zA-Z0-9][a-zA-Z0-9._/-]*$/.test(raw)) continue;
      throw new Error("Scene requires a snapshot or numeric catalog ID");
    }
    if (
      Number(match[1]) > 0x7fffffff ||
      (Number(match[1]) === 0 && !["preview_area", "preview_aura"].includes(key))
    ) throw new Error("Scene requires a snapshot or numeric catalog ID");
    return key + " = " + Number(match[1]) + "\n";
  }
  return "";
}

async function get(url: string, signal: AbortSignal) {
  const response = await fetch(httpURL(url), { signal, credentials: "omit", redirect: "error" });
  if (!response.ok) throw new Error("Studio HTTP " + response.status);
  return response;
}

function resource(
  entry: Entry,
  kind: string,
  port: MessagePort | undefined,
  windowTransport: WindowTransport | undefined,
  signal: AbortSignal,
): Source | Promise<Source> {
  if (entry.handle) return entry.handle.getFile().then(local);
  if (entry.file instanceof Blob) return local(entry.file);
  if (entry.bytes instanceof Uint8Array || entry.bytes instanceof ArrayBuffer) {
    return local(new Blob([entry.bytes]));
  }
  if (entry.url) return remote(entry.url, signal, entry.size);
  if (port) return fromPort(port, kind, entry.name, entry.size, signal);
  if (windowTransport) {
    return fromWindow(
      windowTransport.parent,
      windowTransport.origin,
      kind,
      entry.name,
      entry.size,
      signal,
      windowTransport.hostWindow,
    );
  }
  throw new Error("Missing Studio byte reader");
}

function isStudioDiscUrl(url: string | undefined): boolean {
  if (!url) return false;
  try {
    const parsed = new URL(httpURL(url));
    return parsed.pathname === "/api/v1/disc/range" || parsed.pathname === "/api/v1/disc/bin";
  } catch {
    return false;
  }
}

export async function mountInputs(
  runtime: Runtime,
  inputs: Inputs,
  port: MessagePort | undefined,
  scene: Scene,
  cache: BlockCache,
  signal: AbortSignal,
  windowTransport?: WindowTransport,
) {
  validateInputs(inputs);
  const fs = runtime.FS;
  const args: string[] = [];
  const disc = inputs.disc;
  if (
    scene.state !== undefined &&
    !(scene.state instanceof ArrayBuffer || scene.state instanceof Uint8Array)
  ) {
    throw new Error("Invalid snapshot");
  }
  let state = scene.state ? new Uint8Array(scene.state) : null;
  let stateUrl = scene.stateUrl;
  const inferredServer = isStudioDiscUrl(disc.url)
    ? new URL(httpURL(disc.url!)).origin
    : stateUrl?.includes("/api/v1/slices/")
    ? new URL(httpURL(stateUrl)).origin
    : undefined;
  const server = inputs.serverUrl ?? inferredServer;
  const useServer = disc.kind === "none" || server !== undefined;
  const api = useServer ? new URL("/api/v1/", server ? httpURL(server) : location.origin).href : "";
  let manifest: Manifest | undefined;
  let info: { total_bytes: number; sector_size: number; etag: string; cue_text?: string } | undefined;
  if (useServer) {
    const health = await (await get(api + "health", signal)).json();
    if (!health.ok || ((disc.kind === "none" || isStudioDiscUrl(disc.url)) && health.disc === false)) {
      throw new Error("Studio disc unavailable");
    }
    if ((disc.kind === "none" || isStudioDiscUrl(disc.url)) && !runtime._engine_native_http) {
      const response = await fetch(api + "disc/info", {
        signal,
        credentials: "omit",
        redirect: "error",
      });
      if (response.ok) {
        info = await response.json();
        if (
          !info || !Number.isSafeInteger(info.total_bytes) || info.total_bytes <= 0 ||
          ![2048, 2336, 2352].includes(info.sector_size) || typeof info.etag !== "string"
        ) {
          throw new Error("Invalid Studio disc metadata");
        }
      } else if (response.status !== 404) throw new Error("Cannot read disc metadata");
    }
    if (scene.sliceId && !state) {
      // The server stores each slice in a single directory, even for nested track IDs.
      if (/(^|[/:])\.{1,2}([/:]|$)/.test(scene.sliceId)) throw new Error("Invalid slice ID");
      const id = scene.sliceId.replace(/[:/]/g, "-");
      if (!/^[\w.-]+$/.test(safe(id))) throw new Error("Invalid slice ID");
      const base = api + "slices/" + encodeURIComponent(id) + "/";
      const manifestResp = await fetch(httpURL(base + "manifest"), {
        signal,
        credentials: "omit",
        redirect: "error",
      });
      if (manifestResp.ok) {
        manifest = await manifestResp.json() as Manifest;
        if (manifest.id !== id) throw new Error("Unexpected slice manifest");
        stateUrl = manifest.state ? base + "state" : undefined;
      } else if (manifestResp.status === 404 || manifestResp.status === 400) {
        // Sliceless server or track without a saved state: fall back cleanly to normal/sim boot.
        stateUrl = undefined;
      } else {
        throw new Error("Studio HTTP " + manifestResp.status);
      }
    }
  }

  for (const path of ["/disc", "/saves", "/mods", "/assets"]) fs.mkdirTree(path);
  const staged: Staged[] = [];
  async function stage(entry: Entry, kind: string, source: Source) {
    const rel = safe(entry.name);
    const path = "/" + (kind === "disc" ? kind : kind + "s") + "/" + rel;
    fs.mkdirTree(path.slice(0, path.lastIndexOf("/")));
    if (kind === "save" || /\.cue$/i.test(rel)) {
      if (source.size > (kind === "save" ? 16 * 1024 * 1024 : 65536)) throw new Error("Input too large");
      fs.writeFile(path, await cache.open(source)(0, source.size));
    } else {
      if (!runtime.bof3Streaming) throw new Error("Engine lacks the asynchronous filesystem adapter");
      cache.mount(fs, path, source);
    }
    if (kind === "disc") staged.push({ rel, path, bytes: source.size });
  }

  if (disc.url || disc.kind === "none") {
    let url = disc.url || api + "disc/range";
    if (disc.manifestType === "sources.toml") {
      const result = await loadSourcesToml(httpURL(url), signal);
      const config = result.config?.disc;
      if (!config?.url || config.sha256) throw new Error("Expected an unhashed range source");
      url = httpURL(config.url, httpURL(url));
    }
    const native = runtime._engine_native_http && nativeDisc(url);
    if (native) {
      args.push("--disc-url", native);
      if (useServer && !manifest) args.push("--vfs-url", new URL(api).origin);
    } else {
      const size = info?.total_bytes || disc.totalBytes || disc.size;
      const track = info?.cue_text?.match(/^\s*FILE\s+"([^"]+)"/im)?.[1];
      const name = track ? safe(track) : info?.sector_size === 2048 ? "track.iso" : "track.bin";
      await stage({ name, size }, "disc", await remote(url, signal, size, info?.etag));
    }
  } else {
    for (const file of disc.files ?? [disc]) {
      await stage(file, "disc", await resource(file, "disc", port, windowTransport, signal));
    }
  }
  if (!args.includes("--disc-url")) {
    const mount = resolveDiscMount(fs, staged);
    args.push("--disc", mount.cuePath || mount.bfsPath || "/disc");
  }
  args.push("--save-dir", "/saves");
  for (
    const [kind, entries] of [["mod", inputs.mods], ["save", inputs.saves], [
      "asset",
      inputs.assets,
    ]] as const
  ) {
    for (const entry of entries ?? []) {
      await stage(entry, kind, await resource(entry, kind, port, windowTransport, signal));
    }
  }

  if (manifest?.assets?.length) {
    const listing = await (await get(api + "vfs/index", signal)).json() as {
      files: { path: string; size: number }[];
    };
    const sizes = new Map(listing.files.map((file) => [file.path, file.size]));
    for (const asset of manifest.assets) {
      const pack = safe(asset.pack);
      if (pack.includes("/")) throw new Error("Invalid asset pack");
      const path = safe(asset.path);
      const name = pack + "/" + path;
      const size = sizes.get(name);
      if (!size) throw new Error("Slice asset missing from VFS index");
      const url = api + "mods/" + name.split("/").map(encodeURIComponent).join("/");
      await stage({ name, size }, "mod", await remote(url, signal, size));
    }
  }
  if (inputs.mods?.length || manifest?.assets?.length) args.push("--mods-dir", "/mods");
  for (const id of inputs.modIds ?? []) {
    if (typeof id !== "string" || !/^[a-zA-Z0-9][a-zA-Z0-9._-]*$/.test(id)) {
      throw new Error("Invalid mod ID");
    }
    args.push("--mod", id);
  }
  if (inputs.assets?.length) args.push("--asset-pack", "/assets");
  if (!state && stateUrl) {
    const stateResp = await fetch(httpURL(stateUrl), {
      signal,
      credentials: "omit",
      redirect: "error",
    });
    if (stateResp.ok) {
      state = new Uint8Array(await stateResp.arrayBuffer());
    } else if (stateResp.status !== 404 && stateResp.status !== 400) {
      throw new Error("Studio HTTP " + stateResp.status);
    }
  }
  if (state) {
    if (!state.length || manifest?.state && state.length !== manifest.state.size) {
      throw new Error("Invalid snapshot size");
    }
    fs.writeFile("/slice.state", state);
    args.push("--load-snapshot", "/slice.state");
  } else {
    const setup = preview(scene);
    if (setup) {
      fs.writeFile("/scene.toml", new TextEncoder().encode(setup));
      args.push("--sim-setup", "/scene.toml");
    }
  }
  return args.concat(launchOptions(scene));
}

type Send = (type: string, fields?: object) => void;

function session(scriptURL: string, send: Send, windowTransport: WindowTransport) {
  const frame = document.createElement("iframe");
  frame.title = "Game";
  document.body.append(frame);
  const win = frame.contentWindow!;
  const doc = win.document;
  const canvas = doc.createElement("canvas");
  // SDL3 Emscripten queries "#canvas" by default; omitting id breaks WebGL and SoftwareVideo.
  canvas.id = "canvas";
  canvas.width = 640;
  canvas.height = 480;
  canvas.style.cssText = "width:100%;height:100%;object-fit:contain;display:block";
  doc.body.style.cssText = "margin:0;height:100vh;overflow:hidden;background:#000";
  canvas.tabIndex = 0;
  canvas.oncontextmenu = (event) => event.preventDefault();
  doc.body.append(canvas);
  const cache = new BlockCache();
  const controller = new AbortController();
  const signal = controller.signal;
  const script = doc.createElement("script");
  const runtime = win.Module = {
    canvas,
    noInitialRun: true,
    print: () => {},
    printErr: (text: string) => {
      if (/\b(?:ERROR|FATAL)\b/i.test(text)) console.error(text);
    },
  } as unknown as Runtime;
  const ready = new Promise<void>((resolve, reject) => {
    runtime.onRuntimeInitialized = resolve;
    runtime.onAbort = (reason) => reject(new Error("Engine initialization aborted: " + String(reason)));
    script.onerror = () => reject(new Error("Cannot load engine"));
    signal.addEventListener("abort", () => reject(signal.reason), { once: true });
  });
  const timer = setInterval(() => {
    const stream = cache.telemetry();
    const eng = readEngineTelemetry(runtime);
    send("bof3:telemetry", {
      ...stream,
      streamedBytes: stream.bytesStreamed,
      totalDiscBytes: stream.totalBytes,
      cacheHitPct: Math.round(stream.cacheHitRate * 100),
      ...(eng
        ? { fps: eng.fps, frameMs: eng.frameMs, gpuName: eng.gpuName, renderer: eng.renderer }
        : {}),
    });
  }, 500);
  script.src = scriptURL;
  doc.body.append(script);
  let reference: HTMLCanvasElement | undefined;

  return {
    signal,
    async start(inputs: Inputs, port: MessagePort | undefined, scene: Scene) {
      await ready;
      const args = await mountInputs(runtime, inputs, port, scene, cache, signal, windowTransport);
      signal.throwIfAborted();
      await launch(runtime, args);
      signal.throwIfAborted();
      canvas.focus();
      send("bof3:state-loaded", { sliceId: scene.sliceId });
    },
    compare(enabled: boolean, split: number) {
      if (!enabled) {
        reference?.remove();
        reference = undefined;
        return;
      }
      if (!reference) {
        reference = canvas.cloneNode() as HTMLCanvasElement;
        reference.removeAttribute("id");
        reference.style.cssText += ";position:fixed;inset:0;pointer-events:none";
        reference.getContext("2d")!.drawImage(canvas, 0, 0);
        doc.body.append(reference);
      }
      reference.style.clipPath = `inset(0 ${100 - split * 100}% 0 0)`;
    },
    capture(requestId: unknown) {
      void captureRuntimePng(runtime, canvas).then((blob) => {
        if (!signal.aborted) send("bof3:frame", { requestId, blob });
      });
    },
    devExec(requestId: unknown, command: string) {
      let result: unknown = { ok: false, lines: [{ severity: "error", text: "dev_exec unavailable" }] };
      if (runtime.ccall) {
        try {
          const raw = String(runtime.ccall("engine_web_dev_exec", "string", ["string"], [command]) || "");
          if (raw) result = JSON.parse(raw);
        } catch (err) {
          result = { ok: false, lines: [{ severity: "error", text: String(err) }] };
        }
      }
      if (!signal.aborted) send("bof3:dev-result", { requestId, result });
    },
    async stop() {
      controller.abort();
      clearInterval(timer);
      cache.close();
      const audio = runtime.SDL3?.audioContext;
      const closing = audio && audio.state !== "closed" ? audio.close() : undefined;
      frame.remove();
      try {
        await closing;
      } catch {
        // The frame may have closed its own audio device during shutdown.
      }
    },
  };
}

export function bridge(
  parent: Window,
  origin: string,
  create: (send: Send) => ReturnType<typeof session>,
) {
  const send: Send = (type, fields) => parent.postMessage({ type, ...fields }, origin);
  let inputs: Inputs | undefined;
  let port: MessagePort | undefined;
  let current: ReturnType<typeof session> | undefined;
  let staged: Scene = {};
  let generation = 0;
  let closing = Promise.resolve();

  function stop(detach: boolean) {
    ++generation;
    if (current) {
      closing = current.stop();
      current = undefined;
    }
    if (detach) {
      staged = {};
      port?.close();
      port = undefined;
      inputs = undefined;
    }
    return closing;
  }

  async function receive(event: MessageEvent) {
    const data = event.data;
    if (event.source !== parent || event.origin !== origin || !data || typeof data.type !== "string") {
      return;
    }
    let ticket = generation;
    try {
      if (data.type === "bof3:mount-inputs") {
        const next = data.payload ?? data;
        validateInputs(next);
        stop(true);
        inputs = next;
        port = event.ports?.[0];
        staged = {};
        send("bof3:mounted");
        return;
      }
      if (!inputs) return;
      const payload = data.payload ?? data;
      switch (data.type) {
        case "bof3:unload-state": {
          // Keep mounted inputs alive on "stop" / "switch" so Studio can reload scenes cleanly.
          const closingPromise = stop(data.reason === "detach");
          ticket = generation;
          staged = {};
          await closingPromise;
          send("bof3:state-unloaded", { reason: data.reason });
          return;
        }
        case "bof3:stage-scene":
          staged = { ...payload };
          return;
        case "bof3:apply-settings":
          staged = {
            ...staged,
            preset: payload.preset ?? staged.preset,
            aspect: payload.aspect ?? staged.aspect,
            settings: { ...staged.settings, ...(payload.video ?? payload.settings) },
          };
          if (!current) return;
          break;
        case "bof3:set-compare":
          current?.compare(
            Boolean(payload.enabled),
            Number.isFinite(payload.split) ? Math.min(1, Math.max(0, payload.split)) : 0.5,
          );
          return;
        case "bof3:capture-frame":
          current?.capture(data.requestId);
          return;
        case "bof3:dev-exec":
          current?.devExec?.(data.requestId, String(payload.command ?? ""));
          return;
        case "bof3:load-state":
        case "bof3:play-slice":
          if (payload.sliceId && staged.sliceId && payload.sliceId !== staged.sliceId) staged = {};
          if (
            data.type === "bof3:load-state" && !payload.state && !payload.stateUrl && !payload.sliceId
          ) {
            throw new Error("Expected a snapshot or slice ID");
          }
          if (payload.stateUrl) delete staged.state;
          if (payload.state) delete staged.stateUrl;
          staged = { ...staged, ...payload };
          break;
        default:
          return;
      }
      // Coalesce synchronous bursts (e.g. play-slice followed immediately by load-state)
      // so only one WASM iframe session boots for the merged scene.
      const pendingTicket = ++generation;
      await Promise.resolve();
      if (pendingTicket !== generation) return;
      const closingPromise = stop(false);
      ticket = generation;
      await closingPromise;
      if (ticket !== generation) return;
      current = create(send);
      await current.start(inputs, port, staged);
    } catch (error) {
      if (ticket !== generation) return;
      if (data.type === "bof3:mount-inputs") {
        event.ports?.[0]?.close();
        await stop(true);
      } else await stop(false);
      if (ticket + 1 !== generation) return;
      send("bof3:error", { message: String(error) });
    }
  }

  return { receive, dispose: () => stop(true) };
}

function resolveStudioOrigin(): string | null {
  const meta = document.querySelector<HTMLMetaElement>('meta[name="studio-origin"]')?.content.trim();
  const query = new URLSearchParams(location.search).get("studio_origin")?.trim();
  let candidate = meta || "";
  if (!candidate && query) {
    try {
      const parsed = new URL(query);
      if (/^https?:$/.test(parsed.protocol) && parsed.origin === query) {
        const refOrigin = document.referrer ? new URL(document.referrer).origin : "";
        if (!refOrigin || refOrigin === parsed.origin) {
          candidate = parsed.origin;
        }
      }
    } catch {
      return null;
    }
  }
  if (!candidate) candidate = location.origin;
  try {
    const parsed = new URL(candidate);
    return /^https?:$/.test(parsed.protocol) && parsed.origin === candidate ? candidate : null;
  } catch {
    return null;
  }
}

export function installStudio(scriptURL: string) {
  const origin = resolveStudioOrigin();
  if (parent === window || !origin) return;
  document.body.replaceChildren();
  document.body.className = "studio";
  const windowTransport: WindowTransport = { parent, origin, hostWindow: window };
  const studio = bridge(parent, origin, (send) => session(scriptURL, send, windowTransport));
  window.addEventListener("message", studio.receive);
  window.addEventListener("pagehide", () => {
    window.removeEventListener("message", studio.receive);
    void studio.dispose();
  }, { once: true });
  parent.postMessage({
    type: "bof3:ready",
    version: "1",
    capabilities: [
      "read-range",
      "play-slice",
      "load-state",
      "unload-state",
      "capture-frame",
      "set-compare",
      "dev-exec",
    ],
  }, origin);
}
