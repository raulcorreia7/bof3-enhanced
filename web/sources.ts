import { httpURL, local, remote } from "./streaming_disc.js";
export {
  BlockCache,
  fromPort,
  fromWindow,
  httpURL,
  local,
  remote,
  type Source,
  type StreamFS,
} from "./streaming_disc.js";

export function nativeDisc(url: string) {
  const target = new URL(httpURL(url));
  if (target.search || target.hash) return;
  if (target.pathname === "/api/v1/disc/range" || target.pathname === "/api/v1/disc/bin") {
    return target.origin;
  }
  if (/\.(bin|iso)$/i.test(target.pathname)) return target.href;
}

export async function streamTrack(
  url: string,
  name: string,
  sha256: string | undefined,
  signal: AbortSignal,
  cacheMode?: string,
) {
  if (!/\.(iso|bin|img|raw)$/i.test(name)) return null;
  if (sha256) throw new Error("A whole-track digest requires a verified local image");
  if (cacheMode === "opfs") {
    const file = await opfsSnapshot(await opfsFileKey(url));
    if (file) return local(file);
  }
  return remote(url, signal);
}

export type Bytes = Uint8Array<ArrayBuffer>;
export type Progress = (received: number, total: number, cached?: boolean) => void;
export type Config = NonNullable<ReturnType<typeof validateSourcesConfig>["config"]>;
type Table = Record<string, unknown>;
interface Source {
  id: string;
  url: string;
  sha256?: string;
  enabled?: boolean;
}
interface Input {
  schema?: number;
  disc?: Partial<
    Record<
      "url" | "manifest" | "format" | "entry_cue" | "extractor_wasm_url" | "sha256" | "cache",
      string
    >
  >;
  saves?: Partial<Record<"mount" | "backend" | "default_card" | "format", string>>;
  mods?: Source[];
  catalogs?: Source[];
  runtime?: {
    renderer?: string;
    locale?: string;
    threads?: boolean;
    dev_mode?: boolean;
    vanilla?: boolean;
  };
}

const SCHEMA_VERSION = 1;
const ALLOWED_TOP_KEYS = new Set(["schema", "disc", "mods", "catalogs", "saves", "runtime"]);
const ALLOWED_DISC_KEYS = new Set([
  "url",
  "manifest",
  "format",
  "entry_cue",
  "extractor_wasm_url",
  "sha256",
  "cache",
]);
const ALLOWED_MOD_KEYS = new Set(["id", "url", "sha256", "enabled"]);
const ALLOWED_CATALOG_KEYS = new Set(["id", "url", "sha256"]);
const ALLOWED_SAVE_KEYS = new Set(["backend", "mount", "format", "default_card"]);
const ALLOWED_RUNTIME_KEYS = new Set([
  "renderer",
  "threads",
  "dev_mode",
  "vanilla",
  "locale",
]);
const ALLOWED_DISC_FORMATS = new Set(["auto", "7z", "zip", "cue", "iso", "bfs", "manifest"]);
const ALLOWED_CACHE_MODES = new Set(["indexeddb", "opfs", "cache-api", "none"]);
const ALLOWED_SAVE_BACKENDS = new Set(["idbfs", "memory"]);
const ALLOWED_SAVE_FORMATS = new Set(["auto", "classic", "modern"]);
const ALLOWED_RENDERERS = new Set(["auto", "webgl2", "webgpu", "software"]);
const SHA256_RE = /^[0-9a-f]{64}$/;
const IDB_NAME = "bof3-web-source-cache";
const IDB_STORE = "assets";
const CACHE_API_NAME = "bof3-web-source-cache-v1";

function stripComment(line: string) {
  let inQuotes = false;
  let escaped = false;
  for (let i = 0; i < line.length; i += 1) {
    const ch = line[i];
    if (escaped) {
      escaped = false;
      continue;
    }
    if (ch === "\\" && inQuotes) {
      escaped = true;
      continue;
    }
    if (ch === '"') {
      inQuotes = !inQuotes;
      continue;
    }
    if (ch === "#" && !inQuotes) {
      return line.slice(0, i);
    }
  }
  return line;
}

function parseValue(raw: string, lineNo: number): unknown {
  const value = raw.trim();
  if (value === "") {
    throw new Error("Line " + lineNo + ": empty value");
  }
  if (value === "true") {
    return true;
  }
  if (value === "false") {
    return false;
  }
  if (value.startsWith('"')) {
    try {
      return JSON.parse(value);
    } catch (err) {
      throw new Error("Line " + lineNo + ": invalid string literal");
    }
  }
  if (/^[+-]?\d+$/.test(value)) {
    return Number.parseInt(value, 10);
  }
  if (value.startsWith("[") && value.endsWith("]")) {
    const inner = value.slice(1, -1).trim();
    if (inner === "") {
      return [];
    }
    const items = [];
    let current = "";
    let inQuotes = false;
    let escaped = false;
    for (let i = 0; i < inner.length; i += 1) {
      const ch = inner[i];
      if (escaped) {
        current += ch;
        escaped = false;
        continue;
      }
      if (ch === "\\" && inQuotes) {
        current += ch;
        escaped = true;
        continue;
      }
      if (ch === '"') {
        inQuotes = !inQuotes;
        current += ch;
        continue;
      }
      if (ch === "," && !inQuotes) {
        items.push(parseValue(current, lineNo));
        current = "";
        continue;
      }
      current += ch;
    }
    if (current.trim() !== "") {
      items.push(parseValue(current, lineNo));
    }
    return items;
  }
  throw new Error("Line " + lineNo + ": unsupported TOML value: " + value);
}

function parseSourcesTOML(text: string) {
  if (typeof text !== "string") {
    throw new Error("sources.toml content must be a string");
  }
  const result: Table = {};
  let current = result;
  const lines = text.split(/\r?\n/);
  for (let i = 0; i < lines.length; i += 1) {
    const cleaned = stripComment(lines[i]).trim();
    if (cleaned === "") {
      continue;
    }
    if (cleaned.startsWith("[[") && cleaned.endsWith("]]")) {
      const name = cleaned.slice(2, -2).trim();
      if (!/^[A-Za-z0-9_-]+$/.test(name)) {
        throw new Error("Line " + (i + 1) + ": invalid array table name: " + name);
      }
      if (!Array.isArray(result[name])) {
        result[name] = [];
      }
      const entry = {};
      (result[name] as Table[]).push(entry);
      current = entry;
      continue;
    }
    if (cleaned.startsWith("[") && cleaned.endsWith("]")) {
      const name = cleaned.slice(1, -1).trim();
      if (!/^[A-Za-z0-9_-]+$/.test(name)) {
        throw new Error("Line " + (i + 1) + ": invalid table name: " + name);
      }
      if (!result[name] || typeof result[name] !== "object" || Array.isArray(result[name])) {
        result[name] = {};
      }
      current = result[name] as Table;
      continue;
    }
    const eq = cleaned.indexOf("=");
    if (eq <= 0) {
      throw new Error("Line " + (i + 1) + ": expected key = value");
    }
    const key = cleaned.slice(0, eq).trim();
    if (!/^[A-Za-z0-9_-]+$/.test(key)) {
      throw new Error("Line " + (i + 1) + ": invalid key: " + key);
    }
    current[key] = parseValue(cleaned.slice(eq + 1), i + 1);
  }
  return result as Input;
}

function isAllowedURL(value: unknown) {
  if (typeof value !== "string" || value === "") {
    return false;
  }
  if (value.startsWith("./") || value.startsWith("/")) {
    return !value.startsWith("//");
  }
  try {
    const parsed = new URL(value);
    return parsed.protocol === "https:" || parsed.protocol === "http:";
  } catch (err) {
    return false;
  }
}

function checkKeys(obj: object, allowed: Set<string>, label: string, errors: string[]) {
  for (const key of Object.keys(obj)) {
    if (!allowed.has(key)) {
      errors.push(label + ": unknown key '" + key + "'");
    }
  }
}

function validateOptionalSHA256(value: unknown, label: string, errors: string[]) {
  if (value === undefined || value === "") {
    return;
  }
  if (typeof value !== "string" || !SHA256_RE.test(value.toLowerCase())) {
    errors.push(label + ": sha256 must be a 64-character hex string");
  }
}

function validateOptionalURL(value: unknown, label: string, required: boolean, errors: string[]) {
  if (value === undefined || value === "") {
    if (required) {
      errors.push(label + ": url is required");
    }
    return;
  }
  if (!isAllowedURL(value)) {
    errors.push(label + ": unsupported URL scheme (use https:, http:, ./, or /)");
  }
}

function validateSourcesConfig(config: Input) {
  const errors: string[] = [];
  if (!config || typeof config !== "object" || Array.isArray(config)) {
    return { ok: false, errors: ["config must be a TOML table"], config: null };
  }
  if (config.schema !== SCHEMA_VERSION) {
    errors.push("schema must be integer 1");
  }
  checkKeys(config, ALLOWED_TOP_KEYS, "root", errors);

  const disc = config.disc || {};
  if (typeof disc !== "object" || Array.isArray(disc)) {
    errors.push("disc must be a table");
  } else {
    checkKeys(disc, ALLOWED_DISC_KEYS, "disc", errors);
    validateOptionalURL(disc.url, "disc.url", false, errors);
    validateOptionalURL(disc.manifest, "disc.manifest", false, errors);
    validateOptionalURL(disc.extractor_wasm_url, "disc.extractor_wasm_url", false, errors);
    validateOptionalSHA256(disc.sha256, "disc.sha256", errors);
    const format = disc.format === undefined ? "auto" : disc.format;
    if (!ALLOWED_DISC_FORMATS.has(format)) {
      errors.push("disc.format must be one of: auto, 7z, zip, cue, iso, bfs, manifest");
    }
    if (disc.entry_cue !== undefined && disc.entry_cue !== "") {
      if (
        typeof disc.entry_cue !== "string" ||
        disc.entry_cue.startsWith("/") ||
        disc.entry_cue.startsWith("\\") ||
        disc.entry_cue.includes("..")
      ) {
        errors.push("disc.entry_cue must be a safe relative path");
      }
    }
    const cache = disc.cache === undefined ? "indexeddb" : disc.cache;
    if (!ALLOWED_CACHE_MODES.has(cache)) {
      errors.push("disc.cache must be one of: indexeddb, opfs, cache-api, none");
    }
  }

  const mods = config.mods === undefined ? [] : config.mods;
  if (!Array.isArray(mods)) {
    errors.push("mods must be an array of tables");
  } else {
    mods.forEach((mod, idx) => {
      const label = "mods[" + idx + "]";
      if (!mod || typeof mod !== "object" || Array.isArray(mod)) {
        errors.push(label + " must be a table");
        return;
      }
      checkKeys(mod, ALLOWED_MOD_KEYS, label, errors);
      if (typeof mod.id !== "string" || mod.id.trim() === "") {
        errors.push(label + ".id must be a non-empty string");
      }
      validateOptionalURL(mod.url, label + ".url", true, errors);
      validateOptionalSHA256(mod.sha256, label + ".sha256", errors);
      if (mod.enabled !== undefined && typeof mod.enabled !== "boolean") {
        errors.push(label + ".enabled must be a boolean");
      }
    });
  }

  const catalogs = config.catalogs === undefined ? [] : config.catalogs;
  if (!Array.isArray(catalogs)) {
    errors.push("catalogs must be an array of tables");
  } else {
    catalogs.forEach((cat, idx) => {
      const label = "catalogs[" + idx + "]";
      if (!cat || typeof cat !== "object" || Array.isArray(cat)) {
        errors.push(label + " must be a table");
        return;
      }
      checkKeys(cat, ALLOWED_CATALOG_KEYS, label, errors);
      if (typeof cat.id !== "string" || cat.id.trim() === "") {
        errors.push(label + ".id must be a non-empty string");
      }
      validateOptionalURL(cat.url, label + ".url", true, errors);
      validateOptionalSHA256(cat.sha256, label + ".sha256", errors);
    });
  }

  const saves = config.saves || {};
  if (typeof saves !== "object" || Array.isArray(saves)) {
    errors.push("saves must be a table");
  } else {
    checkKeys(saves, ALLOWED_SAVE_KEYS, "saves", errors);
    const backend = saves.backend === undefined ? "idbfs" : saves.backend;
    if (!ALLOWED_SAVE_BACKENDS.has(backend)) {
      errors.push("saves.backend must be one of: idbfs, memory");
    }
    const format = saves.format === undefined ? "auto" : saves.format;
    if (!ALLOWED_SAVE_FORMATS.has(format)) {
      errors.push("saves.format must be one of: auto, classic, modern");
    }
    if (saves.mount !== undefined && (typeof saves.mount !== "string" || !saves.mount.startsWith("/"))) {
      errors.push("saves.mount must be an absolute path");
    }
    if (
      saves.default_card !== undefined &&
      (typeof saves.default_card !== "string" || saves.default_card === "")
    ) {
      errors.push("saves.default_card must be a non-empty string");
    }
  }

  const runtime = config.runtime || {};
  if (typeof runtime !== "object" || Array.isArray(runtime)) {
    errors.push("runtime must be a table");
  } else {
    checkKeys(runtime, ALLOWED_RUNTIME_KEYS, "runtime", errors);
    const renderer = runtime.renderer === undefined ? "auto" : runtime.renderer;
    if (!ALLOWED_RENDERERS.has(renderer)) {
      errors.push("runtime.renderer must be one of: auto, webgl2, webgpu, software");
    }
    for (const boolKey of ["threads", "dev_mode", "vanilla"] as const) {
      if (runtime[boolKey] !== undefined && typeof runtime[boolKey] !== "boolean") {
        errors.push("runtime." + boolKey + " must be a boolean");
      }
    }
    if (runtime.locale !== undefined && typeof runtime.locale !== "string") {
      errors.push("runtime.locale must be a string");
    }
  }

  if (errors.length > 0) {
    return { ok: false, errors, config: null };
  }
  return {
    ok: true,
    errors: [],
    config: {
      schema: SCHEMA_VERSION,
      disc: {
        url: disc.url || "",
        manifest: disc.manifest || "",
        format: disc.format || "auto",
        entry_cue: disc.entry_cue || "",
        extractor_wasm_url: disc.extractor_wasm_url || "",
        sha256: (disc.sha256 || "").toLowerCase(),
        cache: disc.cache || "indexeddb",
      },
      mods: mods.map((m) => ({
        id: m.id,
        url: m.url,
        sha256: (m.sha256 || "").toLowerCase(),
        enabled: m.enabled !== undefined ? m.enabled : true,
      })),
      catalogs: catalogs.map((c) => ({
        id: c.id,
        url: c.url,
        sha256: (c.sha256 || "").toLowerCase(),
      })),
      saves: {
        backend: saves.backend || "idbfs",
        mount: saves.mount || "/saves",
        format: saves.format || "auto",
        default_card: saves.default_card || "card1.mcr",
      },
      runtime: {
        renderer: runtime.renderer || "auto",
        threads: runtime.threads !== undefined ? runtime.threads : true,
        dev_mode: Boolean(runtime.dev_mode),
        vanilla: Boolean(runtime.vanilla),
        locale: runtime.locale || "en",
      },
    },
  };
}

function bytesToHex(buffer: ArrayBuffer) {
  const view = new Uint8Array(buffer);
  let hex = "";
  for (let i = 0; i < view.length; i += 1) {
    hex += view[i].toString(16).padStart(2, "0");
  }
  return hex;
}

async function verifySHA256(bytes: Bytes, expectedHex: string) {
  if (!expectedHex) {
    return true;
  }
  if (typeof expectedHex !== "string" || !SHA256_RE.test(expectedHex.toLowerCase())) {
    throw new Error("Expected SHA-256 digest must be 64 hex characters");
  }
  if (!globalThis.crypto || !globalThis.crypto.subtle) {
    throw new Error("Web Crypto subtle.digest is unavailable for SHA-256 verification");
  }
  const input = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
  const digest = await globalThis.crypto.subtle.digest("SHA-256", input);
  const actual = bytesToHex(digest);
  if (actual !== expectedHex.toLowerCase()) {
    throw new Error("SHA-256 mismatch: expected " + expectedHex + ", got " + actual);
  }
  return true;
}

function openSourceDB() {
  return new Promise<IDBDatabase | null>((resolve, reject) => {
    if (typeof indexedDB === "undefined") {
      resolve(null);
      return;
    }
    const req = indexedDB.open(IDB_NAME, 1);
    req.onupgradeneeded = function () {
      if (!req.result.objectStoreNames.contains(IDB_STORE)) {
        req.result.createObjectStore(IDB_STORE);
      }
    };
    req.onsuccess = function () {
      resolve(req.result);
    };
    req.onerror = function () {
      reject(req.error);
    };
  });
}

async function opfsFileKey(url: string) {
  const encoded = new TextEncoder().encode(url);
  if (globalThis.crypto && globalThis.crypto.subtle) {
    const digest = await globalThis.crypto.subtle.digest("SHA-256", encoded);
    return "src-" + bytesToHex(digest);
  }
  return "src-" + encodeURIComponent(url).slice(0, 120);
}

async function opfsSnapshot(key: string) {
  if (
    !globalThis.navigator || !globalThis.navigator.storage || !globalThis.navigator.storage.getDirectory
  ) {
    return null;
  }
  try {
    const rootDir = await globalThis.navigator.storage.getDirectory();
    const cacheDir = await rootDir.getDirectoryHandle("bof3-cache", { create: false });
    const handle = await cacheDir.getFileHandle(key, { create: false });
    return await handle.getFile();
  } catch (err) {
    return null;
  }
}

async function writeOPFS(key: string, bytes: Bytes) {
  if (
    !globalThis.navigator || !globalThis.navigator.storage || !globalThis.navigator.storage.getDirectory
  ) {
    return;
  }
  try {
    const rootDir = await globalThis.navigator.storage.getDirectory();
    const cacheDir = await rootDir.getDirectoryHandle("bof3-cache", { create: true });
    const handle = await cacheDir.getFileHandle(key, { create: true });
    const writable = await handle.createWritable();
    await writable.write(bytes);
    await writable.close();
  } catch (err) {
    // Ignore quota or unavailable OPFS errors.
  }
}

async function readCached(url: string, cacheMode: string) {
  if (cacheMode === "none") {
    return null;
  }
  if (cacheMode === "opfs") {
    const file = await opfsSnapshot(await opfsFileKey(url));
    return file ? new Uint8Array(await file.arrayBuffer()) : null;
  }
  if (cacheMode === "cache-api" && typeof caches !== "undefined") {
    const cache = await caches.open(CACHE_API_NAME);
    const hit = await cache.match(url);
    return hit ? new Uint8Array(await hit.arrayBuffer()) : null;
  }
  if (cacheMode === "indexeddb") {
    const db = await openSourceDB();
    if (!db) {
      return null;
    }
    return new Promise<Bytes | null>((resolve) => {
      const tx = db.transaction(IDB_STORE, "readonly");
      const req = tx.objectStore(IDB_STORE).get(url);
      req.onsuccess = function () {
        resolve(req.result ? new Uint8Array(req.result) : null);
      };
      req.onerror = function () {
        resolve(null);
      };
    });
  }
  return null;
}

async function writeCached(url: string, bytes: Bytes, cacheMode: string) {
  if (cacheMode === "none") {
    return;
  }
  if (cacheMode === "opfs") {
    await writeOPFS(await opfsFileKey(url), bytes);
    return;
  }
  if (cacheMode === "cache-api" && typeof caches !== "undefined") {
    const cache = await caches.open(CACHE_API_NAME);
    await cache.put(url, new Response(bytes));
    return;
  }
  if (cacheMode === "indexeddb") {
    const db = await openSourceDB();
    if (!db) {
      return;
    }
    await new Promise<void>((resolve) => {
      const tx = db.transaction(IDB_STORE, "readwrite");
      tx.objectStore(IDB_STORE).put(bytes, url);
      tx.oncomplete = () => resolve();
      tx.onerror = () => resolve();
    });
  }
}

async function fetchWithProgress(
  url: string,
  options: { cacheMode?: string; onProgress?: Progress; sha256?: string } = {},
) {
  const opts = options;
  const cacheMode = opts.cacheMode || "none";
  const onProgress = typeof opts.onProgress === "function" ? opts.onProgress : null;
  const sha256 = opts.sha256 || "";

  const cached = await readCached(url, cacheMode);
  if (cached) {
    await verifySHA256(cached, sha256);
    if (onProgress) {
      onProgress(cached.byteLength, cached.byteLength, true);
    }
    return cached;
  }

  const response = await fetch(url);
  if (!response.ok) {
    throw new Error("HTTP " + response.status + " fetching " + url);
  }
  const total = Number.parseInt(response.headers.get("content-length") || "0", 10) || 0;
  let bytes;
  if (response.body && typeof response.body.getReader === "function") {
    const reader = response.body.getReader();
    const chunks = [];
    let received = 0;
    for (;;) {
      const step = await reader.read();
      if (step.done) {
        break;
      }
      chunks.push(step.value);
      received += step.value.byteLength;
      if (onProgress) {
        onProgress(received, total, false);
      }
    }
    bytes = new Uint8Array(received);
    let offset = 0;
    for (const chunk of chunks) {
      bytes.set(chunk, offset);
      offset += chunk.byteLength;
    }
  } else {
    bytes = new Uint8Array(await response.arrayBuffer());
    if (onProgress) {
      onProgress(bytes.byteLength, bytes.byteLength, false);
    }
  }

  await verifySHA256(bytes, sha256);
  await writeCached(url, bytes, cacheMode);
  return bytes;
}

async function loadSourcesToml(url: string, signal?: AbortSignal) {
  const target = url || "./sources.toml";
  const response = await fetch(target, { signal });
  if (response.status === 404) {
    return { found: false, config: null, errors: [] };
  }
  if (!response.ok) {
    return {
      found: false,
      config: null,
      errors: ["HTTP " + response.status + " fetching " + target],
    };
  }
  const text = await response.text();
  if (text.split(/\r?\n/).every((line) => stripComment(line).trim() === "")) {
    return { found: false, config: null, errors: [] };
  }
  const parsed = parseSourcesTOML(text);
  const validated = validateSourcesConfig(parsed);
  return {
    found: true,
    config: validated.config,
    errors: validated.errors,
  };
}

function buildRuntimeArgs(runtime: Config["runtime"]) {
  const args: string[] = [];
  if (!runtime) {
    return args;
  }
  if (runtime.vanilla) {
    args.push("--vanilla");
  }
  if (runtime.dev_mode) {
    args.push("--dev-mode");
  }
  if (runtime.renderer && runtime.renderer !== "auto") {
    const mapped = runtime.renderer === "webgl2"
      ? "opengles"
      : runtime.renderer === "webgpu"
      ? "auto"
      : runtime.renderer;
    if (mapped !== "auto") {
      args.push("--renderer", mapped);
    }
  }
  if (runtime.locale && runtime.locale !== "en") {
    args.push("--locale", runtime.locale);
  }
  return args;
}

function buildBrowserLaunchArgs(opts: {
  discFlag: "--disc" | "--disc-url";
  discPath: string;
  saveDir: string;
  preset?: string;
  aspect?: string;
  extraArgs?: readonly string[];
}): string[] {
  const extra = opts.extraArgs ?? [];
  const args: string[] = [opts.discFlag, opts.discPath, "--save-dir", opts.saveDir];
  if (!extra.includes("--windowed") && !extra.includes("--fullscreen")) {
    args.push("--windowed");
  }
  if (opts.preset && !extra.includes("--preset") && !extra.includes("--vanilla")) {
    args.push("--preset", opts.preset);
  }
  if (opts.aspect && opts.aspect !== "4:3" && !extra.includes("--widescreen")) {
    args.push("--widescreen", opts.aspect);
  }
  args.push(...extra);
  return args;
}

export {
  buildBrowserLaunchArgs,
  buildRuntimeArgs,
  fetchWithProgress,
  loadSourcesToml,
  parseSourcesTOML,
  SCHEMA_VERSION,
  validateSourcesConfig,
  verifySHA256,
};
