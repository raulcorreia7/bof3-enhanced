import assert from "node:assert/strict";
import { test } from "node:test";
import {
  BlockCache,
  blockSize as B,
  fromPort,
  fromWindow,
  local,
  remote,
} from "../../web/dist/streaming_disc.js";
import { nativeDisc } from "../../web/dist/sources.js";
import {
  bridge,
  launchOptions,
  mountInputs,
  preview,
  type Runtime,
  validateInputs,
} from "../../web/dist/studio.js";
import { resolveDiscMount } from "../../web/dist/archive_extractor.js";
import {
  createTouchPad,
  describeQuickLoadResult,
  describeQuickSaveResult,
  dpadMaskFromOffset,
  formatQuickSlotOption,
  PAD_BITS,
} from "../../web/dist/touch_pad.js";

const origin = "https://studio.invalid";

test("local file and OPFS snapshots read only aligned misses, coalesce reads and evict LRU", async () => {
  const ranges: number[][] = [];
  const file = {
    size: 650 * 1024 * 1024,
    slice(start: number, end: number) {
      ranges.push([start, end]);
      return new Blob([new Uint8Array(end - start).fill(start / B)]);
    },
  } as Blob;
  const cache = new BlockCache(2 * B);
  const read = cache.open(local(file));
  const [sector] = await Promise.all([read(B - 1, 3), read(16, 2352)]);
  assert.deepEqual([...sector], [0, 1, 1]);
  await read(0, 1);
  await read(2 * B, 1);
  await read(0, 1);
  await read(B, 1);
  assert.deepEqual(ranges, [[0, B], [B, 2 * B], [2 * B, 3 * B], [B, 2 * B]]);
  assert.deepEqual(cache.telemetry(), {
    bytesStreamed: 4 * B,
    totalBytes: file.size,
    requests: 4,
    cacheHitRate: 2 / 6,
  });
  assert.equal((await read(file.size, 2)).length, 0);
  await assert.rejects(read(-1, 1));
  cache.close();
  await assert.rejects(read(0, 1), /closed/);
});

test("206 ranges check Content-Range, ETag and final chunk, reject full transfers", async (t) => {
  const calls: string[] = [];
  const size = B + 3;
  let tag = '"one"';
  let status = 206;
  t.mock.method(globalThis, "fetch", async (_url: string, init: RequestInit) => {
    const headers = new Headers(init.headers);
    const range = headers.get("range")!;
    calls.push(range);
    const start = range.startsWith("bytes=0-") ? 0 : B;
    if (start) assert.equal(headers.get("if-range"), '"one"');
    return new Response(new Uint8Array(start ? 3 : B).fill(7), {
      status,
      headers: { "Content-Range": range.replace("=", " ") + "/" + size, ETag: tag },
    });
  });
  const source = await remote(origin + "/disc", new AbortController().signal, size);
  const cache = new BlockCache();
  const read = cache.open(source);
  assert.equal((await read(B - 1, 6)).length, 4);
  assert.deepEqual(calls, [`bytes=0-${B - 1}`, `bytes=${B}-${B + 2}`]);
  tag = '"two"';
  await assert.rejects(source.read(B, 3), /ETag/);
  status = 200;
  await assert.rejects(source.read(0, B), /range/);
});

test("Studio MessagePort correlates ranges, ignores stale replies, cancels stalled reads", async () => {
  const { port1, port2 } = new MessageChannel();
  const abort = new AbortController();
  const file = fromPort(port2, "disc", "image.bin", 4, abort.signal);
  try {
    port1.onmessage = ({ data }) => {
      assert.equal(data.type, "bof3:read-range");
      assert.equal(data.name, "image.bin");
      const reply = {
        ...data,
        type: "bof3:read-range-result",
        ok: true,
        buffer: new Uint8Array([5, 6]).buffer,
      };
      port1.postMessage({ ...reply, requestId: "stale", ok: false });
      port1.postMessage(reply, [reply.buffer]);
    };
    assert.deepEqual([...(await file.read(1, 2))], [5, 6]);
    port1.onmessage = null;
    const pending = file.read(0, 1);
    abort.abort();
    await assert.rejects(pending, /cancelled/);
  } finally {
    port1.close();
    port2.close();
  }
});

test("mount and cue references cannot escape the VFS", () => {
  const disc = { name: "disc.bin", size: 10 };
  for (const name of ["../file", "dir\\..\\file", "/tmp/x", "x//y", "C:/dir", "%2e%2e/x", "x\0y"]) {
    assert.throws(() => validateInputs({ disc, mods: [{ name, size: 1 }] }));
  }
  const fs = {
    readFile: () => new TextEncoder().encode('FILE "../disc.bin" BINARY'),
  } as unknown as Runtime["FS"];
  assert.throws(() =>
    resolveDiscMount(fs, [
      { path: "/disc/x.cue", rel: "x.cue", bytes: 1 },
      { path: "/disc/disc.bin", rel: "disc.bin", bytes: 10 },
    ]), /escapes/);
});

test("preview commands select a single simulation target and constrain settings", () => {
  assert.equal(preview({ spell: { abilityId: 5 } }), "preview_ability = 5\n");
  assert.equal(preview({ area: 0 }), "preview_area = 0\n");
  assert.equal(preview({ encounter: "fight_007" }), "preview_encounter = 7\n");
  assert.deepEqual(launchOptions({ preset: "smooth", settings: { internal_res: 2 } }), [
    "--preset",
    "smooth",
    "--set",
    "video.internal_res=2",
  ]);
  assert.throws(() => launchOptions({ settings: { "disc.path": "other" } }));
  assert.throws(() => preview({ area: "0\nmagic=1" }));
});

test("server slice mounts only declared assets and snapshot, with no disc prefetch", async (t) => {
  const calls: string[] = [];
  const files = new Map<string, Uint8Array>();
  const nodes = new Map<
    string,
    { bof3Read?: (offset: number, length: number) => Promise<Uint8Array> }
  >();
  const runtime = {
    bof3Streaming: true,
    FS: {
      mkdirTree() {},
      create(path: string) {
        const node = {};
        nodes.set(path, node);
        return node;
      },
      writeFile(path: string, data: Uint8Array) {
        files.set(path, data);
      },
    },
  } as unknown as Runtime;
  t.mock.method(globalThis, "fetch", async (url: string, init: RequestInit) => {
    const path = new URL(url).pathname.slice("/api/v1/".length);
    calls.push(path);
    switch (path) {
      case "health":
        return Response.json({ ok: true, disc: true });
      case "disc/info":
        return Response.json({ total_bytes: 2 * B, sector_size: 2352, etag: '"v1"' });
      case "vfs/index":
        return Response.json({ files: [{ path: "demo/fx/a", size: 1 }, { path: "unused/x", size: B }] });
      case "slices/cast/manifest":
        return Response.json({
          id: "cast",
          ranges: [{ offset: B, length: 50 }],
          assets: [{ pack: "demo", path: "fx/a" }],
          state: { size: 2 },
        });
      case "slices/cast/state":
        return new Response(new Uint8Array([1, 2]));
      case "mods/demo/fx/a":
        return new Response(new Uint8Array([3]), {
          status: 206,
          headers: { "Content-Range": "bytes 0-0/1" },
        });
      case "disc/range":
        assert.equal(new Headers(init.headers).get("If-Range"), '"v1"');
        return new Response(new Uint8Array(B), {
          status: 206,
          headers: { "Content-Range": `bytes ${B}-${2 * B - 1}/${2 * B}`, ETag: '"v1"' },
        });
      default:
        throw new Error("unexpected request " + path);
    }
  });
  const cache = new BlockCache();
  const args = await mountInputs(
    runtime,
    { disc: { kind: "none", name: "", size: 0 }, serverUrl: origin },
    undefined,
    { sliceId: "cast", area: "named" },
    cache,
    new AbortController().signal,
  );
  assert.ok(args.includes("--load-snapshot"));
  assert.ok(!args.includes("--sim-setup"));
  assert.deepEqual([...files.get("/slice.state")!], [1, 2]);
  assert.equal(calls.includes("mods/demo/fx/a"), false);
  assert.deepEqual([...(await nodes.get("/mods/demo/fx/a")!.bof3Read!(0, 1))], [3]);
  assert.equal(calls.includes("disc/range"), false);
  await nodes.get("/disc/track.bin")!.bof3Read!(B + 10, 1);
  assert.equal(cache.telemetry().bytesStreamed, B + 1);
});

test("trusted parent gates lifecycle and stops each instance once on switch or unload", async () => {
  const log: string[] = [];
  const parent = {
    postMessage(data: { type: string }, target: string) {
      assert.equal(target, origin);
      log.push(data.type);
    },
  } as Window;
  const studio = bridge(parent, origin, () => ({
    signal: new AbortController().signal,
    async start(_inputs, _port, scene) {
      log.push("start " + scene.sliceId);
    },
    async stop() {
      log.push("stop");
    },
    compare() {
      log.push("compare");
    },
    capture() {
      log.push("capture");
    },
  }));
  function event(type: string, payload: object = {}) {
    return {
      source: parent,
      origin,
      ports: [],
      data: { type: "bof3:" + type, payload },
    } as unknown as MessageEvent;
  }
  const mount = event("mount-inputs", { disc: { name: "disc.iso", size: B } });
  await studio.receive({ ...mount, origin: "https://other.invalid" } as MessageEvent);
  await studio.receive({ ...mount, source: null } as MessageEvent);
  await studio.receive(event("play-slice"));
  assert.deepEqual(log, []);
  await studio.receive(mount);
  await studio.receive(event("stage-scene", { area: 2 }));
  await studio.receive(event("apply-settings", { video: { internal_res: 2 } }));
  await studio.receive(event("play-slice", { sliceId: "one" }));
  await studio.receive(event("set-compare"));
  await studio.receive(event("capture-frame"));
  await studio.receive(event("load-state", { sliceId: "two" }));
  await studio.receive(event("unload-state"));
  await studio.dispose();
  assert.deepEqual(log, [
    "bof3:mounted",
    "start one",
    "compare",
    "capture",
    "stop",
    "start two",
    "stop",
    "bof3:state-unloaded",
  ]);
});

test("sequential demand bounds read-ahead and seeks cancel unused ranges", async () => {
  assert.equal(B, 65536);
  const requests: number[] = [];
  const cancelled: number[] = [];
  const cache = new BlockCache();
  const read = cache.open({
    size: 20 * B,
    async read(start, length, signal) {
      requests.push(start / B);
      if (!signal) return new Uint8Array(length);
      return new Promise<Uint8Array>((_, reject) => {
        signal.addEventListener("abort", () => {
          cancelled.push(start / B);
          reject(signal.reason);
        });
      });
    },
  });
  await read(0, B / 2);
  assert.deepEqual(requests, [0]);
  await read(B / 2, B / 2);
  assert.deepEqual(requests, [0, 1, 2]);
  await read(8 * B, 8);
  assert.deepEqual(cancelled, [1, 2]);
  assert.deepEqual(requests, [0, 1, 2, 8]);
  cache.close();
});

test("native HTTP launch passes server roots without fetching a disc in the shell", async (t) => {
  const runtime = {
    _engine_native_http: () => 1,
    FS: { mkdirTree() {} },
  } as unknown as Runtime;
  t.mock.method(globalThis, "fetch", async (url: string) => {
    assert.equal(url, origin + "/api/v1/health");
    return Response.json({ ok: true, disc: true });
  });
  const args = await mountInputs(
    runtime,
    { disc: { kind: "none", name: "", size: 0 }, serverUrl: origin },
    undefined,
    {},
    new BlockCache(),
    new AbortController().signal,
  );
  assert.deepEqual(args.slice(0, 4), ["--disc-url", origin, "--vfs-url", origin]);
});

test("an idle sequential reader never extends its window or pins speculative fetches", async () => {
  const starts: number[] = [];
  const signals: AbortSignal[] = [];
  const cache = new BlockCache();
  const read = cache.open({
    size: 32 * B,
    async read(start, length, signal) {
      starts.push(start / B);
      if (!signal) return new Uint8Array(length);
      signals.push(signal);
      return new Promise<Uint8Array>((_, reject) => {
        signal.addEventListener("abort", () => reject(signal.reason));
      });
    },
  });
  await read(0, B);
  await read(B, B);
  assert.equal(signals.length, 4);
  await new Promise((resolve) => setTimeout(resolve, 130));
  assert.equal(starts.length, 6);
  assert.ok(signals.every((signal) => signal.aborted));
  cache.close();
});

test("fromWindow supports window.postMessage byte-range RPC and EOF clamping", async () => {
  const listeners = new Set<(event: MessageEvent) => void>();
  const hostWindow = {
    addEventListener(_type: string, fn: (event: MessageEvent) => void) {
      listeners.add(fn);
    },
    removeEventListener(_type: string, fn: (event: MessageEvent) => void) {
      listeners.delete(fn);
    },
  } as unknown as Pick<Window, "addEventListener" | "removeEventListener">;
  const parent = {
    postMessage(data: Record<string, unknown>, targetOrigin: string) {
      assert.equal(targetOrigin, origin);
      assert.equal(data.type, "bof3:read-range");
      const buf = new Uint8Array([9, 8]).buffer;
      const evt = {
        source: parent,
        origin,
        data: {
          type: "bof3:read-range-result",
          requestId: data.requestId,
          ok: true,
          offset: data.offset,
          length: 2,
          buffer: buf,
        },
      } as unknown as MessageEvent;
      for (const fn of listeners) fn(evt);
    },
  } as unknown as Window;
  const src = fromWindow(parent, origin, "disc", "game.bin", 4, new AbortController().signal, hostWindow);
  assert.deepEqual([...(await src.read(2, 4))], [9, 8]);
  assert.equal(listeners.size, 0);
});

test("nativeDisc recognizes both /api/v1/disc/range and /api/v1/disc/bin", () => {
  assert.equal(nativeDisc(origin + "/api/v1/disc/range"), origin);
  assert.equal(nativeDisc(origin + "/api/v1/disc/bin"), origin);
  assert.equal(nativeDisc(origin + "/disc/game.iso"), origin + "/disc/game.iso");
});

test("bridge coalesces synchronous play-slice + load-state into a single boot and reloads after unload", async () => {
  const log: string[] = [];
  const parent = {
    postMessage(data: { type: string }, target: string) {
      assert.equal(target, origin);
      log.push(data.type);
    },
  } as Window;
  const studio = bridge(parent, origin, () => ({
    signal: new AbortController().signal,
    async start(_inputs, _port, scene) {
      log.push("start " + scene.sliceId + " " + (scene.preset ?? ""));
    },
    async stop() {
      log.push("stop");
    },
    compare() {},
    capture() {},
  }));
  function event(type: string, payload: object = {}) {
    return {
      source: parent,
      origin,
      ports: [],
      data: { type: "bof3:" + type, payload },
    } as unknown as MessageEvent;
  }
  await studio.receive(event("mount-inputs", { disc: { name: "disc.iso", size: B } }));
  // Synchronous burst matching LiveEngineViewport.svelte:81-96
  const p1 = studio.receive(event("stage-scene", { area: "chrysm-lasers" }));
  const p2 = studio.receive(event("apply-settings", { preset: "balanced" }));
  const p3 = studio.receive(event("play-slice", { sliceId: "track:chrysm/01" }));
  const p4 = studio.receive(event("load-state", { sliceId: "track:chrysm/01", stateUrl: origin + "/api/v1/slices/x/state" }));
  await Promise.all([p1, p2, p3, p4]);
  await studio.receive(event("unload-state", { reason: "stop" }));
  await studio.receive(event("play-slice", { sliceId: "track:chrysm/02" }));
  await studio.dispose();
  assert.deepEqual(log, [
    "bof3:mounted",
    "start track:chrysm/01 balanced",
    "stop",
    "bof3:state-unloaded",
    "start track:chrysm/02 ",
    "stop",
  ]);
});

test("preview ignores non-numeric slugs and sliceless 404 falls back cleanly", async (t) => {
  assert.equal(preview({ area: "chrysm-lasers" }), "");
  assert.deepEqual(launchOptions({ preset: "balanced", settings: { renderer: "vulkan", internal_res: 2 } }), [
    "--preset",
    "enhanced",
    "--set",
    "video.internal_res=2",
  ]);
  const runtime = {
    _engine_native_http: () => 1,
    FS: { mkdirTree() {}, writeFile() {} },
  } as unknown as Runtime;
  t.mock.method(globalThis, "fetch", async (url: string) => {
    const path = new URL(url).pathname;
    if (path === "/api/v1/health") return Response.json({ ok: true, disc: true });
    return new Response("not found", { status: 404 });
  });
  const args = await mountInputs(
    runtime,
    { disc: { kind: "url", name: "", size: 0, url: origin + "/api/v1/disc/bin" } },
    undefined,
    { sliceId: "track:boss/01", area: "chrysm-lasers", stateUrl: origin + "/api/v1/slices/track-boss-01/state" },
    new BlockCache(),
    new AbortController().signal,
  );
  assert.deepEqual(args.slice(0, 4), ["--disc-url", origin, "--vfs-url", origin]);
  assert.equal(args.includes("--load-snapshot"), false);
});

test("touch D-pad tracks live Left->Right drags, simultaneous face buttons, and pointercancel cleanup", () => {
  assert.equal(dpadMaskFromOffset(0, 0, 60), 0);
  assert.equal(dpadMaskFromOffset(-45, 0, 60), PAD_BITS.left);
  assert.equal(dpadMaskFromOffset(45, 0, 60), PAD_BITS.right);
  assert.equal(dpadMaskFromOffset(40, -40, 60), PAD_BITS.right | PAD_BITS.up);

  type Listener = (ev: Record<string, unknown>) => void;
  function makeNode(pad?: string) {
    const listeners = new Map<string, Listener[]>();
    const classes = new Set<string>();
    return {
      dataset: pad ? { pad } : {},
      classList: {
        toggle(name: string, force?: boolean) {
          if (force) classes.add(name);
          else classes.delete(name);
        },
        has: (name: string) => classes.has(name),
      },
      addEventListener(type: string, fn: Listener) {
        const list = listeners.get(type) ?? [];
        list.push(fn);
        listeners.set(type, list);
      },
      dispatch(type: string, ev: Record<string, unknown>) {
        for (const fn of listeners.get(type) ?? []) fn({ preventDefault() {}, ...ev });
      },
      getBoundingClientRect() {
        return { left: 0, top: 0, width: 120, height: 120 };
      },
      contains: () => false,
    };
  }

  const winListeners = new Map<string, Listener[]>();
  const prevWindow = (globalThis as Record<string, unknown>).window;
  (globalThis as Record<string, unknown>).window = {
    addEventListener(type: string, fn: Listener) {
      const list = winListeners.get(type) ?? [];
      list.push(fn);
      winListeners.set(type, list);
    },
  };
  const dispatchWin = (type: string, ev: Record<string, unknown>) => {
    for (const fn of winListeners.get(type) ?? []) fn({ preventDefault() {}, ...ev });
  };

  try {
    const dpad = makeNode();
    const leftBtn = makeNode("left");
    const rightBtn = makeNode("right");
    const crossBtn = makeNode("cross");
    dpad.contains = ((n: unknown) => n === leftBtn || n === rightBtn) as unknown as () => boolean;
    const root = {
      ...makeNode(),
      querySelector: (sel: string) => (sel === ".touch-dpad" ? dpad : null),
      querySelectorAll: () => [leftBtn, rightBtn, crossBtn],
    };

    const masks: number[] = [];
    const pad = createTouchPad(root as unknown as HTMLElement, (m) => masks.push(m));
    pad.setVisible(true);
    // Pointer 1 presses Left, drags across to Right (emitted via window pointermove),
    // while Pointer 2 presses Cross simultaneously, then both cancel cleanly.
    dpad.dispatch("pointerdown", { pointerId: 1, clientX: 15, clientY: 60 });
    dispatchWin("pointermove", { pointerId: 1, clientX: 16, clientY: 60 });
    dispatchWin("pointermove", { pointerId: 1, clientX: 105, clientY: 60 });
    crossBtn.dispatch("pointerdown", { pointerId: 2 });
    dispatchWin("pointercancel", { pointerId: 1 });
    dispatchWin("pointercancel", { pointerId: 2 });
    assert.deepEqual(masks, [
      PAD_BITS.left,
      PAD_BITS.right,
      PAD_BITS.right | PAD_BITS.cross,
      PAD_BITS.cross,
      0,
    ]);
    crossBtn.dispatch("pointerdown", { pointerId: 3 });
    crossBtn.dispatch("pointerdown", { pointerId: 4 });
    root.dispatch("lostpointercapture", { pointerId: 3 });
    assert.equal(crossBtn.classList.has("pressed"), true);
    dispatchWin("pagehide", {});
    assert.equal(crossBtn.classList.has("pressed"), false);
    dpad.dispatch("pointerdown", { pointerId: 5, clientX: 15, clientY: 60 });
    pad.setVisible(false);
    dispatchWin("pointermove", { pointerId: 5, clientX: 105, clientY: 60 });
    assert.deepEqual(masks.slice(5), [PAD_BITS.cross, 0, PAD_BITS.left, 0]);
  } finally {
    (globalThis as Record<string, unknown>).window = prevWindow;
  }
});

test("quick save/load helpers format occupancy timestamps and never mislabel restore errors as empty", () => {
  assert.equal(formatQuickSlotOption(0, null), "Quick Slot 1 (Empty)");
  const occupied = formatQuickSlotOption(2, new Date(2026, 0, 1, 9, 5).getTime());
  assert.equal(occupied, "Quick Slot 3 (09:05)");

  assert.equal(describeQuickLoadResult(0, 1), "Loaded Quick Slot 1");
  assert.equal(describeQuickLoadResult(0, 0), "Quick Slot 1 is empty");
  assert.match(describeQuickLoadResult(0, -1), /failed to restore/i);
  assert.doesNotMatch(describeQuickLoadResult(0, -1), /empty/i);

  assert.equal(describeQuickSaveResult(1, 1), "Saved Quick Slot 2");
  assert.match(describeQuickSaveResult(1, 0), /try in gameplay/i);
  assert.match(describeQuickSaveResult(1, -1), /failed to write/i);
});

test("detectExtractedDiscRoot and resolveDiscMount mount extracted folders directly without auto.cue", async () => {
  const { detectExtractedDiscRoot, resolveDiscMount } = await import("../../web/dist/archive_extractor.js");
  assert.equal(
    detectExtractedDiscRoot(["disc/SYSTEM.CNF", "disc/SLUS_004.22", "disc/BIN/AREA000.BIN"]),
    "disc",
  );
  assert.equal(detectExtractedDiscRoot(["BIN/AREA000.EMI", "BIN/DATA.BIN"]), "");
  assert.equal(detectExtractedDiscRoot(["game.cue", "game.bin"]), null);
  assert.equal(detectExtractedDiscRoot(["game.iso"]), null);

  const written: string[] = [];
  const fakeFs = {
    mkdirTree() {},
    mkdir() {},
    readFile: () => new Uint8Array(),
    writeFile(path: string) {
      written.push(path);
    },
    readdir: () => [],
    stat: () => ({ mode: 0o100444 }),
    isDir: () => false,
    analyzePath: () => ({ exists: false }),
  };
  const mount = resolveDiscMount(fakeFs, [
    { rel: "disc/SYSTEM.CNF", path: "/disc/disc/SYSTEM.CNF", bytes: 68 },
    { rel: "disc/SLUS_004.22", path: "/disc/disc/SLUS_004.22", bytes: 123456 },
    { rel: "disc/BIN/AREA000.BIN", path: "/disc/disc/BIN/AREA000.BIN", bytes: 4096 },
  ]);
  assert.equal(mount.cuePath, null);
  assert.equal(mount.dirPath, "/disc/disc");
  assert.equal(written.length, 0, "Must not synthesize /disc/auto.cue for extracted trees");
});

test("loadSourcesToml treats comment-only placeholder as local mode with zero errors", async () => {
  const { loadSourcesToml } = await import("../../web/dist/sources.js");
  const prevFetch = globalThis.fetch;
  globalThis.fetch = (async () =>
    new Response("# Optional remote sources manifest.\n\n# Bind-mount to override.\n", {
      status: 200,
    })) as typeof fetch;
  try {
    const res = await loadSourcesToml("./sources.toml");
    assert.deepEqual(res, { found: false, config: null, errors: [] });
  } finally {
    globalThis.fetch = prevFetch;
  }
});

test("OPFS disc cache streams chunks, writes manifest last, reads back via slice, and cleans up on abort", async () => {
  const {
    clearOpfsDiscCache,
    ensureHandlesReadPermission,
    loadDiscFromOpfsCache,
    openOpfsCachedDiscEntries,
    saveDiscToOpfsCache,
  } = await import("../../web/dist/handle_store.js");

  class MemFile {
    data = new Uint8Array(0);
    name: string;
    constructor(name: string) {
      this.name = name;
    }
    async createWritable() {
      const chunks: Uint8Array[] = [];
      return {
        write: async (buf: ArrayBuffer | Uint8Array) => {
          chunks.push(buf instanceof Uint8Array ? new Uint8Array(buf) : new Uint8Array(buf));
        },
        close: async () => {
          const total = chunks.reduce((s, c) => s + c.byteLength, 0);
          const merged = new Uint8Array(total);
          let off = 0;
          for (const c of chunks) {
            merged.set(c, off);
            off += c.byteLength;
          }
          this.data = merged;
        },
        abort: async () => {
          chunks.length = 0;
        },
      };
    }
    async getFile() {
      const blob = new Blob([this.data]);
      return Object.assign(blob, { name: this.name }) as unknown as File;
    }
  }

  class MemDir {
    dirs = new Map<string, MemDir>();
    files = new Map<string, MemFile>();
    name: string;
    constructor(name: string) {
      this.name = name;
    }
    async getDirectoryHandle(name: string, opts?: { create?: boolean }) {
      let dir = this.dirs.get(name);
      if (!dir) {
        if (!opts?.create) throw new Error("NotFoundError: " + name);
        dir = new MemDir(name);
        this.dirs.set(name, dir);
      }
      return dir;
    }
    async getFileHandle(name: string, opts?: { create?: boolean }) {
      let file = this.files.get(name);
      if (!file) {
        if (!opts?.create) throw new Error("NotFoundError: " + name);
        file = new MemFile(name);
        this.files.set(name, file);
      }
      return file;
    }
    async removeEntry(name: string) {
      this.dirs.delete(name);
      this.files.delete(name);
    }
  }

  const root = new MemDir("root") as unknown as FileSystemDirectoryHandle;
  const payload = new Uint8Array(3500);
  for (let i = 0; i < payload.length; i++) payload[i] = i & 0xff;
  const cueBytes = new TextEncoder().encode('FILE "track.bin" BINARY\n');

  const progress: number[] = [];
  const manifest = await saveDiscToOpfsCache(
    [
      { relPath: "game/game.cue", file: new Blob([cueBytes]) },
      { relPath: "game/track.bin", file: new Blob([payload]) },
    ],
    { name: "BOF3", kind: "image", entryPath: "game/game.cue" },
    { rootDir: root, chunkBytes: 1024, onProgress: (w) => progress.push(w) },
  );
  assert.ok(manifest);
  assert.equal(manifest.version, 1);
  assert.equal(manifest.kind, "image");
  assert.equal(manifest.files.length, 2);
  assert.ok(progress.length >= 4, "Expected multi-chunk streaming progress");

  const loaded = await loadDiscFromOpfsCache(root);
  assert.deepEqual(loaded, manifest);
  const opened = await openOpfsCachedDiscEntries(loaded!, root);
  assert.ok(opened && opened.length === 2);
  const tailSlice = new Uint8Array(await opened[1].file.slice(3000, 3500).arrayBuffer());
  assert.deepEqual(tailSlice, payload.subarray(3000, 3500));

  // Aborted write must remove partial v1 directory and leave no corrupt manifest.
  const ac = new AbortController();
  ac.abort();
  await assert.rejects(
    saveDiscToOpfsCache(
      [{ relPath: "x.bin", file: new Blob([payload]) }],
      { name: "Aborted", kind: "image", entryPath: "x.bin" },
      { rootDir: root, signal: ac.signal },
    ),
  );
  assert.equal(await loadDiscFromOpfsCache(root), null);

  await clearOpfsDiscCache(root);
  assert.equal(await loadDiscFromOpfsCache(root), null);

  // Tier 2 handle permission check queries before requesting (zero prompts when already granted).
  let requested = 0;
  const ok = await ensureHandlesReadPermission([
    {
      queryPermission: async () => "granted",
      requestPermission: async () => {
        requested += 1;
        return "granted";
      },
    },
  ]);
  assert.equal(ok, true);
  assert.equal(requested, 0);
});

test("waitForAutoLaunchReady gates OPFS auto-launch until runtime and sources settle", async () => {
  const { waitForAutoLaunchReady } = await import("../../web/dist/handle_store.js");
  let resolveRuntime!: () => void;
  let resolveSources!: () => void;
  const runtimeReady = new Promise<void>((r) => {
    resolveRuntime = r;
  });
  const sourcesSettled = new Promise<void>((r) => {
    resolveSources = r;
  });
  let settled = false;
  const pending = waitForAutoLaunchReady({
    runtimeReady,
    sourcesSettled,
    canLaunch: () => true,
  }).then((v) => {
    settled = true;
    return v;
  });

  await Promise.resolve();
  assert.equal(settled, false, "Must not auto-launch before runtimeReady");
  resolveRuntime();
  await Promise.resolve();
  assert.equal(settled, false, "Must not auto-launch before sourcesSettled");
  resolveSources();
  assert.equal(await pending, true);

  // If user clears cache or sources.toml activates while waiting, auto-launch cancels cleanly.
  let canLaunchNow = true;
  let resolveRt2!: () => void;
  const rt2 = new Promise<void>((r) => {
    resolveRt2 = r;
  });
  const cancelled = waitForAutoLaunchReady({
    runtimeReady: rt2,
    sourcesSettled: Promise.resolve(),
    canLaunch: () => canLaunchNow,
  });
  canLaunchNow = false;
  resolveRt2();
  assert.equal(await cancelled, false);
});

test("BlockCache.mount unlinks existing path so same-page retry never hits EEXIST", () => {
  const existing = new Set<string>(["/disc/track1.bin"]);
  const created: string[] = [];
  const fs = {
    mkdirTree() {},
    writeFile() {},
    unlink(path: string) {
      if (!existing.delete(path)) throw { name: "ErrnoError", errno: 44 };
    },
    create(path: string) {
      if (existing.has(path)) throw { name: "ErrnoError", errno: 20 };
      existing.add(path);
      created.push(path);
      return { usedBytes: 0 };
    },
  };
  const cache = new BlockCache();
  const src = { size: 2048, read: async () => new Uint8Array(2048) };
  cache.mount(fs, "/disc/track1.bin", src);
  cache.mount(fs, "/disc/track1.bin", src);
  assert.deepEqual(created, ["/disc/track1.bin", "/disc/track1.bin"]);
});

test("openOpfsCachedDiscEntries reads both canonical v1/files/<path> and flat v1/<path> layouts", async () => {
  const { loadDiscFromOpfsCache, openOpfsCachedDiscEntries } = await import(
    "../../web/dist/handle_store.js"
  );
  class MemFileHandle {
    name: string;
    bytes: Uint8Array;
    constructor(name: string, bytes: Uint8Array) {
      this.name = name;
      this.bytes = bytes;
    }
    async getFile() {
      return new Blob([this.bytes]) as unknown as File;
    }
  }
  class MemDirHandle {
    name: string;
    dirs = new Map<string, MemDirHandle>();
    files = new Map<string, MemFileHandle>();
    constructor(name: string) {
      this.name = name;
    }
    async getDirectoryHandle(name: string) {
      const d = this.dirs.get(name);
      if (!d) throw new Error("NotFoundError: " + name);
      return d;
    }
    async getFileHandle(name: string) {
      const f = this.files.get(name);
      if (!f) throw new Error("NotFoundError: " + name);
      return f;
    }
  }

  const root = new MemDirHandle("opfs");
  const cacheRoot = new MemDirHandle("bof3-disc-cache");
  const v1 = new MemDirHandle("v1");
  root.dirs.set("bof3-disc-cache", cacheRoot);
  cacheRoot.dirs.set("v1", v1);

  const flatBytes = new Uint8Array([0x42, 0x4f, 0x46, 0x33, 0x01, 0x02, 0x03, 0x04]);
  const manifest = {
    version: 1,
    name: "studio-flat.bin",
    kind: "image",
    entryPath: "studio-flat.bin",
    totalBytes: flatBytes.byteLength,
    savedAt: 1,
    files: [{ path: "studio-flat.bin", size: flatBytes.byteLength }],
  };
  v1.files.set("manifest.json", new MemFileHandle("manifest.json", new TextEncoder().encode(JSON.stringify(manifest))));
  v1.files.set("studio-flat.bin", new MemFileHandle("studio-flat.bin", flatBytes));

  const loaded = await loadDiscFromOpfsCache(root as unknown as FileSystemDirectoryHandle);
  assert.ok(loaded);
  const entries = await openOpfsCachedDiscEntries(loaded!, root as unknown as FileSystemDirectoryHandle);
  assert.ok(entries && entries.length === 1);
  assert.deepEqual(new Uint8Array(await entries[0].file.arrayBuffer()), flatBytes);

  // Truncated OPFS file (size mismatch vs manifest) must be rejected as incomplete.
  v1.files.set("studio-flat.bin", new MemFileHandle("studio-flat.bin", new Uint8Array([0x42])));
  assert.equal(
    await openOpfsCachedDiscEntries(loaded!, root as unknown as FileSystemDirectoryHandle),
    null,
  );
});

test("buildBrowserLaunchArgs passes --windowed by default and respects explicit override", async () => {
  const { buildBrowserLaunchArgs } = await import("../../web/dist/sources.js");
  const args = buildBrowserLaunchArgs({
    discFlag: "--disc",
    discPath: "/disc/game.cue",
    saveDir: "/saves",
    preset: "enhanced",
    aspect: "16:9",
  });
  assert.ok(args.includes("--windowed"));
  assert.equal(args.includes("--fullscreen"), false);
  const override = buildBrowserLaunchArgs({
    discFlag: "--disc",
    discPath: "/disc/game.cue",
    saveDir: "/saves",
    extraArgs: ["--fullscreen"],
  });
  assert.equal(override.includes("--windowed"), false);
  assert.ok(override.includes("--fullscreen"));
});

test("combineAbortSignals falls back cleanly when AbortSignal.any is unavailable", async () => {
  const { combineAbortSignals } = await import("../../web/dist/streaming_disc.js");
  const origAny = AbortSignal.any;
  Object.defineProperty(AbortSignal, "any", { value: undefined, configurable: true });
  try {
    const a = new AbortController();
    const b = new AbortController();
    const linked = combineAbortSignals(a.signal, b.signal);
    assert.equal(linked.signal.aborted, false);
    b.abort(new Error("cancel-b"));
    assert.equal(linked.signal.aborted, true);
    linked.dispose();

    const preAborted = new AbortController();
    preAborted.abort();
    const linked2 = combineAbortSignals(preAborted.signal, new AbortController().signal);
    assert.equal(linked2.signal.aborted, true);
    linked2.dispose();
  } finally {
    Object.defineProperty(AbortSignal, "any", { value: origAny, configurable: true });
  }
});

test("saveDiscToOpfsCache uses Safari sync worker fallback when createWritable is absent", async () => {
  const { saveDiscToOpfsCache } = await import("../../web/dist/handle_store.js");
  class NoWritableFile {
    name: string;
    constructor(name: string) {
      this.name = name;
    }
    async getFile() {
      return new Blob([]) as unknown as File;
    }
  }
  class MemDir {
    dirs = new Map<string, MemDir>();
    files = new Map<string, NoWritableFile>();
    async getDirectoryHandle(name: string, opts?: { create?: boolean }) {
      let dir = this.dirs.get(name);
      if (!dir) {
        if (!opts?.create) throw new Error("NotFound");
        dir = new MemDir();
        this.dirs.set(name, dir);
      }
      return dir;
    }
    async getFileHandle(name: string) {
      let fh = this.files.get(name);
      if (!fh) {
        fh = new NoWritableFile(name);
        this.files.set(name, fh);
      }
      return fh;
    }
  }
  const writtenPaths: string[] = [];
  const writtenSizes: number[] = [];
  const root = new MemDir() as unknown as FileSystemDirectoryHandle;
  const manifest = await saveDiscToOpfsCache(
    [{ relPath: "track.bin", file: new Blob([new Uint8Array(2048)]) }],
    { name: "SafariTest", kind: "image", entryPath: "track.bin" },
    {
      rootDir: root,
      syncWriteFallback: async (segments, blob, _chunk, onChunk) => {
        writtenPaths.push(segments.join("/"));
        writtenSizes.push(blob.size);
        onChunk(blob.size);
      },
    },
  );
  assert.ok(manifest);
  assert.deepEqual(writtenPaths, [
    "bof3-disc-cache/v1/files/track.bin",
    "bof3-disc-cache/v1/manifest.json",
  ]);
  assert.equal(writtenSizes[0], 2048);
});

test("buildStoreZip creates valid uncompressed ZIP archive for multi-file save exports", async () => {
  const { buildStoreZip } = await import("../../web/dist/handle_store.js");
  const card1 = new Uint8Array([0x4d, 0x43, 0x01, 0x02]);
  const card2 = new Uint8Array([0x4d, 0x43, 0x03, 0x04]);
  const snap = new Uint8Array([0x42, 0x33, 0x53, 0x00, 0x99]);
  const zip = buildStoreZip([
    { name: "card1.mcr", data: card1 },
    { name: "card2.mcr", data: card2 },
    { name: "quick_slot_0.b3s", data: snap },
  ]);
  const view = new DataView(zip.buffer, zip.byteOffset, zip.byteLength);
  // Local file header magic PK\x03\x04 and End of Central Directory PK\x05\x06 with 3 entries.
  assert.equal(view.getUint32(0, true), 0x04034b50);
  const eocdOff = zip.byteLength - 22;
  assert.equal(view.getUint32(eocdOff, true), 0x06054b50);
  assert.equal(view.getUint16(eocdOff + 8, true), 3);
  assert.equal(view.getUint16(eocdOff + 10, true), 3);
  const decoded = new TextDecoder().decode(zip);
  assert.ok(decoded.includes("card1.mcr"));
  assert.ok(decoded.includes("card2.mcr"));
  assert.ok(decoded.includes("quick_slot_0.b3s"));
});
