// IndexedDB persistence for FileSystemDirectoryHandle (1-click Resume local disc folder).
const HANDLE_DB = "bof3-web-handles";
const HANDLE_STORE = "folders";
const LAST_FOLDER_KEY = "last-disc-folder";

export interface SavedFolder {
  name: string;
  handle: FileSystemDirectoryHandle;
  savedAt: number;
}

interface PermissionHandle extends FileSystemDirectoryHandle {
  queryPermission?(opts: { mode: "read" }): Promise<PermissionState>;
  requestPermission?(opts: { mode: "read" }): Promise<PermissionState>;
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

export async function ensureFolderReadPermission(handle: FileSystemDirectoryHandle): Promise<boolean> {
  const perm = handle as PermissionHandle;
  if (typeof perm.queryPermission === "function") {
    const current = await perm.queryPermission({ mode: "read" });
    if (current === "granted") return true;
  }
  if (typeof perm.requestPermission === "function") {
    const granted = await perm.requestPermission({ mode: "read" });
    return granted === "granted";
  }
  return true;
}
