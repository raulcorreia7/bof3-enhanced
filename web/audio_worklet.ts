// Host controller for the dedicated off-main-thread Web AudioWorklet PCM stream.
// Uses a zero-copy lock-free SharedArrayBuffer SPSC ring when cross-origin isolated, falling back
// cleanly to transferable MessagePort chunks otherwise and degrading silently when headless.

import {
  AUDIO_WORKLET_PROCESSOR_NAME,
  DEFAULT_COSINE_RAMP_MS,
  DEFAULT_JITTER_PREBUFFER_MS,
  DEFAULT_RING_CAPACITY_MS,
  SharedSpscAudioRing,
  computeRingCapacityFrames,
  createSharedSpscRingBuffer,
  type WorkletControlMessage,
  type WorkletCoreConfig,
} from "./audio_worklet_processor.js";

export type WorkletTransportMode = "shared-spsc" | "message-port" | "none";

export interface AudioWorkletPortLike {
  postMessage(message: WorkletControlMessage, transfer?: Transferable[]): void;
}

export interface AudioWorkletNodeLike {
  readonly port: AudioWorkletPortLike;
  connect(destination: unknown): void;
  disconnect(): void;
}

export interface AudioContextLike {
  readonly state: string;
  readonly sampleRate: number;
  readonly destination: unknown;
  readonly audioWorklet?: {
    addModule(moduleUrl: string): Promise<void>;
  };
  resume(): Promise<void>;
  suspend?(): Promise<void>;
  close(): Promise<void>;
}

export interface EnhancedWasmAudioExports {
  HEAPU8?: Uint8Array;
  HEAPF32?: Float32Array;
  _engine_web_audio_enable_worklet?(sampleRate: number): number;
  _engine_web_audio_worklet_active?(): number;
  _engine_web_audio_sample_rate?(): number;
  _engine_web_audio_scratch_ptr?(): number;
  _engine_web_audio_ready_frames?(): number;
  _engine_web_audio_pull_f32?(maxFrames: number): number;
}

export interface EnhancedWebAudioStats {
  readonly transport: WorkletTransportMode;
  readonly sampleRate: number;
  readonly capacityFrames: number;
  readonly prebufferFrames: number;
  readonly bufferedFrames: number;
  readonly underruns: number;
  readonly overflowDrops: number;
  readonly drcRatio: number;
}

export interface EnhancedWebAudioOptions {
  sampleRate?: number;
  processorUrl?: string;
  prebufferMs?: number;
  capacityMs?: number;
  rampMs?: number;
  maxDrainFramesPerTick?: number;
  preferSharedRing?: boolean;
  sharedRingAllowed?: boolean;
  onSampleRateReady?: (sampleRate: number) => void;
  createContext?: (sampleRate: number) => AudioContextLike | null;
  createNode?: (
    ctx: AudioContextLike,
    name: string,
    options: {
      numberOfInputs: number;
      numberOfOutputs: number;
      outputChannelCount: number[];
      processorOptions: WorkletCoreConfig;
    },
  ) => AudioWorkletNodeLike;
}

export interface EnhancedWebAudioController {
  start(): Promise<boolean>;
  resume(): Promise<boolean>;
  setPaused(paused: boolean): void;
  setMuted(muted: boolean): void;
  reset(): void;
  bindModule(module: EnhancedWasmAudioExports | null): boolean;
  pumpPcm(drainFn: (maxFrames: number) => Float32Array | null): number;
  pumpFromModule(module: EnhancedWasmAudioExports): number;
  destroy(): void;
  isReady(): boolean;
  isRunning(): boolean;
  isPaused(): boolean;
  isMuted(): boolean;
  sampleRate(): number;
  transportMode(): WorkletTransportMode;
  stats(): EnhancedWebAudioStats;
}

type AudioContextCtor = new (options?: { sampleRate?: number }) => AudioContextLike;
type AudioWorkletNodeCtor = new (
  ctx: AudioContextLike,
  name: string,
  options?: unknown,
) => AudioWorkletNodeLike;

function isAudioContextPaused(ctx: AudioContextLike | null): boolean {
  return Boolean(ctx && (ctx.state === "suspended" || ctx.state === "interrupted"));
}

function defaultCreateAudioContext(sampleRate: number): AudioContextLike | null {
  const g = globalThis as unknown as {
    AudioContext?: AudioContextCtor;
    webkitAudioContext?: AudioContextCtor;
  };
  const Ctor = g.AudioContext ?? g.webkitAudioContext;
  if (typeof Ctor !== "function") return null;
  try {
    return new Ctor({ sampleRate });
  } catch {
    try {
      return new Ctor();
    } catch {
      return null;
    }
  }
}

function defaultCreateWorkletNode(
  ctx: AudioContextLike,
  name: string,
  options: unknown,
): AudioWorkletNodeLike | null {
  const g = globalThis as unknown as { AudioWorkletNode?: AudioWorkletNodeCtor };
  if (typeof g.AudioWorkletNode !== "function") return null;
  return new g.AudioWorkletNode(ctx, name, options);
}

function canUseSharedArrayBuffer(explicitAllowed?: boolean): boolean {
  if (typeof SharedArrayBuffer !== "function") return false;
  if (explicitAllowed !== undefined) return explicitAllowed;
  const g = globalThis as unknown as { crossOriginIsolated?: boolean };
  return Boolean(g.crossOriginIsolated);
}

function toTransferableFloat32(samples: Float32Array): Float32Array {
  // WASM pthread builds back HEAPF32/HEAPU8 with a SharedArrayBuffer, which cannot be
  // transferred across MessagePort. Copy into a dedicated non-shared buffer only for fallback.
  if (
    typeof ArrayBuffer !== "undefined" &&
    samples.buffer instanceof ArrayBuffer &&
    samples.byteOffset === 0 &&
    samples.byteLength === samples.buffer.byteLength
  ) {
    return samples;
  }
  const copy = new Float32Array(samples.length);
  copy.set(samples);
  return copy;
}

function readWasmFloatView(
  module: EnhancedWasmAudioExports,
  ptr: number,
  floatCount: number,
): Float32Array | null {
  if (ptr <= 0 || floatCount <= 0) return null;
  if (module.HEAPF32) {
    const start = ptr >>> 2;
    return module.HEAPF32.subarray(start, start + floatCount);
  }
  if (module.HEAPU8) {
    return new Float32Array(module.HEAPU8.buffer, ptr, floatCount);
  }
  return null;
}

class EnhancedWebAudioControllerImpl implements EnhancedWebAudioController {
  private readonly options: EnhancedWebAudioOptions;
  private readonly targetRate: number;
  private readonly processorUrl: string;
  private readonly prebufferMs: number;
  private readonly capacityMs: number;
  private readonly rampMs: number;
  private readonly maxDrainFrames: number;
  private readonly preferSharedRing: boolean;

  private ctx: AudioContextLike | null = null;
  private node: AudioWorkletNodeLike | null = null;
  private sharedRing: SharedSpscAudioRing | null = null;
  private boundModule: EnhancedWasmAudioExports | null = null;
  private transport: WorkletTransportMode = "none";
  private initPromise: Promise<boolean> | null = null;
  private activeSampleRate: number;
  private activeCapacityFrames: number;
  private activePrebufferFrames: number;
  private ready = false;
  private destroyed = false;
  private paused = false;
  private muted = false;

  constructor(options: EnhancedWebAudioOptions) {
    this.options = options;
    this.targetRate = Math.max(8000, Math.floor(options.sampleRate ?? 48000));
    this.processorUrl = options.processorUrl ?? "./audio_worklet_processor.js";
    this.prebufferMs = options.prebufferMs ?? DEFAULT_JITTER_PREBUFFER_MS;
    this.capacityMs = options.capacityMs ?? DEFAULT_RING_CAPACITY_MS;
    this.rampMs = options.rampMs ?? DEFAULT_COSINE_RAMP_MS;
    this.maxDrainFrames = Math.max(256, Math.floor(options.maxDrainFramesPerTick ?? 4096));
    this.preferSharedRing = options.preferSharedRing ?? true;
    this.activeSampleRate = this.targetRate;
    this.activeCapacityFrames = computeRingCapacityFrames(
      this.targetRate,
      this.prebufferMs,
      this.capacityMs,
    );
    this.activePrebufferFrames = Math.ceil((this.targetRate * this.prebufferMs) / 1000);
  }

  start(): Promise<boolean> {
    if (this.destroyed) return Promise.resolve(false);
    if (!this.initPromise) {
      this.initPromise = this.initialize().then((ok) => {
        if (!ok) this.initPromise = null;
        return ok;
      });
    }
    return this.initPromise;
  }

  async resume(): Promise<boolean> {
    if (this.destroyed) return false;
    if (!this.ready) return this.start();
    if (isAudioContextPaused(this.ctx)) {
      try {
        await this.ctx!.resume();
      } catch {
        return false;
      }
    }
    return Boolean(this.ctx && this.ctx.state === "running");
  }

  setPaused(nextPaused: boolean): void {
    this.paused = nextPaused;
    this.syncControl({ type: "pause", paused: nextPaused });
    if (!nextPaused && isAudioContextPaused(this.ctx)) {
      void this.ctx!.resume().catch(() => undefined);
    }
  }

  setMuted(nextMuted: boolean): void {
    this.muted = nextMuted;
    this.syncControl({ type: "mute", muted: nextMuted });
  }

  reset(): void {
    this.syncControl({ type: "reset" });
  }

  bindModule(module: EnhancedWasmAudioExports | null): boolean {
    this.boundModule = module;
    return this.enableModuleWorklet(module);
  }

  pumpPcm(drainFn: (maxFrames: number) => Float32Array | null): number {
    const limit = this.computeDrainLimit();
    if (limit <= 0) return 0;
    const samples = drainFn(limit);
    if (!samples || samples.length < 2) return 0;
    return this.deliverInterleaved(samples, Math.floor(samples.length / 2));
  }

  pumpFromModule(module: EnhancedWasmAudioExports): number {
    const freeLimit = this.computeDrainLimit();
    if (
      freeLimit <= 0 ||
      typeof module._engine_web_audio_scratch_ptr !== "function" ||
      typeof module._engine_web_audio_pull_f32 !== "function"
    ) {
      return 0;
    }
    const readyFrames =
      typeof module._engine_web_audio_ready_frames === "function"
        ? module._engine_web_audio_ready_frames()
        : freeLimit;
    const requested = Math.min(freeLimit, Math.max(0, readyFrames | 0));
    if (requested <= 0) return 0;

    const pulled = module._engine_web_audio_pull_f32(requested) >>> 0;
    if (pulled === 0) return 0;
    const ptr = module._engine_web_audio_scratch_ptr() >>> 0;
    const view = readWasmFloatView(module, ptr, pulled * 2);
    return view ? this.deliverInterleaved(view, pulled) : 0;
  }

  destroy(): void {
    if (this.destroyed) return;
    this.destroyed = true;
    this.ready = false;
    this.initPromise = null;
    this.boundModule = null;
    this.sharedRing?.requestReset();
    this.sharedRing = null;
    this.transport = "none";
    const activeNode = this.node;
    this.node = null;
    if (activeNode) {
      try {
        activeNode.port.postMessage({ type: "reset" });
        activeNode.disconnect();
      } catch {
        // Teardown may race with context closure.
      }
    }
    const activeCtx = this.ctx;
    this.ctx = null;
    if (activeCtx) {
      void activeCtx.close().catch(() => undefined);
    }
  }

  isReady(): boolean {
    return this.ready && !this.destroyed;
  }

  isRunning(): boolean {
    return this.isReady() && Boolean(this.ctx && this.ctx.state === "running");
  }

  isPaused(): boolean {
    return this.paused;
  }

  isMuted(): boolean {
    return this.muted;
  }

  sampleRate(): number {
    return this.activeSampleRate;
  }

  transportMode(): WorkletTransportMode {
    return this.transport;
  }

  stats(): EnhancedWebAudioStats {
    return {
      transport: this.transport,
      sampleRate: this.activeSampleRate,
      capacityFrames: this.activeCapacityFrames,
      prebufferFrames: this.activePrebufferFrames,
      bufferedFrames: this.sharedRing ? this.sharedRing.getBufferedFrames() : 0,
      underruns: this.sharedRing ? this.sharedRing.getUnderrunCount() : 0,
      overflowDrops: this.sharedRing ? this.sharedRing.getOverflowDroppedFrames() : 0,
      drcRatio: this.sharedRing ? this.sharedRing.getDrcRatio() : 1,
    };
  }

  private computeDrainLimit(): number {
    if (!this.ready || !this.node || this.destroyed || this.paused) return 0;
    return this.sharedRing
      ? Math.min(this.maxDrainFrames, this.sharedRing.getFreeFrames())
      : this.maxDrainFrames;
  }

  private deliverInterleaved(samples: Float32Array, frameCount: number): number {
    if (this.sharedRing) {
      return this.sharedRing.pushInterleaved(samples, frameCount);
    }
    if (!this.node) return 0;
    const transferable = toTransferableFloat32(samples);
    try {
      this.node.port.postMessage({ type: "pcm", samples: transferable }, [transferable.buffer]);
      return frameCount;
    } catch {
      return 0;
    }
  }

  private syncControl(msg: Exclude<WorkletControlMessage, { type: "pcm" }>): void {
    if (this.sharedRing) {
      if (msg.type === "pause") this.sharedRing.setPaused(msg.paused);
      else if (msg.type === "mute") this.sharedRing.setMuted(msg.muted);
      else this.sharedRing.requestReset();
      return;
    }
    if (!this.node || this.destroyed) return;
    try {
      this.node.port.postMessage(msg);
    } catch {
      // Port may already be detached on teardown.
    }
  }

  private enableModuleWorklet(module: EnhancedWasmAudioExports | null): boolean {
    if (!this.ready || !module || typeof module._engine_web_audio_enable_worklet !== "function") {
      return false;
    }
    return module._engine_web_audio_enable_worklet(this.activeSampleRate) !== 0;
  }

  private async initialize(): Promise<boolean> {
    if (this.destroyed) return false;
    if (this.ready && this.ctx && this.node) return this.resume();

    const createCtx = this.options.createContext ?? defaultCreateAudioContext;
    const audioCtx = createCtx(this.targetRate);
    if (
      !audioCtx ||
      !audioCtx.audioWorklet ||
      typeof audioCtx.audioWorklet.addModule !== "function"
    ) {
      return false;
    }

    try {
      await audioCtx.audioWorklet.addModule(this.processorUrl);
      if (this.destroyed) {
        await audioCtx.close().catch(() => undefined);
        return false;
      }

      const actualSampleRate = Math.max(8000, Math.floor(audioCtx.sampleRate || this.targetRate));
      const capacityFrames = computeRingCapacityFrames(
        actualSampleRate,
        this.prebufferMs,
        this.capacityMs,
      );
      const prebufferFrames = Math.ceil((actualSampleRate * this.prebufferMs) / 1000);
      const processorOptions: WorkletCoreConfig = {
        sampleRate: actualSampleRate,
        prebufferMs: this.prebufferMs,
        capacityMs: this.capacityMs,
        rampMs: this.rampMs,
      };
      let ring: SharedSpscAudioRing | null = null;
      if (this.preferSharedRing && canUseSharedArrayBuffer(this.options.sharedRingAllowed)) {
        const alloc = createSharedSpscRingBuffer(capacityFrames);
        ring = new SharedSpscAudioRing(alloc.buffer, alloc.capacityFrames);
        processorOptions.sharedRingBuffer = alloc.buffer;
        processorOptions.sharedCapacityFrames = alloc.capacityFrames;
      }

      const nodeOptions = {
        numberOfInputs: 0,
        numberOfOutputs: 1,
        outputChannelCount: [2],
        processorOptions,
      };
      const createdNode = this.options.createNode
        ? this.options.createNode(audioCtx, AUDIO_WORKLET_PROCESSOR_NAME, nodeOptions)
        : defaultCreateWorkletNode(audioCtx, AUDIO_WORKLET_PROCESSOR_NAME, nodeOptions);
      if (!createdNode) {
        await audioCtx.close().catch(() => undefined);
        return false;
      }

      createdNode.connect(audioCtx.destination);
      this.ctx = audioCtx;
      this.node = createdNode;
      this.sharedRing = ring;
      this.transport = ring ? "shared-spsc" : "message-port";
      this.activeSampleRate = actualSampleRate;
      this.activeCapacityFrames = ring ? ring.capacityFrames : capacityFrames;
      this.activePrebufferFrames = prebufferFrames;
      this.ready = true;

      this.syncControl({ type: "pause", paused: this.paused });
      this.syncControl({ type: "mute", muted: this.muted });
      this.options.onSampleRateReady?.(actualSampleRate);
      this.enableModuleWorklet(this.boundModule);
      if (isAudioContextPaused(audioCtx)) {
        await audioCtx.resume().catch(() => undefined);
      }
      return true;
    } catch {
      await audioCtx.close().catch(() => undefined);
      return false;
    }
  }
}

export function createEnhancedWebAudioController(
  options: EnhancedWebAudioOptions = {},
): EnhancedWebAudioController {
  return new EnhancedWebAudioControllerImpl(options);
}
