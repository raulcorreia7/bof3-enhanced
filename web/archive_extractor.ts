import type { Bytes, Progress } from "./sources.js";

export interface VFS {
  mkdirTree(path: string): void;
  mkdir(path: string): void;
  readFile(path: string): Bytes;
  writeFile(path: string, data: Uint8Array): void;
  readdir(path: string): string[];
  stat(path: string): { mode: number; isDir?: boolean };
  isDir(mode: number): boolean;
  analyzePath(path: string): { exists: boolean };
}
type Binary = Bytes | ArrayBuffer | ArrayBufferView<ArrayBuffer>;
interface Entry {
  path: string;
  data: Bytes;
}
export interface Staged {
  rel: string;
  path: string;
  bytes: number;
}
interface CacheStore {
  get(key: string): Promise<Binary | null>;
  put(key: string, bytes: Bytes): Promise<void>;
}
interface Adapter {
  extract?(data: Bytes, options: { onProgress?: Progress }): Promise<Map<string, Binary> | Entry[]>;
  createModule?(): Promise<{ FS: VFS; callMain(args: string[]): number }>;
}
declare global {
  var SevenZip: Adapter["createModule"];
}
interface ExtractOptions {
  adapter?: Adapter;
  extractorWasmUrl?: string;
  load7zWasm?(url: string): Promise<Adapter>;
  onProgress?: Progress;
}
interface MountOptions {
  mountRoot?: string;
  entryCue?: string;
}
interface DiscOptions extends ExtractOptions, MountOptions {
  bytes: Binary;
  fs: VFS;
  name: string;
  format?: string;
  cacheMode?: string;
  sha256?: string;
  cacheStore?: CacheStore;
}
export type Mount = ReturnType<typeof resolveDiscMount> & {
  format: string;
  fromExtractedCache?: boolean;
};

const SEVEN_ZIP_MAGIC = new Uint8Array([0x37, 0x7a, 0xbc, 0xaf, 0x27, 0x1c]);
const ZIP_LOCAL_SIG = 0x04034b50;
const ZIP_CENTRAL_SIG = 0x02014b50;
const ZIP_EOCD_SIG = 0x06054b50;
const ALLOWED_FORMATS = new Set(["auto", "7z", "zip", "cue", "iso", "bfs", "manifest"]);
const TRACK_EXTS = new Set([".bin", ".img", ".iso", ".bfs", ".raw"]);
const SHA256_RE = /^[0-9a-f]{64}$/;
const IDB_NAME = "bof3-web-extracted-cache";
const IDB_STORE = "bundles";
const CACHE_API_NAME = "bof3-web-extracted-cache-v1";
const OPFS_DIR_NAME = "bof3-extracted";

function toUint8(data: Binary) {
  if (data instanceof Uint8Array) {
    return data;
  }
  if (ArrayBuffer.isView(data)) {
    return new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
  }
  return new Uint8Array(data);
}

function bytesToHex(buffer: ArrayBuffer) {
  const view = toUint8(buffer);
  let out = "";
  for (let i = 0; i < view.length; i += 1) {
    out += view[i].toString(16).padStart(2, "0");
  }
  return out;
}

async function computeSHA256(bytes: Binary) {
  if (!globalThis.crypto || !globalThis.crypto.subtle) {
    throw new Error("Web Crypto subtle.digest is unavailable for SHA-256");
  }
  const digest = await globalThis.crypto.subtle.digest("SHA-256", toUint8(bytes));
  return bytesToHex(digest);
}

async function verifySHA256(bytes: Binary, expectedHex: string = "") {
  const actual = await computeSHA256(bytes);
  if (!expectedHex) {
    return actual;
  }
  const normalized = String(expectedHex).toLowerCase();
  if (!SHA256_RE.test(normalized)) {
    throw new Error("Expected SHA-256 digest must be 64 hex characters");
  }
  if (actual !== normalized) {
    throw new Error("SHA-256 mismatch: expected " + normalized + ", got " + actual);
  }
  return actual;
}

function hasMagic(bytes: Bytes, magic: Bytes) {
  if (!bytes || bytes.byteLength < magic.byteLength) {
    return false;
  }
  for (let i = 0; i < magic.byteLength; i += 1) {
    if (bytes[i] !== magic[i]) {
      return false;
    }
  }
  return true;
}

function extOf(path: string) {
  const lower = String(path || "").toLowerCase();
  const dot = lower.lastIndexOf(".");
  return dot >= 0 ? lower.slice(dot) : "";
}

function sanitizeArchivePath(rawPath: string) {
  if (typeof rawPath !== "string" || rawPath.length === 0) {
    throw new Error("Archive entry path must be a non-empty string");
  }
  if (rawPath.includes("\0")) {
    throw new Error("Archive entry path contains NUL byte");
  }
  if (rawPath.startsWith("/") || rawPath.startsWith("\\") || /^[A-Za-z]:/.test(rawPath)) {
    throw new Error("Archive entry path must be relative: " + rawPath);
  }
  const normalized = rawPath.replace(/\\/g, "/");
  const parts = normalized.split("/");
  const safeParts = [];
  for (const part of parts) {
    if (part === "" || part === ".") {
      throw new Error("Archive entry path contains invalid segment: " + rawPath);
    }
    if (part === "..") {
      throw new Error("Archive entry path escapes mount root: " + rawPath);
    }
    safeParts.push(part);
  }
  return safeParts.join("/");
}

function detectArchiveFormat(name: string, bytes: Binary, explicitFormat: string = "auto") {
  const explicit = explicitFormat ? String(explicitFormat).toLowerCase() : "auto";
  if (!ALLOWED_FORMATS.has(explicit)) {
    throw new Error("Unsupported disc format: " + explicit);
  }
  if (explicit !== "auto") {
    return explicit;
  }
  const view = bytes ? toUint8(bytes) : null;
  if (view && hasMagic(view, SEVEN_ZIP_MAGIC)) {
    return "7z";
  }
  if (
    view &&
    view.byteLength >= 4 &&
    view[0] === 0x50 &&
    view[1] === 0x4b &&
    (view[2] === 0x03 || view[2] === 0x05) &&
    (view[3] === 0x04 || view[3] === 0x06)
  ) {
    return "zip";
  }
  const ext = extOf(name);
  if (ext === ".7z") {
    return "7z";
  }
  if (ext === ".zip") {
    return "zip";
  }
  if (ext === ".cue") {
    return "cue";
  }
  if (ext === ".bfs") {
    return "bfs";
  }
  if (ext === ".json") {
    return "manifest";
  }
  return "iso";
}

async function inflateRaw(compressed: Bytes) {
  if (typeof DecompressionStream !== "function") {
    throw new Error("DecompressionStream('deflate-raw') is unavailable in this runtime");
  }
  const stream = new DecompressionStream("deflate-raw");
  const writer = stream.writable.getWriter();
  await writer.write(compressed);
  await writer.close();
  const response = new Response(stream.readable);
  return new Uint8Array(await response.arrayBuffer());
}

function findZipEOCD(view: DataView, length: number) {
  const minOffset = Math.max(0, length - 65557);
  for (let offset = length - 22; offset >= minOffset; offset -= 1) {
    if (view.getUint32(offset, true) === ZIP_EOCD_SIG) {
      return offset;
    }
  }
  return -1;
}

async function extractZipEntries(rawBytes: Binary) {
  const bytes = toUint8(rawBytes);
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const eocd = findZipEOCD(view, bytes.byteLength);
  if (eocd < 0) {
    throw new Error("Invalid ZIP archive: end of central directory not found");
  }
  const entryCount = view.getUint16(eocd + 10, true);
  let cdOffset = view.getUint32(eocd + 16, true);
  const decoder = new TextDecoder();
  const entries = [];

  for (let i = 0; i < entryCount; i += 1) {
    if (cdOffset + 46 > bytes.byteLength || view.getUint32(cdOffset, true) !== ZIP_CENTRAL_SIG) {
      throw new Error("Invalid ZIP archive: corrupt central directory entry");
    }
    const method = view.getUint16(cdOffset + 10, true);
    const compressedSize = view.getUint32(cdOffset + 20, true);
    const nameLen = view.getUint16(cdOffset + 28, true);
    const extraLen = view.getUint16(cdOffset + 30, true);
    const commentLen = view.getUint16(cdOffset + 32, true);
    const localOffset = view.getUint32(cdOffset + 42, true);
    const rawName = decoder.decode(bytes.subarray(cdOffset + 46, cdOffset + 46 + nameLen));
    cdOffset += 46 + nameLen + extraLen + commentLen;

    if (rawName.endsWith("/")) {
      continue;
    }
    const safePath = sanitizeArchivePath(rawName);
    if (
      localOffset + 30 > bytes.byteLength ||
      view.getUint32(localOffset, true) !== ZIP_LOCAL_SIG
    ) {
      throw new Error("Invalid ZIP archive: corrupt local file header for " + safePath);
    }
    const localNameLen = view.getUint16(localOffset + 26, true);
    const localExtraLen = view.getUint16(localOffset + 28, true);
    const dataStart = localOffset + 30 + localNameLen + localExtraLen;
    const dataEnd = dataStart + compressedSize;
    if (dataEnd > bytes.byteLength) {
      throw new Error("Invalid ZIP archive: truncated payload for " + safePath);
    }
    const payload = bytes.subarray(dataStart, dataEnd);
    let data;
    if (method === 0) {
      data = new Uint8Array(payload);
    } else if (method === 8) {
      data = await inflateRaw(payload);
    } else {
      throw new Error("Unsupported ZIP compression method " + method + " for " + safePath);
    }
    entries.push({ path: safePath, data });
  }
  return entries;
}

function readVFSRecursive(fs: VFS, dir: string, baseDir: string): Entry[] {
  const out = [];
  for (const name of fs.readdir(dir)) {
    if (name === "." || name === "..") {
      continue;
    }
    const full = dir === "/" ? "/" + name : dir + "/" + name;
    const stat = fs.stat(full);
    const isDir = fs.isDir ? fs.isDir(stat.mode) : Boolean(stat.isDir);
    if (isDir) {
      out.push(...readVFSRecursive(fs, full, baseDir));
    } else {
      const rel = full.slice(baseDir.length).replace(/^\/+/, "");
      out.push({ path: sanitizeArchivePath(rel), data: toUint8(fs.readFile(full)) });
    }
  }
  return out;
}

async function extract7zEntries(rawBytes: Binary, options: ExtractOptions = {}) {
  const opts = options;
  const bytes = toUint8(rawBytes);
  if (!hasMagic(bytes, SEVEN_ZIP_MAGIC)) {
    throw new Error("Invalid 7z archive: missing 7z signature header");
  }

  let adapter = opts.adapter || null;
  if (!adapter && opts.load7zWasm && opts.extractorWasmUrl) {
    adapter = await opts.load7zWasm(opts.extractorWasmUrl);
  }
  if (!adapter && typeof globalThis.SevenZip === "function") {
    adapter = { createModule: globalThis.SevenZip };
  }
  if (!adapter) {
    throw new Error(
      "No 7z extractor available. Configure extractor_wasm_url or supply a 7z-wasm adapter.",
    );
  }

  let rawEntries;
  if (typeof adapter.extract === "function") {
    rawEntries = await adapter.extract(bytes, { onProgress: opts.onProgress });
  } else if (typeof adapter.createModule === "function") {
    const mod = await adapter.createModule();
    const inPath = "/in.7z";
    const outDir = "/out";
    if (!mod.FS.analyzePath(outDir).exists) {
      mod.FS.mkdir(outDir);
    }
    mod.FS.writeFile(inPath, bytes);
    const rc = mod.callMain(["x", inPath, "-o" + outDir, "-y"]);
    if (typeof rc === "number" && rc !== 0) {
      throw new Error("7z-wasm extraction failed with exit code " + rc);
    }
    rawEntries = readVFSRecursive(mod.FS, outDir, outDir);
  } else {
    throw new Error("Invalid 7z adapter: expected extract() or createModule()");
  }

  const entries = [];
  const iterable = rawEntries instanceof Map
    ? Array.from(rawEntries.entries()).map(([path, data]) => ({ path, data }))
    : Array.from(rawEntries || []);
  for (const item of iterable) {
    entries.push({
      path: sanitizeArchivePath(item.path),
      data: toUint8(item.data),
    });
  }
  return entries;
}

function serializeEntriesBundle(entries: Entry[]) {
  const encoder = new TextEncoder();
  let totalData = 0;
  const meta = [];
  for (const entry of entries) {
    meta.push({ path: entry.path, offset: totalData, length: entry.data.byteLength });
    totalData += entry.data.byteLength;
  }
  const header = encoder.encode(JSON.stringify(meta));
  const out = new Uint8Array(4 + header.byteLength + totalData);
  new DataView(out.buffer).setUint32(0, header.byteLength, true);
  out.set(header, 4);
  let cursor = 4 + header.byteLength;
  for (const entry of entries) {
    out.set(entry.data, cursor);
    cursor += entry.data.byteLength;
  }
  return out;
}

function deserializeEntriesBundle(bundleBytes: Binary) {
  const bytes = toUint8(bundleBytes);
  if (bytes.byteLength < 4) {
    throw new Error("Corrupt extracted cache bundle");
  }
  const headerLen = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength).getUint32(
    0,
    true,
  );
  if (4 + headerLen > bytes.byteLength) {
    throw new Error("Truncated extracted cache bundle header");
  }
  const meta: { path: string; offset: number; length: number }[] = JSON.parse(
    new TextDecoder().decode(bytes.subarray(4, 4 + headerLen)),
  );
  const dataBase = 4 + headerLen;
  return meta.map((item) => {
    const start = dataBase + item.offset;
    const end = start + item.length;
    if (end > bytes.byteLength) {
      throw new Error("Truncated extracted cache entry: " + item.path);
    }
    return {
      path: sanitizeArchivePath(item.path),
      data: new Uint8Array(bytes.subarray(start, end)),
    };
  });
}

function openIDB() {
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

async function readExtractedCache(key: string, cacheMode: string, cacheStore?: CacheStore) {
  if (cacheStore && typeof cacheStore.get === "function") {
    const raw = await cacheStore.get(key);
    return raw ? deserializeEntriesBundle(raw) : null;
  }
  if (cacheMode === "none") {
    return null;
  }
  if (
    cacheMode === "opfs" &&
    globalThis.navigator &&
    globalThis.navigator.storage &&
    "getDirectory" in globalThis.navigator.storage
  ) {
    try {
      const rootDir = await globalThis.navigator.storage.getDirectory();
      const dir = await rootDir.getDirectoryHandle(OPFS_DIR_NAME, { create: false });
      const fh = await dir.getFileHandle(key, { create: false });
      return deserializeEntriesBundle(await (await fh.getFile()).arrayBuffer());
    } catch (err) {
      return null;
    }
  }
  if (cacheMode === "cache-api" && typeof caches !== "undefined") {
    const cache = await caches.open(CACHE_API_NAME);
    const hit = await cache.match("https://cache.invalid/" + key);
    return hit ? deserializeEntriesBundle(await hit.arrayBuffer()) : null;
  }
  if (cacheMode === "indexeddb") {
    const db = await openIDB();
    if (!db) {
      return null;
    }
    return new Promise<Entry[] | null>((resolve) => {
      const tx = db.transaction(IDB_STORE, "readonly");
      const req = tx.objectStore(IDB_STORE).get(key);
      req.onsuccess = function () {
        resolve(req.result ? deserializeEntriesBundle(req.result) : null);
      };
      req.onerror = function () {
        resolve(null);
      };
    });
  }
  return null;
}

async function writeExtractedCache(
  key: string,
  entries: Entry[],
  cacheMode: string,
  cacheStore?: CacheStore,
) {
  const bundle = serializeEntriesBundle(entries);
  if (cacheStore && typeof cacheStore.put === "function") {
    await cacheStore.put(key, bundle);
    return;
  }
  if (cacheMode === "none") {
    return;
  }
  if (
    cacheMode === "opfs" &&
    globalThis.navigator &&
    globalThis.navigator.storage &&
    "getDirectory" in globalThis.navigator.storage
  ) {
    try {
      const rootDir = await globalThis.navigator.storage.getDirectory();
      const dir = await rootDir.getDirectoryHandle(OPFS_DIR_NAME, { create: true });
      const fh = await dir.getFileHandle(key, { create: true });
      const writable = await fh.createWritable();
      await writable.write(bundle);
      await writable.close();
    } catch (err) {
      // Ignore OPFS write failures.
    }
    return;
  }
  if (cacheMode === "cache-api" && typeof caches !== "undefined") {
    const cache = await caches.open(CACHE_API_NAME);
    await cache.put("https://cache.invalid/" + key, new Response(bundle));
    return;
  }
  if (cacheMode === "indexeddb") {
    const db = await openIDB();
    if (!db) {
      return;
    }
    await new Promise<void>((resolve) => {
      const tx = db.transaction(IDB_STORE, "readwrite");
      tx.objectStore(IDB_STORE).put(bundle, key);
      tx.oncomplete = () => resolve();
      tx.onerror = () => resolve();
    });
  }
}

function ensureVFSDir(fs: VFS, dirPath: string) {
  if (typeof fs.mkdirTree === "function") {
    fs.mkdirTree(dirPath);
    return;
  }
  const parts = dirPath.split("/").filter(Boolean);
  let current = "";
  for (const part of parts) {
    current += "/" + part;
    const exists = fs.analyzePath ? fs.analyzePath(current).exists : false;
    if (!exists) {
      fs.mkdir(current);
    }
  }
}

function dirname(path: string) {
  const idx = path.lastIndexOf("/");
  return idx > 0 ? path.slice(0, idx) : "";
}

function stageEntriesToVFS(fs: VFS, entries: Entry[], mountRoot: string) {
  const rootDir = (mountRoot || "/disc").replace(/\/+$/, "") || "/disc";
  ensureVFSDir(fs, rootDir);
  const stagedFiles = [];
  let totalBytes = 0;

  for (const entry of entries) {
    const safeRel = sanitizeArchivePath(entry.path);
    const target = rootDir + "/" + safeRel;
    const parent = dirname(target);
    if (parent) {
      ensureVFSDir(fs, parent);
    }
    const data = toUint8(entry.data);
    fs.writeFile(target, data);
    stagedFiles.push({ rel: safeRel, path: target, bytes: data.byteLength });
    totalBytes += data.byteLength;
  }
  return { stagedFiles, totalBytes };
}

function parseCueFileLines(text: string) {
  const refs = [];
  const lines = String(text).split(/\r?\n/);
  for (let i = 0; i < lines.length; i += 1) {
    const match = lines[i].match(/^(\s*FILE\s+)(?:"([^"]+)"|(\S+))(\s+.+)$/i);
    if (!match && /^\s*FILE\s+/i.test(lines[i])) throw new Error("Invalid CUE track reference");
    if (match) {
      refs.push({
        lineIndex: i,
        prefix: match[1],
        refName: match[2] || match[3],
        suffix: match[4],
      });
    }
  }
  return { lines, refs };
}

function findCaseInsensitiveMatch(
  targetRel: string,
  byLowerRel: Map<string, Staged>,
  byLowerBase: Map<string, Staged>,
) {
  const clean = targetRel.replace(/\\/g, "/").replace(/^\.\//, "");
  const exact = byLowerRel.get(clean.toLowerCase());
  if (exact) {
    return exact;
  }
  const base = clean.slice(clean.lastIndexOf("/") + 1).toLowerCase();
  return byLowerBase.get(base) || null;
}

const EXTRACTED_ASSET_EXTS = new Set([".emi", ".bin", ".seq", ".vab", ".tim", ".str"]);
const PSX_BOOT_EXE_RE = /^sl[upe][sm]_\d{3}\.\d{2}$/i;

function detectExtractedDiscRoot(relPaths: string[]): string | null {
  const cleaned: string[] = [];
  for (const raw of relPaths) {
    if (!raw) continue;
    try {
      const safe = sanitizeArchivePath(raw);
      cleaned.push(safe);
    } catch {
      // Ignore unsafe/invalid entries when sniffing extracted trees.
    }
  }
  if (cleaned.length === 0) return null;
  for (const rel of cleaned) {
    const ext = extOf(rel);
    if (ext === ".cue" || ext === ".iso" || ext === ".bfs" || ext === ".7z" || ext === ".zip") {
      return null;
    }
  }
  for (const rel of cleaned) {
    const base = rel.slice(rel.lastIndexOf("/") + 1);
    const lower = base.toLowerCase();
    if (lower === "system.cnf" || PSX_BOOT_EXE_RE.test(base)) {
      return dirname(rel);
    }
  }
  for (const rel of cleaned) {
    const parts = rel.split("/");
    if (parts.length < 2) continue;
    const ext = extOf(rel);
    if (!EXTRACTED_ASSET_EXTS.has(ext)) continue;
    for (let i = 0; i < parts.length - 1; i += 1) {
      if (parts[i].toLowerCase() === "bin") {
        return parts.slice(0, i).join("/");
      }
    }
  }
  return null;
}

function resolveDiscMount(fs: VFS, stagedFiles: Staged[], options: MountOptions = {}) {
  const opts = options;
  const rootDir = (opts.mountRoot || "/disc").replace(/\/+$/, "") || "/disc";
  const sorted = [...stagedFiles].sort((a, b) => {
    const depthA = a.rel.split("/").length;
    const depthB = b.rel.split("/").length;
    if (depthA !== depthB) {
      return depthA - depthB;
    }
    return a.rel.localeCompare(b.rel);
  });

  const byLowerRel = new Map<string, Staged>();
  const byLowerBase = new Map<string, Staged>();
  let totalBytes = 0;
  for (const file of sorted) {
    byLowerRel.set(file.rel.toLowerCase(), file);
    const base = file.rel.slice(file.rel.lastIndexOf("/") + 1).toLowerCase();
    if (!byLowerBase.has(base)) {
      byLowerBase.set(base, file);
    }
    totalBytes += file.bytes;
  }

  const bfsCandidate = sorted.find((f) => extOf(f.rel) === ".bfs") || null;
  const bfsPath = bfsCandidate ? bfsCandidate.path : null;

  let cueFile = null;
  if (opts.entryCue) {
    const safeCue = sanitizeArchivePath(opts.entryCue);
    cueFile = findCaseInsensitiveMatch(safeCue, byLowerRel, byLowerBase);
    if (!cueFile) {
      throw new Error("Configured entry_cue not found in archive: " + safeCue);
    }
  } else {
    cueFile = sorted.find((f) => extOf(f.rel) === ".cue") || null;
  }

  if (cueFile) {
    const cueText = new TextDecoder().decode(toUint8(fs.readFile(cueFile.path)));
    const { lines, refs } = parseCueFileLines(cueText);
    const cueDirRel = dirname(cueFile.rel);
    const tracks = [];
    let changed = false;

    for (const ref of refs) {
      sanitizeArchivePath(ref.refName.replace(/^\.\//, ""));
      const relCandidate = cueDirRel ? cueDirRel + "/" + ref.refName : ref.refName;
      const matched = findCaseInsensitiveMatch(relCandidate, byLowerRel, byLowerBase) ||
        findCaseInsensitiveMatch(ref.refName, byLowerRel, byLowerBase);
      if (!matched) {
        throw new Error("CUE track not found: " + ref.refName);
      }
      const expectedFile = cueDirRel && matched.rel.startsWith(cueDirRel + "/")
        ? matched.rel.slice(cueDirRel.length + 1)
        : matched.rel;
      if (expectedFile !== ref.refName) {
        lines[ref.lineIndex] = ref.prefix + '"' + expectedFile + '"' + ref.suffix;
        changed = true;
      }
      tracks.push({
        name: expectedFile,
        path: matched.path,
        type: ref.suffix.trim(),
        bytes: matched.bytes,
      });
    }
    if (changed) {
      fs.writeFile(cueFile.path, new TextEncoder().encode(lines.join("\n")));
    }
    return { cuePath: cueFile.path, bfsPath, dirPath: null as string | null, tracks, totalBytes };
  }

  const extractedPrefix = detectExtractedDiscRoot(sorted.map((f) => f.rel));
  if (extractedPrefix !== null) {
    const dirPath = extractedPrefix ? rootDir + "/" + extractedPrefix : rootDir;
    return {
      cuePath: null,
      bfsPath,
      dirPath,
      tracks: [{ name: extractedPrefix || ".", path: dirPath, type: "EXTRACTED", bytes: totalBytes }],
      totalBytes,
    };
  }

  const rawTrack = sorted.find((f) => {
    const ext = extOf(f.rel);
    return ext !== ".bfs" && TRACK_EXTS.has(ext);
  });
  if (rawTrack) {
    const synthPath = rootDir + "/auto.cue";
    const cueBody = 'FILE "' +
      rawTrack.rel +
      '" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n';
    fs.writeFile(synthPath, new TextEncoder().encode(cueBody));
    return {
      cuePath: synthPath,
      bfsPath,
      dirPath: null as string | null,
      tracks: [{ name: rawTrack.rel, path: rawTrack.path, type: "BINARY", bytes: rawTrack.bytes }],
      totalBytes,
    };
  }

  if (bfsPath && bfsCandidate) {
    return {
      cuePath: null,
      bfsPath,
      dirPath: null as string | null,
      tracks: [{ name: bfsCandidate.rel, path: bfsPath, type: "BFS", bytes: bfsCandidate.bytes }],
      totalBytes,
    };
  }

  throw new Error("No mountable .cue, .bin, .iso, .img, or .bfs file found in source");
}

async function extractAndMountDisc(options: DiscOptions) {
  const opts = options;
  const bytes = toUint8(opts.bytes);
  const name = opts.name || "disc.bin";
  const mountRoot = opts.mountRoot || "/disc";
  const cacheMode = opts.cacheMode || "indexeddb";
  const format = detectArchiveFormat(name, bytes, opts.format);
  const sha256 = await verifySHA256(bytes, opts.sha256);
  const cacheKey = "extracted-" + sha256;

  let entries = null;
  let fromExtractedCache = false;
  if (format === "7z" || format === "zip") {
    entries = await readExtractedCache(cacheKey, cacheMode, opts.cacheStore);
    if (entries) {
      fromExtractedCache = true;
    } else {
      entries = format === "7z"
        ? await extract7zEntries(bytes, {
          adapter: opts.adapter,
          extractorWasmUrl: opts.extractorWasmUrl,
          load7zWasm: opts.load7zWasm,
          onProgress: opts.onProgress,
        })
        : await extractZipEntries(bytes);
      await writeExtractedCache(cacheKey, entries, cacheMode, opts.cacheStore);
    }
  } else {
    entries = [{ path: sanitizeArchivePath(name), data: bytes }];
  }

  const { stagedFiles } = stageEntriesToVFS(opts.fs, entries, mountRoot);
  const resolved = resolveDiscMount(opts.fs, stagedFiles, {
    mountRoot,
    entryCue: opts.entryCue,
  });
  return {
    ...resolved,
    format,
    sha256,
    fromExtractedCache,
    stagedFiles,
  };
}

export {
  computeSHA256,
  detectArchiveFormat,
  detectExtractedDiscRoot,
  extract7zEntries,
  extractAndMountDisc,
  extractZipEntries,
  resolveDiscMount,
  sanitizeArchivePath,
  SEVEN_ZIP_MAGIC,
  stageEntriesToVFS,
  verifySHA256,
};
