import assert from "node:assert/strict";
import { existsSync, readdirSync, readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";

import {
  createEnhancedWebAudioController,
  type AudioContextLike,
  type AudioWorkletNodeLike,
  type EnhancedWasmAudioExports,
} from "../../web/dist/audio_worklet.js";
import {
  AUDIO_WORKLET_PROCESSOR_NAME,
  ClickFreeWorkletCore,
  MAX_DRC_SKEW,
  MIN_COSINE_RAMP_MS,
  MIN_JITTER_PREBUFFER_MS,
  MIN_RING_CAPACITY_MS,
  SPSC_CTRL_READ,
  SharedSpscAudioRing,
  computeRingCapacityFrames,
  createSharedSpscRingBuffer,
  type WorkletControlMessage,
} from "../../web/dist/audio_worklet_processor.js";

const REPO_ROOT = dirname(dirname(dirname(fileURLToPath(import.meta.url))));
const WEB_DIR = join(REPO_ROOT, "web");

function makeConstStereo(frames: number, left: number, right: number): Float32Array {
  const out = new Float32Array(frames * 2);
  for (let i = 0; i < frames; i += 1) {
    out[i * 2] = left;
    out[i * 2 + 1] = right;
  }
  return out;
}

function renderFrames(
  core: ClickFreeWorkletCore,
  totalFrames: number,
  blockSize = 128,
): { left: Float32Array; right: Float32Array } {
  const left = new Float32Array(totalFrames);
  const right = new Float32Array(totalFrames);
  let offset = 0;
  while (offset < totalFrames) {
    const n = Math.min(blockSize, totalFrames - offset);
    const blkL = new Float32Array(n);
    const blkR = new Float32Array(n);
    core.processBlock(blkL, blkR);
    left.set(blkL, offset);
    right.set(blkR, offset);
    offset += n;
  }
  return { left, right };
}

function maxAdjacentDelta(samples: Float32Array): number {
  let maxDelta = 0;
  for (let i = 1; i < samples.length; i += 1) {
    const d = Math.abs((samples[i] ?? 0) - (samples[i - 1] ?? 0));
    if (d > maxDelta) maxDelta = d;
  }
  return maxDelta;
}

test("lock-free SharedArrayBuffer SPSC ring enforces power-of-two capacity, watermark, ramps, and strict SPSC overflow", () => {
  const sr = 48000;
  const cap = computeRingCapacityFrames(sr);
  assert.equal(cap & (cap - 1), 0, "ring capacity must be a power of two");
  assert.ok(cap >= Math.ceil((sr * MIN_RING_CAPACITY_MS) / 1000));

  const { buffer, capacityFrames } = createSharedSpscRingBuffer(cap);
  const producer = new SharedSpscAudioRing(buffer, capacityFrames);
  const consumer = new ClickFreeWorkletCore({
    sampleRate: sr,
    sharedRingBuffer: buffer,
    sharedCapacityFrames: capacityFrames,
  });

  assert.equal(consumer.usesSharedRing(), true);
  assert.ok(consumer.prebufferFrames >= Math.ceil((sr * MIN_JITTER_PREBUFFER_MS) / 1000));
  assert.ok(consumer.rampFrames >= Math.ceil((sr * MIN_COSINE_RAMP_MS) / 1000));

  // Below prebuffer watermark -> unprimed silence.
  producer.pushInterleaved(makeConstStereo(consumer.prebufferFrames - 1, 0.75, -0.5));
  const pre = renderFrames(consumer, 256);
  assert.equal(consumer.isPrimed(), false);
  assert.equal(pre.left.every((v) => v === 0), true);
  assert.equal(pre.right.every((v) => v === 0), true);

  // Crossing watermark primes with smooth half-cosine fade-in.
  producer.pushInterleaved(makeConstStereo(consumer.rampFrames * 6, 0.75, -0.5));
  const fade = renderFrames(consumer, consumer.rampFrames + 128);
  assert.equal(consumer.isPrimed(), true);
  assert.ok(Math.abs(fade.left[0] ?? 1) < 0.01);
  assert.ok(Math.abs((fade.left[consumer.rampFrames - 1] ?? 0) - 0.75) < 1e-4);
  assert.ok(Math.abs((fade.right[consumer.rampFrames - 1] ?? 0) + 0.5) < 1e-4);
  assert.ok(maxAdjacentDelta(fade.left) < 0.02);

  // Atomic pause -> smooth fade-out; resume -> smooth fade-in.
  producer.setPaused(true);
  const pauseOut = renderFrames(consumer, consumer.rampFrames + 128);
  assert.equal(pauseOut.left[pauseOut.left.length - 1], 0);
  assert.ok(maxAdjacentDelta(pauseOut.left) < 0.02);

  producer.setPaused(false);
  const resumeOut = renderFrames(consumer, consumer.rampFrames + 128);
  assert.ok(Math.abs((resumeOut.left[resumeOut.left.length - 1] ?? 0) - 0.75) < 1e-4);
  assert.ok(maxAdjacentDelta(resumeOut.left) < 0.02);

  // Atomic mute -> smooth fade-out; unmute -> smooth fade-in.
  producer.setMuted(true);
  const muteOut = renderFrames(consumer, consumer.rampFrames + 128);
  assert.equal(muteOut.left[muteOut.left.length - 1], 0);
  assert.ok(maxAdjacentDelta(muteOut.left) < 0.02);

  producer.setMuted(false);
  const unmuteOut = renderFrames(consumer, consumer.rampFrames + 128);
  assert.ok(Math.abs((unmuteOut.left[unmuteOut.left.length - 1] ?? 0) - 0.75) < 1e-4);
  assert.ok(maxAdjacentDelta(unmuteOut.left) < 0.02);

  // Atomic reset epoch -> consumer drains to write cursor and decays smoothly without race.
  producer.requestReset();
  const resetOut = renderFrames(consumer, consumer.rampFrames + 128);
  assert.equal(producer.getBufferedFrames(), 0);
  assert.equal(consumer.isPrimed(), false);
  assert.equal(resetOut.left[resetOut.left.length - 1], 0);
  assert.ok(maxAdjacentDelta(resetOut.left) < 0.02);

  // Strict SPSC overflow: pushing beyond capacity never mutates consumer READ cursor.
  const readBefore = Atomics.load(producer.ctrl, SPSC_CTRL_READ);
  const written = producer.pushInterleaved(makeConstStereo(capacityFrames + 512, 0.4, -0.4));
  assert.equal(written, capacityFrames);
  assert.equal(Atomics.load(producer.ctrl, SPSC_CTRL_READ), readBefore);
  assert.equal(producer.getOverflowDroppedFrames(), 512);
});

test("MessagePort fallback core enforces smooth >=5.8ms ramps across underrun and wraparound", () => {
  const sr = 48000;
  const core = new ClickFreeWorkletCore({ sampleRate: sr, rampMs: 6.0 });
  assert.equal(core.usesSharedRing(), false);
  const ramp = core.rampFrames;
  assert.ok(ramp >= 279);

  core.pushInterleaved(makeConstStereo(core.prebufferFrames + ramp * 2, 0.7, -0.4));
  const settled = renderFrames(core, ramp + 64);
  assert.ok(Math.abs((settled.left[settled.left.length - 1] ?? 0) - 0.7) < 1e-4);

  const remaining = core.getBufferedFrames();
  const underrunOut = renderFrames(core, remaining + ramp + 128);
  assert.equal(core.getUnderrunCount(), 1);
  assert.equal(core.isPrimed(), false);
  assert.ok(
    Math.abs((underrunOut.left[remaining] ?? 0) - (underrunOut.left[remaining - 1] ?? 0)) < 0.02,
    "underrun must decay smoothly from last output sample",
  );
  assert.equal(underrunOut.left[underrunOut.left.length - 1], 0);
  assert.ok(maxAdjacentDelta(underrunOut.left) < 0.02);

  // Wraparound overflow keeps most recent samples intact.
  const cap = core.capacityFrames;
  core.pushInterleaved(makeConstStereo(Math.floor(cap * 0.75), 0.15, 0.15));
  core.pushInterleaved(makeConstStereo(Math.floor(cap * 0.75), 0.85, -0.85));
  assert.equal(core.getBufferedFrames(), cap);
  assert.ok(core.getOverflowDroppedFrames() > 0);
  const wrapOut = renderFrames(core, cap);
  assert.ok(Math.abs((wrapOut.left[wrapOut.left.length - 1] ?? 0) - 0.85) < 1e-4);
  assert.ok(Math.abs((wrapOut.right[wrapOut.right.length - 1] ?? 0) + 0.85) < 1e-4);
});

test("DRC locks 60/120/144 Hz jittered producers within +/-0.5% with 0 underruns and 0 drops in SAB mode", () => {
  const sr = 48000;
  for (const rafHz of [60, 120, 144]) {
    const { buffer, capacityFrames } = createSharedSpscRingBuffer(
      computeRingCapacityFrames(sr, 120, 600),
    );
    const producer = new SharedSpscAudioRing(buffer, capacityFrames);
    const consumer = new ClickFreeWorkletCore({
      sampleRate: sr,
      prebufferMs: 120,
      capacityMs: 600,
      sharedRingBuffer: buffer,
      sharedCapacityFrames: capacityFrames,
    });
    producer.pushInterleaved(makeConstStereo(consumer.prebufferFrames, 0.35, -0.35));

    const totalOutFrames = sr * 10;
    const blockSize = 128;
    const consPeriod = blockSize / sr;
    const baseProdPeriod = 1 / rafHz;
    const framesPerTick = (sr * 1.0025) / rafHz;

    let consTime = 0;
    let prodTime = 0;
    let frameAccum = 0;
    let tickIdx = 0;
    const outL = new Float32Array(blockSize);
    const outR = new Float32Array(blockSize);

    for (let done = 0; done < totalOutFrames; done += blockSize) {
      consTime += consPeriod;
      while (prodTime <= consTime) {
        const jitterSec = ((tickIdx % 5) - 2) * 0.001;
        prodTime += Math.max(0.001, baseProdPeriod + jitterSec);
        tickIdx += 1;
        frameAccum += framesPerTick;
        const n = Math.floor(frameAccum);
        frameAccum -= n;
        if (n > 0) {
          producer.pushInterleaved(makeConstStereo(n, 0.35, -0.35));
        }
      }
      consumer.processBlock(outL, outR);
      const ratio = consumer.getDrcRatio();
      assert.ok(
        ratio >= 1 - MAX_DRC_SKEW - 1e-6 && ratio <= 1 + MAX_DRC_SKEW + 1e-6,
        `DRC ratio ${ratio} exceeded +/-${MAX_DRC_SKEW} at ${rafHz} Hz`,
      );
    }

    assert.equal(consumer.getUnderrunCount(), 0, `expected 0 underruns at ${rafHz} Hz`);
    assert.equal(consumer.getOverflowDroppedFrames(), 0, `expected 0 drops at ${rafHz} Hz`);
    assert.ok(
      consumer.getBufferedFrames() >= Math.floor(consumer.targetFillFrames * 0.4) &&
        consumer.getBufferedFrames() <= Math.ceil(consumer.targetFillFrames * 1.8),
      `fill ${consumer.getBufferedFrames()} drifted away from ${consumer.targetFillFrames} at ${rafHz} Hz`,
    );
  }
});

test("host controller bridges SharedArrayBuffer WASM memory cleanly in both SAB and MessagePort modes", async () => {
  // Headless / missing AudioContext degrades with zero throws.
  const headless = createEnhancedWebAudioController({ createContext: () => null });
  assert.equal(await headless.start(), false);
  assert.equal(headless.isReady(), false);
  assert.equal(headless.transportMode(), "none");
  assert.equal(headless.pumpPcm(() => makeConstStereo(128, 0.2, 0.2)), 0);
  headless.destroy();

  // Simulated Emscripten pthread memory (SharedArrayBuffer-backed HEAPF32).
  const wasmMemory = new SharedArrayBuffer(4096 * 4);
  const heapF32 = new Float32Array(wasmMemory);
  const scratchPtr = 256; // 64 floats offset
  let enabledRate = 0;

  const mockWasm: EnhancedWasmAudioExports = {
    HEAPF32: heapF32,
    HEAPU8: new Uint8Array(wasmMemory),
    _engine_web_audio_enable_worklet(rate: number) {
      enabledRate = rate;
      return 1;
    },
    _engine_web_audio_scratch_ptr() {
      return scratchPtr;
    },
    _engine_web_audio_ready_frames() {
      return 256;
    },
    _engine_web_audio_pull_f32(maxFrames: number) {
      const n = Math.min(256, maxFrames);
      const start = scratchPtr >>> 2;
      for (let i = 0; i < n; i += 1) {
        heapF32[start + i * 2] = 0.25;
        heapF32[start + i * 2 + 1] = -0.25;
      }
      return n;
    },
  };

  for (const allowShared of [true, false]) {
    let loadedUrl = "";
    let passedName = "";
    let closed = false;
    let state = "suspended";
    const posted: Array<{ msg: WorkletControlMessage; transfer?: Transferable[] }> = [];

    const noop = () => {};
    const mockCtx: AudioContextLike = {
      get state() {
        return state;
      },
      sampleRate: 48000,
      destination: {},
      audioWorklet: {
        addModule: async (url: string) => {
          loadedUrl = url;
        },
      },
      resume: async () => {
        state = "running";
      },
      close: async () => {
        closed = true;
      },
    };
    const mockNode: AudioWorkletNodeLike = {
      port: {
        postMessage(msg: WorkletControlMessage, transfer?: Transferable[]) {
          if (transfer) {
            for (const item of transfer) {
              assert.equal(
                item instanceof SharedArrayBuffer,
                false,
                "MessagePort fallback must never attempt to transfer a SharedArrayBuffer",
              );
            }
          }
          posted.push({ msg, transfer });
        },
      },
      connect: noop,
      disconnect: noop,
    };

    const ctrl = createEnhancedWebAudioController({
      sampleRate: 48000,
      sharedRingAllowed: allowShared,
      createContext: () => mockCtx,
      createNode: (_ctx, name) => {
        passedName = name;
        return mockNode;
      },
    });
    ctrl.bindModule(mockWasm);
    assert.equal(await ctrl.start(), true);
    assert.equal(ctrl.isRunning(), true);
    assert.equal(loadedUrl, "./audio_worklet_processor.js");
    assert.equal(passedName, AUDIO_WORKLET_PROCESSOR_NAME);
    assert.equal(enabledRate, 48000);
    assert.equal(ctrl.transportMode(), allowShared ? "shared-spsc" : "message-port");

    const pumped = ctrl.pumpFromModule(mockWasm);
    assert.equal(pumped, 256);
    if (allowShared) {
      assert.equal(ctrl.stats().bufferedFrames, 256);
      assert.equal(posted.length, 0, "SAB transport must push with zero MessagePort traffic");
    } else {
      const pcmMsg = posted.find((entry) => entry.msg.type === "pcm");
      assert.ok(pcmMsg && pcmMsg.msg.type === "pcm");
      assert.equal(pcmMsg.msg.samples.length, 512);
      assert.equal(pcmMsg.msg.samples[0], 0.25);
      assert.equal(pcmMsg.msg.samples[1], -0.25);
    }

    ctrl.setPaused(true);
    assert.equal(ctrl.pumpFromModule(mockWasm), 0, "must not pump while paused");
    ctrl.destroy();
    assert.equal(closed, true);
  }
});

test("manifest.webmanifest is valid PWA JSON referencing shipped PNG icons", () => {
  const manifestPath = join(WEB_DIR, "manifest.webmanifest");
  const raw = readFileSync(manifestPath, "utf8");
  const manifest = JSON.parse(raw) as {
    name: string;
    short_name: string;
    start_url: string;
    display: string;
    background_color: string;
    theme_color: string;
    icons: Array<{ src: string; sizes: string; type: string }>;
  };
  assert.equal(manifest.name, "Breath of Fire III Enhanced");
  assert.equal(manifest.short_name, "BOF3 Enhanced");
  assert.equal(manifest.start_url, "./");
  assert.equal(manifest.display, "standalone");
  assert.match(manifest.theme_color, /^#[0-9a-f]{6}$/i);
  assert.ok(manifest.icons.length >= 2);
  for (const icon of manifest.icons) {
    assert.equal(icon.type, "image/png");
    const base = icon.src.replace(/^\.\//, "");
    assert.equal(
      existsSync(join(REPO_ROOT, "steam", base)),
      true,
      `missing steam/${base} referenced by web/manifest.webmanifest`,
    );
  }
});

test("asserts ZERO legacy script processor node usages anywhere in web/*.ts", () => {
  const forbidden = [
    ["Script", "ProcessorNode"].join(""),
    ["create", "ScriptProcessor"].join(""),
  ];
  const tsFiles = readdirSync(WEB_DIR).filter((name) => name.endsWith(".ts"));
  assert.ok(tsFiles.length > 0);
  for (const file of tsFiles) {
    const content = readFileSync(join(WEB_DIR, file), "utf8");
    for (const token of forbidden) {
      assert.equal(
        content.includes(token),
        false,
        `forbidden legacy audio API "${token}" found in web/${file}`,
      );
    }
  }
});

test("resumes Safari/iOS interrupted AudioContext state cleanly", async () => {
  let state = "interrupted";
  let resumeCalls = 0;
  const noop = () => {};
  const mockCtx: AudioContextLike = {
    get state() {
      return state;
    },
    sampleRate: 48000,
    destination: {},
    audioWorklet: {
      addModule: async () => {},
    },
    resume: async () => {
      resumeCalls += 1;
      state = "running";
    },
    close: async () => {
      state = "closed";
    },
  };
  const mockNode: AudioWorkletNodeLike = {
    port: { postMessage: noop },
    connect: noop,
    disconnect: noop,
  };
  const ctrl = createEnhancedWebAudioController({
    sampleRate: 48000,
    sharedRingAllowed: true,
    createContext: () => mockCtx,
    createNode: () => mockNode,
  });
  assert.equal(await ctrl.start(), true);
  assert.equal(ctrl.isRunning(), true);
  assert.equal(resumeCalls, 1);

  state = "interrupted";
  assert.equal(await ctrl.resume(), true);
  assert.equal(ctrl.isRunning(), true);
  assert.equal(resumeCalls, 2);
  ctrl.destroy();
});
