// Canonical persistent disc & folder cache:
// - Tier 1: Origin Private File System (OPFS) under bof3-disc-cache/v1/ with manifest.json
//   for zero-picker, zero-permission reload resume across Chrome, Firefox, Safari, and mobile.
// - Tier 2: IndexedDB (bof3-web-handles) zero-copy fallback persisting both
//   FileSystemFileHandle[] and FileSystemDirectoryHandle.
const HANDLE_DB = "bof3-web-handles";
const HANDLE_STORE = "folders";
const LAST_FOLDER_KEY = "last-disc-folder";
const LAST_FILES_KEY = "last-disc-files";

const OPFS_ROOT_DIR = "bof3-disc-cache";
const OPFS_VERSION_DIR = "v1";
const OPFS_FILES_DIR = "files";
const OPFS_MANIFEST_NAME = "manifest.json";
const DEFAULT_CHUNK_BYTES = 4 * 1024 * 1024;
const QUOTA_HEADROOM_BYTES = 64 * 1024 * 1024;

export interface SavedFolder {
  name: string;
  handle: FileSystemDirectoryHandle;
  savedAt: number;
}

export interface SavedFiles {
  name: string;
  handles: FileSystemFileHandle[];
  savedAt: number;
}

export interface CachedDiscFile {
  path: string;
  size: number;
}

export interface CachedDiscManifest {
  version: 1;
  name: string;
  kind: "image" | "folder";
  entryPath: string;
  totalBytes: number;
  savedAt: number;
  files: CachedDiscFile[];
}

export interface CacheDiscInputEntry {
  relPath: string;
  file: Blob;
}

export interface OpfsQuotaStatus {
  supported: boolean;
  usage: number;
  quota: number;
  available: number;
  enough: boolean;
}

export interface SaveOpfsCacheOptions {
  rootDir?: FileSystemDirectoryHandle;
  chunkBytes?: number;
  signal?: AbortSignal;
  onProgress?: (writtenBytes: number, totalBytes: number) => void;
  syncWriteFallback?: (
    pathSegments: string[],
    blob: Blob,
    chunkBytes: number,
    onChunk: (deltaBytes: number) => void,
    signal?: AbortSignal,
  ) => Promise<void>;
}

interface PermissionHandle {
  queryPermission?(opts: { mode: "read" }): Promise<PermissionState>;
  requestPermission?(opts: { mode: "read" }): Promise<PermissionState>;
}

type MaybeWritableFileHandle = Omit<FileSystemFileHandle, "createWritable"> & {
  createWritable?(): Promise<FileSystemWritableFileStream>;
};

const OPFS_SYNC_WORKER_SOURCE = `
self.onmessage = async (ev) => {
  const { pathSegments, blob, chunkBytes } = ev.data;
  try {
    let dir = await navigator.storage.getDirectory();
    for (let i = 0; i < pathSegments.length - 1; i += 1) {
      dir = await dir.getDirectoryHandle(pathSegments[i], { create: true });
    }
    const fh = await dir.getFileHandle(pathSegments[pathSegments.length - 1], { create: true });
    const access = await fh.createSyncAccessHandle();
    try {
      access.truncate(0);
      for (let off = 0; off < blob.size; off += chunkBytes) {
        const chunk = new Uint8Array(await blob.slice(off, Math.min(blob.size, off + chunkBytes)).arrayBuffer());
        access.write(chunk, { at: off });
        self.postMessage({ type: "progress", delta: chunk.byteLength });
      }
      access.flush();
    } finally {
      access.close();
    }
    self.postMessage({ type: "done" });
  } catch (err) {
    self.postMessage({ type: "error", message: String(err && err.message ? err.message : err) });
  }
};
`;

async function writeOpfsViaSyncWorker(
  pathSegments: string[],
  blob: Blob,
  chunkBytes: number,
  onChunk: (deltaBytes: number) => void,
  signal?: AbortSignal,
): Promise<void> {
  if (typeof Worker !== "function" || typeof URL === "undefined" || typeof URL.createObjectURL !== "function") {
    throw new Error("OPFS writable stream and Dedicated Worker fallback are unavailable");
  }
  const workerUrl = URL.createObjectURL(
    new Blob([OPFS_SYNC_WORKER_SOURCE], { type: "application/javascript" }),
  );
  const worker = new Worker(workerUrl);
  return new Promise<void>((resolve, reject) => {
    const cleanup = () => {
      signal?.removeEventListener("abort", onAbort);
      worker.terminate();
      URL.revokeObjectURL(workerUrl);
    };
    const onAbort = () => {
      cleanup();
      reject(new Error("OPFS disc cache aborted"));
    };
    if (signal?.aborted) {
      onAbort();
      return;
    }
    signal?.addEventListener("abort", onAbort, { once: true });
    worker.onmessage = (ev: MessageEvent<{ type?: string; delta?: number; message?: string }>) => {
      if (ev.data?.type === "progress") {
        onChunk(ev.data.delta ?? 0);
      } else if (ev.data?.type === "done") {
        cleanup();
        resolve();
      } else if (ev.data?.type === "error") {
        cleanup();
        reject(new Error(ev.data.message || "OPFS worker write failed"));
      }
    };
    worker.onerror = (ev) => {
      cleanup();
      reject(new Error(ev.message || "OPFS worker error"));
    };
    worker.postMessage({ pathSegments, blob, chunkBytes });
  });
}

async function writeOpfsBlob(
  handle: MaybeWritableFileHandle,
  pathSegments: string[],
  blob: Blob,
  chunkBytes: number,
  onChunk: (deltaBytes: number) => void,
  options: SaveOpfsCacheOptions,
): Promise<void> {
  if (typeof handle.createWritable === "function") {
    const writable = await handle.createWritable();
    try {
      const size = blob.size;
      for (let offset = 0; offset < size; offset += chunkBytes) {
        if (options.signal?.aborted) {
          throw new Error("OPFS disc cache aborted");
        }
        const slice = blob.slice(offset, Math.min(size, offset + chunkBytes));
        const buf = await slice.arrayBuffer();
        await writable.write(buf);
        onChunk(buf.byteLength);
      }
      await writable.close();
    } catch (err) {
      try {
        await writable.abort();
      } catch {
        // Ignore abort errors after write failure.
      }
      throw err;
    }
    return;
  }
  const fallback = options.syncWriteFallback ?? writeOpfsViaSyncWorker;
  await fallback(pathSegments, blob, chunkBytes, onChunk, options.signal);
}

const CRC32_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let i = 0; i < 256; i += 1) {
    let c = i;
    for (let k = 0; k < 8; k += 1) {
      c = (c & 1) !== 0 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    }
    table[i] = c >>> 0;
  }
  return table;
})();

function crc32Bytes(data: Uint8Array): number {
  let crc = 0xffffffff;
  for (let i = 0; i < data.length; i += 1) {
    crc = CRC32_TABLE[(crc ^ data[i]) & 0xff] ^ (crc >>> 8);
  }
  return (crc ^ 0xffffffff) >>> 0;
}

/** Build an uncompressed Store-mode ZIP archive for multi-file browser save exports. */
export function buildStoreZip(
  entries: readonly { name: string; data: Uint8Array }[],
): Uint8Array<ArrayBuffer> {
  const encoder = new TextEncoder();
  const encoded = entries.map((entry) => ({
    nameBytes: encoder.encode(entry.name),
    data: entry.data,
    crc: crc32Bytes(entry.data),
    offset: 0,
  }));
  let localSize = 0;
  let centralSize = 0;
  for (const item of encoded) {
    item.offset = localSize;
    localSize += 30 + item.nameBytes.length + item.data.length;
    centralSize += 46 + item.nameBytes.length;
  }
  const out = new Uint8Array(new ArrayBuffer(localSize + centralSize + 22));
  const view = new DataView(out.buffer);
  let pos = 0;
  for (const item of encoded) {
    view.setUint32(pos, 0x04034b50, true);
    view.setUint16(pos + 4, 20, true);
    view.setUint16(pos + 8, 0, true);
    view.setUint32(pos + 14, item.crc, true);
    view.setUint32(pos + 18, item.data.length, true);
    view.setUint32(pos + 22, item.data.length, true);
    view.setUint16(pos + 26, item.nameBytes.length, true);
    out.set(item.nameBytes, pos + 30);
    pos += 30 + item.nameBytes.length;
    out.set(item.data, pos);
    pos += item.data.length;
  }
  const centralOffset = pos;
  for (const item of encoded) {
    view.setUint32(pos, 0x02014b50, true);
    view.setUint16(pos + 4, 20, true);
    view.setUint16(pos + 6, 20, true);
    view.setUint16(pos + 10, 0, true);
    view.setUint32(pos + 16, item.crc, true);
    view.setUint32(pos + 20, item.data.length, true);
    view.setUint32(pos + 24, item.data.length, true);
    view.setUint16(pos + 28, item.nameBytes.length, true);
    view.setUint32(pos + 42, item.offset, true);
    out.set(item.nameBytes, pos + 46);
    pos += 46 + item.nameBytes.length;
  }
  view.setUint32(pos, 0x06054b50, true);
  view.setUint16(pos + 8, encoded.length, true);
  view.setUint16(pos + 10, encoded.length, true);
  view.setUint32(pos + 12, centralSize, true);
  view.setUint32(pos + 16, centralOffset, true);
  return out;
}

export function formatByteSize(bytes: number): string {
  if (!Number.isFinite(bytes) || bytes <= 0) return "0 B";
  const units = ["B", "KiB", "MiB", "GiB"];
  let value = bytes;
  let unit = 0;
  while (value >= 1024 && unit < units.length - 1) {
    value /= 1024;
    unit += 1;
  }
  return `${value >= 100 || unit === 0 ? Math.round(value) : value.toFixed(1)} ${units[unit]}`;
}

function sanitizeCacheRelPath(raw: string): string {
  const normalized = String(raw || "")
    .replace(/\\/g, "/")
    .replace(/^\/+/, "")
    .replace(/\/+/g, "/");
  const parts = normalized.split("/").filter((part) => part !== "" && part !== ".");
  if (parts.length === 0 || parts.some((part) => part === ".." || part.includes("\0"))) {
    throw new Error("Invalid cached disc relative path: " + raw);
  }
  return parts.join("/");
}

async function resolveOpfsRoot(rootDir?: FileSystemDirectoryHandle): Promise<FileSystemDirectoryHandle | null> {
  if (rootDir) return rootDir;
  if (typeof navigator === "undefined" || !navigator.storage?.getDirectory) {
    return null;
  }
  try {
    return await navigator.storage.getDirectory();
  } catch {
    return null;
  }
}

export async function checkOpfsQuota(neededBytes = 0): Promise<OpfsQuotaStatus> {
  const supported = typeof navigator !== "undefined" && typeof navigator.storage?.getDirectory === "function";
  if (!supported) {
    return { supported: false, usage: 0, quota: 0, available: 0, enough: false };
  }
  try {
    const est = typeof navigator.storage.estimate === "function"
      ? await navigator.storage.estimate()
      : {};
    const usage = Number(est.usage ?? 0);
    const quota = Number(est.quota ?? 0);
    const available = quota > usage ? quota - usage : 0;
    const enough = quota === 0 ? true : available >= neededBytes + QUOTA_HEADROOM_BYTES;
    return { supported: true, usage, quota, available, enough };
  } catch {
    return { supported: true, usage: 0, quota: 0, available: 0, enough: true };
  }
}

async function getOrCreateSubdir(
  base: FileSystemDirectoryHandle,
  dirParts: string[],
  cache: Map<string, FileSystemDirectoryHandle>,
): Promise<FileSystemDirectoryHandle> {
  let current = base;
  let key = "";
  for (const part of dirParts) {
    key = key ? `${key}/${part}` : part;
    const hit = cache.get(key);
    if (hit) {
      current = hit;
    } else {
      current = await current.getDirectoryHandle(part, { create: true });
      cache.set(key, current);
    }
  }
  return current;
}

async function getExistingSubdir(
  base: FileSystemDirectoryHandle,
  dirParts: string[],
  cache: Map<string, FileSystemDirectoryHandle>,
): Promise<FileSystemDirectoryHandle> {
  let current = base;
  let key = "";
  for (const part of dirParts) {
    key = key ? `${key}/${part}` : part;
    const hit = cache.get(key);
    if (hit) {
      current = hit;
    } else {
      current = await current.getDirectoryHandle(part, { create: false });
      cache.set(key, current);
    }
  }
  return current;
}

export async function saveDiscToOpfsCache(
  entries: CacheDiscInputEntry[],
  meta: { name: string; kind: "image" | "folder"; entryPath: string },
  options: SaveOpfsCacheOptions = {},
): Promise<CachedDiscManifest | null> {
  const root = await resolveOpfsRoot(options.rootDir);
  if (!root || entries.length === 0) return null;

  if (typeof navigator !== "undefined" && typeof navigator.storage?.persist === "function") {
    try {
      await navigator.storage.persist();
    } catch {
      // Best-effort persistent storage request.
    }
  }

  const chunkBytes = Math.max(1024, options.chunkBytes ?? DEFAULT_CHUNK_BYTES);
  const cacheRoot = await root.getDirectoryHandle(OPFS_ROOT_DIR, { create: true });
  try {
    await cacheRoot.removeEntry(OPFS_VERSION_DIR, { recursive: true });
  } catch {
    // Previous cache version may not exist yet.
  }

  const versionDir = await cacheRoot.getDirectoryHandle(OPFS_VERSION_DIR, { create: true });
  const filesDir = await versionDir.getDirectoryHandle(OPFS_FILES_DIR, { create: true });
  const dirCache = new Map<string, FileSystemDirectoryHandle>();
  const totalBytes = entries.reduce((sum, item) => sum + (item.file.size || 0), 0);
  const manifestFiles: CachedDiscFile[] = [];
  let writtenBytes = 0;

  try {
    for (const entry of entries) {
      if (options.signal?.aborted) {
        throw new Error("OPFS disc cache aborted");
      }
      const safePath = sanitizeCacheRelPath(entry.relPath);
      const parts = safePath.split("/");
      const fileName = parts.pop()!;
      const parentDir = parts.length > 0
        ? await getOrCreateSubdir(filesDir, parts, dirCache)
        : filesDir;
      const handle = (await parentDir.getFileHandle(fileName, { create: true })) as MaybeWritableFileHandle;
      await writeOpfsBlob(
        handle,
        [OPFS_ROOT_DIR, OPFS_VERSION_DIR, OPFS_FILES_DIR, ...safePath.split("/")],
        entry.file,
        chunkBytes,
        (delta) => {
          writtenBytes += delta;
          options.onProgress?.(writtenBytes, totalBytes);
        },
        options,
      );
      manifestFiles.push({ path: safePath, size: entry.file.size });
    }

    const manifest: CachedDiscManifest = {
      version: 1,
      name: meta.name || "Breath of Fire III",
      kind: meta.kind,
      entryPath: meta.entryPath || "",
      totalBytes,
      savedAt: Date.now(),
      files: manifestFiles,
    };
    const manifestHandle = (await versionDir.getFileHandle(OPFS_MANIFEST_NAME, { create: true })) as MaybeWritableFileHandle;
    const manifestBlob = new Blob([new TextEncoder().encode(JSON.stringify(manifest))]);
    await writeOpfsBlob(
      manifestHandle,
      [OPFS_ROOT_DIR, OPFS_VERSION_DIR, OPFS_MANIFEST_NAME],
      manifestBlob,
      chunkBytes,
      () => {},
      options,
    );
    return manifest;
  } catch (err) {
    try {
      await cacheRoot.removeEntry(OPFS_VERSION_DIR, { recursive: true });
    } catch {
      // Best-effort cleanup of incomplete cache.
    }
    throw err;
  }
}

export async function loadDiscFromOpfsCache(
  rootDir?: FileSystemDirectoryHandle,
): Promise<CachedDiscManifest | null> {
  const root = await resolveOpfsRoot(rootDir);
  if (!root) return null;
  try {
    const cacheRoot = await root.getDirectoryHandle(OPFS_ROOT_DIR, { create: false });
    const versionDir = await cacheRoot.getDirectoryHandle(OPFS_VERSION_DIR, { create: false });
    const manifestHandle = await versionDir.getFileHandle(OPFS_MANIFEST_NAME, { create: false });
    const file = await manifestHandle.getFile();
    const parsed = JSON.parse(await file.text()) as Partial<CachedDiscManifest>;
    if (
      !parsed ||
      parsed.version !== 1 ||
      (parsed.kind !== "image" && parsed.kind !== "folder") ||
      !Array.isArray(parsed.files) ||
      parsed.files.length === 0
    ) {
      return null;
    }
    return parsed as CachedDiscManifest;
  } catch {
    return null;
  }
}

export async function openOpfsCachedDiscEntries(
  manifest: CachedDiscManifest,
  rootDir?: FileSystemDirectoryHandle,
): Promise<{ relPath: string; file: File }[] | null> {
  const root = await resolveOpfsRoot(rootDir);
  if (!root) return null;
  try {
    const cacheRoot = await root.getDirectoryHandle(OPFS_ROOT_DIR, { create: false });
    const versionDir = await cacheRoot.getDirectoryHandle(OPFS_VERSION_DIR, { create: false });
    let filesDir: FileSystemDirectoryHandle | null = null;
    try {
      filesDir = await versionDir.getDirectoryHandle(OPFS_FILES_DIR, { create: false });
    } catch {
      // Backward compatibility: Studio/older writers may store files flat under v1/<path>.
      filesDir = null;
    }
    const filesDirCache = new Map<string, FileSystemDirectoryHandle>();
    const flatDirCache = new Map<string, FileSystemDirectoryHandle>();
    const out: { relPath: string; file: File }[] = [];
    for (const item of manifest.files) {
      const safePath = sanitizeCacheRelPath(item.path);
      const parts = safePath.split("/");
      const fileName = parts.pop()!;
      let file: File | null = null;
      if (filesDir) {
        try {
          const parentDir = parts.length > 0
            ? await getExistingSubdir(filesDir, parts, filesDirCache)
            : filesDir;
          const handle = await parentDir.getFileHandle(fileName, { create: false });
          file = await handle.getFile();
        } catch {
          file = null;
        }
      }
      if (!file) {
        const parentDir = parts.length > 0
          ? await getExistingSubdir(versionDir, parts, flatDirCache)
          : versionDir;
        const handle = await parentDir.getFileHandle(fileName, { create: false });
        file = await handle.getFile();
      }
      if (typeof item.size === "number" && file.size !== item.size) {
        return null;
      }
      out.push({ relPath: safePath, file });
    }
    return out;
  } catch {
    return null;
  }
}

export async function clearOpfsDiscCache(rootDir?: FileSystemDirectoryHandle): Promise<void> {
  const root = await resolveOpfsRoot(rootDir);
  if (!root) return;
  try {
    const cacheRoot = await root.getDirectoryHandle(OPFS_ROOT_DIR, { create: false });
    await cacheRoot.removeEntry(OPFS_VERSION_DIR, { recursive: true });
  } catch {
    // Already empty or unsupported.
  }
}

function openHandleDB(): Promise<IDBDatabase | null> {
  return new Promise((resolve) => {
    if (typeof indexedDB === "undefined") {
      resolve(null);
      return;
    }
    const req = indexedDB.open(HANDLE_DB, 1);
    req.onupgradeneeded = () => {
      if (!req.result.objectStoreNames.contains(HANDLE_STORE)) {
        req.result.createObjectStore(HANDLE_STORE);
      }
    };
    req.onsuccess = () => resolve(req.result);
    req.onerror = () => resolve(null);
  });
}

export async function saveDiscFolderHandle(handle: FileSystemDirectoryHandle): Promise<void> {
  const db = await openHandleDB();
  if (!db) return;
  const record: SavedFolder = { name: handle.name || "Disc folder", handle, savedAt: Date.now() };
  await new Promise<void>((resolve) => {
    const tx = db.transaction(HANDLE_STORE, "readwrite");
    tx.objectStore(HANDLE_STORE).put(record, LAST_FOLDER_KEY);
    tx.oncomplete = () => resolve();
    tx.onerror = () => resolve();
  });
}

export async function loadDiscFolderHandle(): Promise<SavedFolder | null> {
  const db = await openHandleDB();
  if (!db) return null;
  return new Promise((resolve) => {
    const tx = db.transaction(HANDLE_STORE, "readonly");
    const req = tx.objectStore(HANDLE_STORE).get(LAST_FOLDER_KEY);
    req.onsuccess = () => {
      const value = req.result as SavedFolder | undefined;
      resolve(value && value.handle ? value : null);
    };
    req.onerror = () => resolve(null);
  });
}

export async function clearDiscFolderHandle(): Promise<void> {
  const db = await openHandleDB();
  if (!db) return;
  await new Promise<void>((resolve) => {
    const tx = db.transaction(HANDLE_STORE, "readwrite");
    tx.objectStore(HANDLE_STORE).delete(LAST_FOLDER_KEY);
    tx.oncomplete = () => resolve();
    tx.onerror = () => resolve();
  });
}

export async function saveDiscFileHandles(handles: FileSystemFileHandle[]): Promise<void> {
  if (!handles || handles.length === 0) return;
  const db = await openHandleDB();
  if (!db) return;
  const primary = handles.find((h) => /\.cue$/i.test(h.name)) ?? handles[0];
  const record: SavedFiles = {
    name: primary.name || "Disc image",
    handles,
    savedAt: Date.now(),
  };
  await new Promise<void>((resolve) => {
    const tx = db.transaction(HANDLE_STORE, "readwrite");
    tx.objectStore(HANDLE_STORE).put(record, LAST_FILES_KEY);
    tx.oncomplete = () => resolve();
    tx.onerror = () => resolve();
  });
}

export async function loadDiscFileHandles(): Promise<SavedFiles | null> {
  const db = await openHandleDB();
  if (!db) return null;
  return new Promise((resolve) => {
    const tx = db.transaction(HANDLE_STORE, "readonly");
    const req = tx.objectStore(HANDLE_STORE).get(LAST_FILES_KEY);
    req.onsuccess = () => {
      const value = req.result as SavedFiles | undefined;
      resolve(value && Array.isArray(value.handles) && value.handles.length > 0 ? value : null);
    };
    req.onerror = () => resolve(null);
  });
}

export async function clearDiscFileHandles(): Promise<void> {
  const db = await openHandleDB();
  if (!db) return;
  await new Promise<void>((resolve) => {
    const tx = db.transaction(HANDLE_STORE, "readwrite");
    tx.objectStore(HANDLE_STORE).delete(LAST_FILES_KEY);
    tx.oncomplete = () => resolve();
    tx.onerror = () => resolve();
  });
}

export async function ensureHandleReadPermission(
  handle: FileSystemHandle | PermissionHandle,
  interactive = true,
): Promise<boolean> {
  const perm = handle as PermissionHandle;
  if (typeof perm.queryPermission === "function") {
    const current = await perm.queryPermission({ mode: "read" });
    if (current === "granted") return true;
  }
  if (!interactive) return false;
  if (typeof perm.requestPermission === "function") {
    const granted = await perm.requestPermission({ mode: "read" });
    return granted === "granted";
  }
  return true;
}

export async function ensureHandlesReadPermission(
  handles: readonly (FileSystemHandle | PermissionHandle)[],
  interactive = true,
): Promise<boolean> {
  if (!handles || handles.length === 0) return false;
  for (const handle of handles) {
    const ok = await ensureHandleReadPermission(handle, interactive);
    if (!ok) return false;
  }
  return true;
}

export async function ensureFolderReadPermission(
  handle: FileSystemDirectoryHandle,
  interactive = true,
): Promise<boolean> {
  return ensureHandleReadPermission(handle as PermissionHandle, interactive);
}

export async function waitForAutoLaunchReady(opts: {
  runtimeReady: Promise<void>;
  sourcesSettled: Promise<void>;
  canLaunch: () => boolean;
}): Promise<boolean> {
  await opts.runtimeReady;
  await opts.sourcesSettled;
  return opts.canLaunch();
}
