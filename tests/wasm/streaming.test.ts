import assert from "node:assert/strict";
import { test } from "node:test";
import { BlockCache, blockSize as B, fromPort, local, remote } from "../../web/dist/streaming_disc.js";
import {
  bridge,
  launchOptions,
  mountInputs,
  preview,
  type Runtime,
  validateInputs,
} from "../../web/dist/studio.js";
import { resolveDiscMount } from "../../web/dist/archive_extractor.js";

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
