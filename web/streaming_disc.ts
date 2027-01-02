import type { Bytes } from "./sources.js";
import type { VFS } from "./archive_extractor.js";

export const blockSize = 64 * 1024;
type Read = (offset: number, length: number, cancel?: AbortSignal) => Promise<Bytes>;

/**
 * Combines two AbortSignals with a Safari <17.4 fallback when AbortSignal.any() is absent.
 * Callers invoke dispose() once the operation settles to avoid retaining abort listeners.
 */
export function combineAbortSignals(
  primary: AbortSignal,
  secondary?: AbortSignal,
): { signal: AbortSignal; dispose: () => void } {
  if (!secondary) return { signal: primary, dispose: () => {} };
  if (typeof AbortSignal !== "undefined" && typeof AbortSignal.any === "function") {
    return { signal: AbortSignal.any([primary, secondary]), dispose: () => {} };
  }
  const combined = new AbortController();
  const forward = (src: AbortSignal) => () => {
    if (!combined.signal.aborted) combined.abort(src.reason);
  };
  if (primary.aborted) {
    combined.abort(primary.reason);
    return { signal: combined.signal, dispose: () => {} };
  }
  if (secondary.aborted) {
    combined.abort(secondary.reason);
    return { signal: combined.signal, dispose: () => {} };
  }
  const onPrimary = forward(primary);
  const onSecondary = forward(secondary);
  primary.addEventListener("abort", onPrimary, { once: true });
  secondary.addEventListener("abort", onSecondary, { once: true });
  return {
    signal: combined.signal,
    dispose: () => {
      primary.removeEventListener("abort", onPrimary);
      secondary.removeEventListener("abort", onSecondary);
    },
  };
}
export interface Source {
  size: number;
  read: Read;
}
export interface StreamFS extends VFS {
  create(path: string, mode: number): { usedBytes: number; bof3Read?: Read };
  unlink?(path: string): void;
}

export function local(file: Blob): Source {
  return {
    size: file.size,
    read: async (start, length) => new Uint8Array(await file.slice(start, start + length).arrayBuffer()),
  };
}

export function httpURL(value: string, base = globalThis.location?.href) {
  const url = new URL(value, base);
  if (!/^https?:$/.test(url.protocol) || url.username || url.password) {
    throw new Error("Expected an HTTP(S) source without credentials");
  }
  return url.href;
}

async function readExactHttpRange(
  response: Response,
  offset: number,
  length: number,
  size: number,
  etag?: string,
): Promise<{ bytes: Bytes; etag?: string }> {
  const end = offset + length - 1;
  const tag = response.headers.get("ETag");
  const declared = response.headers.get("Content-Length");
  if (
    response.status !== 206 ||
    response.headers.get("Content-Range") !== `bytes ${offset}-${end}/${size}` ||
    (etag && tag !== etag) || (declared !== null && Number(declared) !== length) || !response.body
  ) {
    await response.body?.cancel();
    throw new ChangedDisc("Disc range or ETag changed");
  }
  const bytes = new Uint8Array(length);
  let received = 0;
  const reader = response.body.getReader();
  for (;;) {
    const { value, done } = await reader.read();
    if (done) break;
    if (received + value.length > length) {
      await reader.cancel();
      throw new Error("Oversized HTTP range");
    }
    bytes.set(value, received);
    received += value.length;
  }
  if (received !== length) throw new Error("Truncated HTTP range");
  return { bytes, etag: etag ?? tag ?? undefined };
}

export async function remote(
  url: string,
  signal: AbortSignal,
  size = 0,
  etag?: string,
): Promise<Source> {
  const target = httpURL(url);
  const options = { signal, credentials: "omit", redirect: "error" } as const;
  if (!size) {
    const head = await fetch(target, { ...options, method: "HEAD" });
    size = Number(head.headers.get("Content-Length"));
    if (!head.ok || !size || head.headers.get("Accept-Ranges") !== "bytes") {
      throw new Error("Byte ranges unavailable");
    }
    etag = head.headers.get("ETag") ?? undefined;
  }
  return {
    size,
    async read(offset, length, cancel) {
      const end = offset + length - 1;
      const headers = new Headers({ Range: `bytes=${offset}-${end}` });
      if (etag && !etag.startsWith("W/")) headers.set("If-Range", etag);
      const linked = combineAbortSignals(signal, cancel);
      try {
        const response = await fetch(target, { ...options, headers, signal: linked.signal });
        const result = await readExactHttpRange(response, offset, length, size, etag);
        etag = result.etag;
        return result.bytes;
      } finally {
        linked.dispose();
      }
    },
  };
}

function parseRangeResult(
  data: Record<string, unknown> | null | undefined,
  requestId: string,
  offset: number,
  length: number,
  size: number,
): Bytes | null | "ignore" {
  if (!data || data.requestId !== requestId || data.type !== "bof3:read-range-result") {
    return "ignore";
  }
  if (!data.ok || data.offset !== offset || !(data.buffer instanceof ArrayBuffer)) {
    return null;
  }
  const expected = Math.min(length, Math.max(0, size - offset));
  const actual = data.buffer.byteLength;
  if (data.length !== actual || (actual !== length && actual !== expected)) {
    return null;
  }
  return new Uint8Array(data.buffer);
}

export function fromPort(
  port: MessagePort,
  resource: string,
  name: string,
  size: number,
  signal: AbortSignal,
): Source {
  port.start();
  return {
    size,
    async read(offset, length, cancelSignal) {
      const linked = combineAbortSignals(signal, cancelSignal);
      const active = linked.signal;
      if (active.aborted) {
        linked.dispose();
        throw active.reason ?? new Error("Studio read cancelled");
      }
      const requestId = crypto.randomUUID();
      return new Promise<Bytes>((resolve, reject) => {
        function cleanup() {
          port.removeEventListener("message", receive);
          active.removeEventListener("abort", cancel);
          linked.dispose();
          clearTimeout(timer);
        }
        function cancel() {
          cleanup();
          reject(new Error("Studio read cancelled or timed out"));
        }
        function receive({ data }: MessageEvent) {
          const parsed = parseRangeResult(data, requestId, offset, length, size);
          if (parsed === "ignore") return;
          cleanup();
          if (!parsed) reject(new Error("Invalid Studio range"));
          else resolve(parsed);
        }
        const timer = setTimeout(cancel, 15000);
        port.addEventListener("message", receive);
        active.addEventListener("abort", cancel, { once: true });
        try {
          port.postMessage({ type: "bof3:read-range", requestId, resource, name, offset, length });
        } catch (error) {
          cleanup();
          reject(error);
        }
      });
    },
  };
}

export function fromWindow(
  parent: Window,
  origin: string,
  resource: string,
  name: string,
  size: number,
  signal: AbortSignal,
  hostWindow: Pick<Window, "addEventListener" | "removeEventListener"> = globalThis,
): Source {
  return {
    size,
    async read(offset, length, cancelSignal) {
      const linked = combineAbortSignals(signal, cancelSignal);
      const active = linked.signal;
      if (active.aborted) {
        linked.dispose();
        throw active.reason ?? new Error("Studio read cancelled");
      }
      const requestId = crypto.randomUUID();
      return new Promise<Bytes>((resolve, reject) => {
        function cleanup() {
          hostWindow.removeEventListener("message", receive);
          active.removeEventListener("abort", cancel);
          linked.dispose();
          clearTimeout(timer);
        }
        function cancel() {
          cleanup();
          reject(new Error("Studio read cancelled or timed out"));
        }
        function receive(event: MessageEvent) {
          if (event.source !== parent || event.origin !== origin) return;
          const parsed = parseRangeResult(event.data, requestId, offset, length, size);
          if (parsed === "ignore") return;
          cleanup();
          if (!parsed) reject(new Error("Invalid Studio range"));
          else resolve(parsed);
        }
        const timer = setTimeout(cancel, 15000);
        hostWindow.addEventListener("message", receive);
        active.addEventListener("abort", cancel, { once: true });
        try {
          parent.postMessage(
            { type: "bof3:read-range", requestId, resource, name, offset, length },
            origin,
          );
        } catch (error) {
          cleanup();
          reject(error);
        }
      });
    },
  };
}

class ChangedDisc extends Error {}

export class BlockCache {
  private ahead = new Map<string, AbortController>();
  private idle?: ReturnType<typeof setTimeout>;
  private active = 0;

  private cancelAhead() {
    clearTimeout(this.idle);
    for (const [id, controller] of this.ahead) {
      this.pending.delete(id);
      controller.abort();
    }
    this.ahead.clear();
  }

  private blocks = new Map<string, Bytes>();
  private pending = new Map<string, Promise<Bytes>>();
  private bytesStreamed = 0;
  private totalBytes = 0;
  private requests = 0;
  private hits = 0;
  private next = 0;
  private resident = 0;
  private closed = false;

  constructor(private limit = 24 * 1024 * 1024) {}

  close() {
    this.closed = true;
    this.cancelAhead();
    this.blocks.clear();
    this.pending.clear();
    this.resident = 0;
  }

  telemetry() {
    const { bytesStreamed, totalBytes, requests, hits } = this;
    return { bytesStreamed, totalBytes, requests, cacheHitRate: hits / (requests + hits || 1) };
  }

  private async block(source: Source, key: number, start: number, speculative = false) {
    if (this.closed) throw new Error("Stream closed");
    const id = key + ":" + start;
    const cached = this.blocks.get(id);
    if (cached) {
      this.hits++;
      this.blocks.delete(id);
      this.blocks.set(id, cached);
      return cached;
    }
    const pending = this.pending.get(id);
    if (pending) {
      if (!speculative) this.ahead.delete(id);
      return pending;
    }
    const controller = speculative ? new AbortController() : undefined;
    if (controller) this.ahead.set(id, controller);
    const length = Math.min(source.size - start, blockSize);
    this.requests++;
    const request = source.read(start, length, controller?.signal).then((bytes) => {
      controller?.signal.throwIfAborted();
      if (this.closed || bytes.length !== length) throw new Error("Incomplete stream read");
      this.bytesStreamed += length;
      this.resident += length;
      this.blocks.set(id, bytes);
      while (this.resident > this.limit && this.blocks.size) {
        const [old, block] = this.blocks.entries().next().value!;
        this.resident -= block.length;
        this.blocks.delete(old);
      }
      return bytes;
    }).catch((error: unknown) => {
      if (error instanceof ChangedDisc && !controller?.signal.aborted) this.close();
      throw error;
    }).finally(() => {
      if (this.pending.get(id) === request) {
        this.ahead.delete(id);
        this.pending.delete(id);
      }
    });
    this.pending.set(id, request);
    return request;
  }

  open(source: Source): Read {
    const size = source.size;
    if (!Number.isSafeInteger(size) || size <= 0) throw new Error("Invalid stream size");
    const key = ++this.next;
    this.totalBytes += size;
    let next = -1;
    let sequential = 0;
    let last = 0;
    return async (position, length) => {
      if (
        !Number.isSafeInteger(position) || position < 0 || !Number.isSafeInteger(length) || length < 0
      ) {
        throw new RangeError("Invalid byte range");
      }
      if (this.closed) throw new Error("Stream closed");
      const count = Math.max(0, Math.min(size - position, length));
      if (!count) return new Uint8Array();
      const now = performance.now();
      const contiguous = this.active === key && position === next && now - last < 100;
      for (let at = position - position % blockSize; this.ahead.size && at < position + count; at += blockSize) {
        this.ahead.delete(key + ":" + at);
      }
      if (!contiguous) {
        this.cancelAhead();
        sequential = 0;
      }
      this.active = key;
      next = position + count;
      last = now;
      sequential += count;
      // Only demand advances this window. A seek or idle period discards unused requests.
      if (contiguous && sequential >= blockSize / 2) {
        const depth = sequential >= blockSize * 2 ? 4 : 2;
        const base = Math.ceil(next / blockSize) * blockSize;
        for (let i = 0; i < depth && this.ahead.size < depth; ++i) {
          const at = base + i * blockSize;
          const id = key + ":" + at;
          if (at >= size || this.blocks.has(id) || this.pending.has(id)) continue;
          void this.block(source, key, at, true).catch(() => {});
        }
        clearTimeout(this.idle);
        this.idle = setTimeout(() => this.cancelAhead(), 100);
      }
      let copied = 0;
      let output: Bytes | undefined;
      while (copied < count) {
        const at = position + copied;
        const start = at - at % blockSize;
        const bytes = await this.block(source, key, start);
        const part = bytes.subarray(at - start, at - start + count - copied);
        if (part.length === count) return part;
        output ??= new Uint8Array(count);
        output.set(part, copied);
        copied += part.length;
      }
      return output ?? new Uint8Array();
    };
  }

  mount(fs: StreamFS, path: string, source: Source) {
    const read = this.open(source);
    try {
      fs.unlink?.(path);
    } catch {
      // Path does not exist yet.
    }
    const node = fs.create(path, 0o444);
    node.usedBytes = source.size;
    node.bof3Read = read;
  }
}
