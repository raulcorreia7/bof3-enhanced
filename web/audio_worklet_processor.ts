// Dedicated off-main-thread AudioWorkletProcessor with a lock-free SharedArrayBuffer SPSC ring
// (falling back to a pre-allocated local ring when crossOriginIsolated/SharedArrayBuffer is absent).
// Enforces >=120 ms jitter prebuffer, >=500 ms ring capacity, >=5.8 ms half-cosine fade ramps across
// start/pause/resume/mute/unmute/reset/underrun, smooth +/-0.5% PI DRC, and zero audio-thread allocs.

export const AUDIO_WORKLET_PROCESSOR_NAME = "bof3-enhanced-pcm-processor";
export const MIN_COSINE_RAMP_MS = 5.8;
export const DEFAULT_COSINE_RAMP_MS = 6.0;
export const MIN_JITTER_PREBUFFER_MS = 120;
export const DEFAULT_JITTER_PREBUFFER_MS = 120;
export const MIN_RING_CAPACITY_MS = 500;
export const DEFAULT_RING_CAPACITY_MS = 600;
export const MAX_DRC_SKEW = 0.005;

// 64-byte cache-line aligned control header followed by interleaved stereo Float32Array samples.
export const SPSC_HEADER_BYTES = 64;
export const SPSC_CTRL_WRITE = 0;
export const SPSC_CTRL_READ = 1;
export const SPSC_CTRL_PAUSED = 2;
export const SPSC_CTRL_MUTED = 3;
export const SPSC_CTRL_RESET_EPOCH = 4;
export const SPSC_CTRL_UNDERRUNS = 5;
export const SPSC_CTRL_OVERFLOW_DROPS = 6;
export const SPSC_CTRL_DRC_PPM = 7;

export interface WorkletCoreConfig {
  sampleRate?: number;
  prebufferMs?: number;
  capacityMs?: number;
  rampMs?: number;
  sharedRingBuffer?: SharedArrayBuffer;
  sharedCapacityFrames?: number;
}

export type WorkletControlMessage =
  | { type: "pcm"; samples: Float32Array }
  | { type: "pause"; paused: boolean }
  | { type: "mute"; muted: boolean }
  | { type: "reset" };

export function nextPowerOfTwo(value: number): number {
  let n = Math.max(256, Math.ceil(value));
  n -= 1;
  n |= n >>> 1;
  n |= n >>> 2;
  n |= n >>> 4;
  n |= n >>> 8;
  n |= n >>> 16;
  return (n + 1) >>> 0;
}

export function computeHalfCosineFadeIn(t: number): number {
  const clamped = t <= 0 ? 0 : t >= 1 ? 1 : t;
  return 0.5 * (1 - Math.cos(Math.PI * clamped));
}

export function computeHalfCosineFadeOut(t: number): number {
  return computeHalfCosineFadeIn(1 - t);
}

export function computeRampFrames(sampleRateHz: number, rampMs = DEFAULT_COSINE_RAMP_MS): number {
  const sr = Math.max(1, Math.floor(sampleRateHz));
  const clampedMs = Math.max(MIN_COSINE_RAMP_MS, rampMs);
  return Math.max(1, Math.ceil((sr * clampedMs) / 1000));
}

export function computeRingCapacityFrames(
  sampleRateHz: number,
  prebufferMs = DEFAULT_JITTER_PREBUFFER_MS,
  capacityMs = DEFAULT_RING_CAPACITY_MS,
): number {
  const sr = Math.max(8000, Math.floor(sampleRateHz));
  const effPre = Math.max(MIN_JITTER_PREBUFFER_MS, prebufferMs);
  const effCap = Math.max(MIN_RING_CAPACITY_MS, capacityMs, effPre * 2);
  return nextPowerOfTwo(Math.ceil((sr * effCap) / 1000));
}

export function createSharedSpscRingBuffer(capacityFrames: number): {
  buffer: SharedArrayBuffer;
  capacityFrames: number;
} {
  const cap = nextPowerOfTwo(capacityFrames);
  const totalBytes = SPSC_HEADER_BYTES + cap * 2 * Float32Array.BYTES_PER_ELEMENT;
  const buffer = new SharedArrayBuffer(totalBytes);
  const ctrl = new Int32Array(buffer, 0, SPSC_HEADER_BYTES / Int32Array.BYTES_PER_ELEMENT);
  Atomics.store(ctrl, SPSC_CTRL_DRC_PPM, 1_000_000);
  return { buffer, capacityFrames: cap };
}

/**
 * Lock-free Single-Producer Single-Consumer stereo Float32 ring backed by a SharedArrayBuffer.
 * Producer exclusively updates WRITE; consumer exclusively updates READ.
 */
export class SharedSpscAudioRing {
  readonly buffer: SharedArrayBuffer;
  readonly capacityFrames: number;
  readonly mask: number;
  readonly ctrl: Int32Array;
  readonly samples: Float32Array;

  constructor(buffer: SharedArrayBuffer, capacityFrames: number) {
    if ((capacityFrames & (capacityFrames - 1)) !== 0 || capacityFrames < 256) {
      throw new RangeError(`capacityFrames must be a power of two >= 256, got ${capacityFrames}`);
    }
    const requiredBytes = SPSC_HEADER_BYTES + capacityFrames * 2 * Float32Array.BYTES_PER_ELEMENT;
    if (buffer.byteLength < requiredBytes) {
      throw new RangeError(`SharedArrayBuffer too small: ${buffer.byteLength} < ${requiredBytes}`);
    }
    this.buffer = buffer;
    this.capacityFrames = capacityFrames;
    this.mask = capacityFrames - 1;
    this.ctrl = new Int32Array(buffer, 0, SPSC_HEADER_BYTES / Int32Array.BYTES_PER_ELEMENT);
    this.samples = new Float32Array(buffer, SPSC_HEADER_BYTES, capacityFrames * 2);
  }

  getBufferedFrames(): number {
    const w = Atomics.load(this.ctrl, SPSC_CTRL_WRITE) >>> 0;
    const r = Atomics.load(this.ctrl, SPSC_CTRL_READ) >>> 0;
    return (w - r) >>> 0;
  }

  getFreeFrames(): number {
    const buffered = this.getBufferedFrames();
    return buffered >= this.capacityFrames ? 0 : this.capacityFrames - buffered;
  }

  /** Producer-only wait-free interleaved stereo push; never mutates consumer READ cursor. */
  pushInterleaved(interleaved: Float32Array, frameCount?: number): number {
    const totalFrames =
      frameCount !== undefined
        ? Math.min(Math.floor(frameCount), Math.floor(interleaved.length / 2))
        : Math.floor(interleaved.length / 2);
    if (totalFrames <= 0) return 0;

    const w = Atomics.load(this.ctrl, SPSC_CTRL_WRITE) >>> 0;
    const r = Atomics.load(this.ctrl, SPSC_CTRL_READ) >>> 0;
    const avail = (w - r) >>> 0;
    const free = avail >= this.capacityFrames ? 0 : this.capacityFrames - avail;
    const toWrite = Math.min(totalFrames, free);
    const dropped = totalFrames - toWrite;
    if (dropped > 0) {
      Atomics.add(this.ctrl, SPSC_CTRL_OVERFLOW_DROPS, dropped);
    }
    if (toWrite === 0) return 0;

    // Copy the newest toWrite frames if the incoming chunk exceeded free headroom.
    const srcStartFrame = dropped;
    const dstStart = w & this.mask;
    const firstChunk = Math.min(toWrite, this.capacityFrames - dstStart);
    const firstSrcOffset = srcStartFrame * 2;
    this.samples.set(
      interleaved.subarray(firstSrcOffset, firstSrcOffset + firstChunk * 2),
      dstStart * 2,
    );
    const secondChunk = toWrite - firstChunk;
    if (secondChunk > 0) {
      const secondSrcOffset = (srcStartFrame + firstChunk) * 2;
      this.samples.set(
        interleaved.subarray(secondSrcOffset, secondSrcOffset + secondChunk * 2),
        0,
      );
    }

    Atomics.store(this.ctrl, SPSC_CTRL_WRITE, (w + toWrite) | 0);
    return toWrite;
  }

  setPaused(paused: boolean): void {
    Atomics.store(this.ctrl, SPSC_CTRL_PAUSED, paused ? 1 : 0);
  }

  setMuted(muted: boolean): void {
    Atomics.store(this.ctrl, SPSC_CTRL_MUTED, muted ? 1 : 0);
  }

  requestReset(): void {
    Atomics.add(this.ctrl, SPSC_CTRL_RESET_EPOCH, 1);
  }

  getUnderrunCount(): number {
    return Atomics.load(this.ctrl, SPSC_CTRL_UNDERRUNS) >>> 0;
  }

  getOverflowDroppedFrames(): number {
    return Atomics.load(this.ctrl, SPSC_CTRL_OVERFLOW_DROPS) >>> 0;
  }

  getDrcRatio(): number {
    const ppm = Atomics.load(this.ctrl, SPSC_CTRL_DRC_PPM);
    return ppm > 0 ? ppm / 1_000_000 : 1;
  }
}

class DrcRateTracker {
  private readonly sampleRate: number;
  private readonly targetFillFrames: number;
  private emaAvail: number;
  private integral = 0;
  private skew = 0;
  private ratio = 1;
  private active = false;

  constructor(sampleRate: number, targetFillFrames: number) {
    this.sampleRate = sampleRate;
    this.targetFillFrames = Math.max(1, targetFillFrames);
    this.emaAvail = this.targetFillFrames;
  }

  getRatio(): number {
    return this.ratio;
  }

  noteActivity(): void {
    this.active = true;
  }

  reset(initialFill = this.targetFillFrames): void {
    this.emaAvail = initialFill;
    this.integral = 0;
    this.skew = 0;
    this.ratio = 1;
    this.active = false;
  }

  update(bufferedFrames: number, blockFrames: number): number {
    if (!this.active || blockFrames <= 0) return this.ratio;
    const dt = blockFrames / this.sampleRate;
    const alpha = 1 - Math.exp(-dt / 0.35);
    this.emaAvail += alpha * (bufferedFrames - this.emaAvail);
    const err = (this.emaAvail - this.targetFillFrames) / this.targetFillFrames;
    this.integral = Math.max(-MAX_DRC_SKEW, Math.min(MAX_DRC_SKEW, this.integral + err * 0.004 * dt));
    const desired = Math.max(-MAX_DRC_SKEW, Math.min(MAX_DRC_SKEW, 0.006 * err + this.integral));
    const maxDelta = 0.02 * dt;
    this.skew = Math.max(this.skew - maxDelta, Math.min(this.skew + maxDelta, desired));
    this.ratio = 1 + this.skew;
    return this.ratio;
  }
}

export class ClickFreeWorkletCore {
  readonly sampleRate: number;
  readonly capacityFrames: number;
  readonly prebufferFrames: number;
  readonly targetFillFrames: number;
  readonly rampFrames: number;

  private readonly sharedRing: SharedSpscAudioRing | null;
  private readonly localRing: Float32Array;
  private readonly localMask: number;
  private readonly drc: DrcRateTracker;

  // Local fallback ring indices (unsigned 32-bit monotonic counters).
  private localWrite = 0;
  private localRead = 0;
  private seenResetEpoch = 0;
  private lastSharedWrite = 0;

  private primed = false;
  private paused = false;
  private muted = false;

  private readFrac = 0;
  private prevL = 0;
  private prevR = 0;
  private currL = 0;
  private currR = 0;
  private haveSample = false;

  private currentGain = 0;
  private startGain = 0;
  private targetGain = 0;
  private rampPos = 0;
  private ramping = false;

  private decayActive = false;
  private decayPos = 0;
  private decayLeft = 0;
  private decayRight = 0;
  private lastLeft = 0;
  private lastRight = 0;

  private underrunCount = 0;
  private overflowDroppedFrames = 0;

  constructor(config: WorkletCoreConfig = {}) {
    this.sampleRate = Math.max(8000, Math.floor(config.sampleRate ?? 48000));
    const prebufferMs = Math.max(
      MIN_JITTER_PREBUFFER_MS,
      config.prebufferMs ?? DEFAULT_JITTER_PREBUFFER_MS,
    );
    const capacityMs = Math.max(
      MIN_RING_CAPACITY_MS,
      config.capacityMs ?? DEFAULT_RING_CAPACITY_MS,
      prebufferMs * 2,
    );
    this.prebufferFrames = Math.ceil((this.sampleRate * prebufferMs) / 1000);
    this.targetFillFrames = this.prebufferFrames;
    this.rampFrames = computeRampFrames(this.sampleRate, config.rampMs ?? DEFAULT_COSINE_RAMP_MS);

    if (config.sharedRingBuffer && config.sharedCapacityFrames) {
      this.sharedRing = new SharedSpscAudioRing(
        config.sharedRingBuffer,
        config.sharedCapacityFrames,
      );
      this.capacityFrames = this.sharedRing.capacityFrames;
      this.localRing = new Float32Array(0);
      this.localMask = this.sharedRing.mask;
      this.seenResetEpoch = Atomics.load(this.sharedRing.ctrl, SPSC_CTRL_RESET_EPOCH) >>> 0;
      this.lastSharedWrite = Atomics.load(this.sharedRing.ctrl, SPSC_CTRL_WRITE) >>> 0;
    } else {
      this.sharedRing = null;
      this.capacityFrames = computeRingCapacityFrames(this.sampleRate, prebufferMs, capacityMs);
      this.localRing = new Float32Array(this.capacityFrames * 2);
      this.localMask = this.capacityFrames - 1;
    }
    this.drc = new DrcRateTracker(this.sampleRate, this.targetFillFrames);
  }

  usesSharedRing(): boolean {
    return this.sharedRing !== null;
  }

  getBufferedFrames(): number {
    if (this.sharedRing) return this.sharedRing.getBufferedFrames();
    return (this.localWrite - this.localRead) >>> 0;
  }

  isPrimed(): boolean {
    return this.primed;
  }

  getDrcRatio(): number {
    return this.drc.getRatio();
  }

  getUnderrunCount(): number {
    return this.sharedRing ? this.sharedRing.getUnderrunCount() : this.underrunCount;
  }

  getOverflowDroppedFrames(): number {
    return this.sharedRing ? this.sharedRing.getOverflowDroppedFrames() : this.overflowDroppedFrames;
  }

  getCurrentGain(): number {
    return this.currentGain;
  }

  pushInterleaved(samples: Float32Array): number {
    if (this.sharedRing) {
      return this.sharedRing.pushInterleaved(samples);
    }
    const frames = Math.floor(samples.length / 2);
    if (frames <= 0) return 0;

    let buffered = (this.localWrite - this.localRead) >>> 0;
    let startFrame = 0;
    if (frames >= this.capacityFrames) {
      const skipped = frames - this.capacityFrames + buffered;
      this.overflowDroppedFrames += skipped;
      startFrame = frames - this.capacityFrames;
      this.localRead = 0;
      this.localWrite = 0;
      buffered = 0;
    } else if (buffered + frames > this.capacityFrames) {
      const drop = buffered + frames - this.capacityFrames;
      this.localRead = (this.localRead + drop) >>> 0;
      this.overflowDroppedFrames += drop;
    }

    const toWrite = frames - startFrame;
    const dstStart = this.localWrite & this.localMask;
    const firstChunk = Math.min(toWrite, this.capacityFrames - dstStart);
    this.localRing.set(samples.subarray(startFrame * 2, (startFrame + firstChunk) * 2), dstStart * 2);
    const secondChunk = toWrite - firstChunk;
    if (secondChunk > 0) {
      this.localRing.set(
        samples.subarray((startFrame + firstChunk) * 2, (startFrame + toWrite) * 2),
        0,
      );
    }
    this.localWrite = (this.localWrite + toWrite) >>> 0;
    if (this.primed) this.drc.noteActivity();
    return toWrite;
  }

  setPaused(paused: boolean): void {
    if (this.paused === paused) return;
    this.paused = paused;
    this.updateGainTarget();
  }

  setMuted(muted: boolean): void {
    if (this.muted === muted) return;
    this.muted = muted;
    this.updateGainTarget();
  }

  reset(): void {
    if (!this.sharedRing) {
      this.localRead = 0;
      this.localWrite = 0;
    }
    this.resetConsumerState();
  }

  handleMessage(msg: WorkletControlMessage): void {
    if (msg.type === "pcm") {
      this.pushInterleaved(msg.samples);
    } else if (msg.type === "pause") {
      this.setPaused(msg.paused);
    } else if (msg.type === "mute") {
      this.setMuted(msg.muted);
    } else if (msg.type === "reset") {
      this.reset();
    }
  }

  /**
   * Real-time audio render callback: strictly zero heap allocation and at most
   * one atomic READ store per render quantum in SharedArrayBuffer mode.
   */
  processBlock(outLeft: Float32Array, outRight: Float32Array): void {
    const frames = Math.min(outLeft.length, outRight.length);
    if (frames <= 0) return;

    const ring = this.sharedRing;
    let ringWrite = this.localWrite;
    let ringRead = this.localRead;
    let ringSamples = this.localRing;

    if (ring) {
      ringSamples = ring.samples;
      ringWrite = Atomics.load(ring.ctrl, SPSC_CTRL_WRITE) >>> 0;
      ringRead = Atomics.load(ring.ctrl, SPSC_CTRL_READ) >>> 0;

      const pausedFlag = Atomics.load(ring.ctrl, SPSC_CTRL_PAUSED) !== 0;
      const mutedFlag = Atomics.load(ring.ctrl, SPSC_CTRL_MUTED) !== 0;
      this.setPaused(pausedFlag);
      this.setMuted(mutedFlag);

      const resetEpoch = Atomics.load(ring.ctrl, SPSC_CTRL_RESET_EPOCH) >>> 0;
      if (resetEpoch !== this.seenResetEpoch) {
        this.seenResetEpoch = resetEpoch;
        ringRead = ringWrite;
        this.resetConsumerState();
      }
      if (this.primed && ringWrite !== this.lastSharedWrite) {
        this.drc.noteActivity();
      }
      this.lastSharedWrite = ringWrite;
    }

    const silenced = this.paused || this.muted;
    const bufferedStart = (ringWrite - ringRead) >>> 0;
    const step =
      this.primed && !silenced
        ? this.drc.update(bufferedStart, frames)
        : this.drc.getRatio();

    for (let i = 0; i < frames; i += 1) {
      const avail = (ringWrite - ringRead) >>> 0;
      if (!this.ensurePrimed(silenced, avail)) {
        this.writeUnderrunOrSilence(outLeft, outRight, i);
        continue;
      }
      if (silenced && !this.ramping && this.currentGain <= 1e-6) {
        outLeft[i] = 0;
        outRight[i] = 0;
        this.lastLeft = 0;
        this.lastRight = 0;
        continue;
      }

      if (!this.haveSample) {
        if (ringRead === ringWrite) {
          this.enterUnderrun(outLeft, outRight, i);
          continue;
        }
        const src = (ringRead & this.localMask) * 2;
        this.currL = ringSamples[src] ?? 0;
        this.currR = ringSamples[src + 1] ?? 0;
        this.prevL = this.currL;
        this.prevR = this.currR;
        ringRead = (ringRead + 1) >>> 0;
        this.haveSample = true;
        this.readFrac = 0;
      } else {
        this.readFrac += step;
        let starved = false;
        while (this.readFrac >= 1) {
          if (ringRead === ringWrite) {
            starved = true;
            break;
          }
          const src = (ringRead & this.localMask) * 2;
          this.prevL = this.currL;
          this.prevR = this.currR;
          this.currL = ringSamples[src] ?? 0;
          this.currR = ringSamples[src + 1] ?? 0;
          ringRead = (ringRead + 1) >>> 0;
          this.readFrac -= 1;
        }
        if (starved) {
          this.enterUnderrun(outLeft, outRight, i);
          continue;
        }
      }

      const rawL = this.prevL + (this.currL - this.prevL) * this.readFrac;
      const rawR = this.prevR + (this.currR - this.prevR) * this.readFrac;
      const gain = this.nextGain();
      const l = rawL * gain;
      const r = rawR * gain;
      outLeft[i] = l;
      outRight[i] = r;
      this.lastLeft = l;
      this.lastRight = r;
    }

    if (ring) {
      Atomics.store(ring.ctrl, SPSC_CTRL_READ, ringRead | 0);
      Atomics.store(ring.ctrl, SPSC_CTRL_DRC_PPM, Math.round(this.drc.getRatio() * 1_000_000));
    } else {
      this.localRead = ringRead;
    }
  }

  private resetConsumerState(): void {
    this.primed = false;
    this.readFrac = 0;
    this.prevL = 0;
    this.prevR = 0;
    this.currL = 0;
    this.currR = 0;
    this.haveSample = false;
    this.drc.reset();
    if (Math.abs(this.lastLeft) > 1e-7 || Math.abs(this.lastRight) > 1e-7) {
      this.beginUnderrunDecay();
    } else {
      this.currentGain = 0;
      this.startGain = 0;
      this.targetGain = 0;
      this.rampPos = 0;
      this.ramping = false;
      this.decayActive = false;
      this.decayPos = 0;
      this.lastLeft = 0;
      this.lastRight = 0;
    }
  }

  private ensurePrimed(silenced: boolean, avail: number): boolean {
    if (this.primed) return true;
    if (silenced || avail < this.prebufferFrames) return false;
    this.primed = true;
    this.haveSample = false;
    this.readFrac = 0;
    this.drc.reset(avail);
    this.decayActive = false;
    this.triggerRampTo(1);
    return true;
  }

  private enterUnderrun(outLeft: Float32Array, outRight: Float32Array, index: number): void {
    this.underrunCount += 1;
    if (this.sharedRing) {
      Atomics.add(this.sharedRing.ctrl, SPSC_CTRL_UNDERRUNS, 1);
    }
    this.primed = false;
    this.haveSample = false;
    this.readFrac = 0;
    this.drc.reset();
    this.beginUnderrunDecay();
    this.writeUnderrunOrSilence(outLeft, outRight, index);
  }

  private updateGainTarget(): void {
    const silenced = this.paused || this.muted;
    if (silenced) {
      this.triggerRampTo(0);
    } else if (this.primed) {
      this.triggerRampTo(1);
    }
  }

  private triggerRampTo(target: number): void {
    const clamped = target <= 0 ? 0 : target >= 1 ? 1 : target;
    if (Math.abs(clamped - this.targetGain) <= 1e-6) return;
    this.startGain = this.currentGain;
    this.targetGain = clamped;
    this.rampPos = 0;
    this.ramping = Math.abs(this.targetGain - this.startGain) > 1e-6;
    if (!this.ramping) this.currentGain = this.targetGain;
  }

  private nextGain(): number {
    if (!this.ramping) return this.currentGain;
    this.rampPos += 1;
    if (this.rampPos >= this.rampFrames) {
      this.currentGain = this.targetGain;
      this.ramping = false;
      return this.currentGain;
    }
    const t = this.rampPos / this.rampFrames;
    this.currentGain =
      this.startGain + (this.targetGain - this.startGain) * computeHalfCosineFadeIn(t);
    return this.currentGain;
  }

  private beginUnderrunDecay(): void {
    this.decayLeft = this.lastLeft;
    this.decayRight = this.lastRight;
    this.decayPos = 0;
    this.decayActive = Math.abs(this.decayLeft) > 1e-7 || Math.abs(this.decayRight) > 1e-7;
    this.currentGain = 0;
    this.startGain = 0;
    this.targetGain = 0;
    this.rampPos = 0;
    this.ramping = false;
    if (!this.decayActive) {
      this.lastLeft = 0;
      this.lastRight = 0;
    }
  }

  private writeUnderrunOrSilence(outLeft: Float32Array, outRight: Float32Array, index: number): void {
    if (this.decayActive && this.decayPos < this.rampFrames) {
      this.decayPos += 1;
      const weight = computeHalfCosineFadeOut(this.decayPos / this.rampFrames);
      const l = this.decayLeft * weight;
      const r = this.decayRight * weight;
      outLeft[index] = l;
      outRight[index] = r;
      this.lastLeft = l;
      this.lastRight = r;
      if (this.decayPos >= this.rampFrames) {
        this.decayActive = false;
        this.lastLeft = 0;
        this.lastRight = 0;
      }
      return;
    }
    outLeft[index] = 0;
    outRight[index] = 0;
    this.lastLeft = 0;
    this.lastRight = 0;
    this.decayActive = false;
  }
}

interface WorkletProcessorPortLike {
  onmessage: ((event: { data: WorkletControlMessage }) => void) | null;
}

interface WorkletProcessorBaseCtor {
  new (): {
    readonly port: WorkletProcessorPortLike;
  };
}

interface WorkletGlobalScopeLike {
  sampleRate?: number;
  AudioWorkletProcessor?: WorkletProcessorBaseCtor;
  registerProcessor?: (name: string, processorCtor: unknown) => void;
}

const workletScope = globalThis as unknown as WorkletGlobalScopeLike;

if (
  typeof workletScope.AudioWorkletProcessor === "function" &&
  typeof workletScope.registerProcessor === "function"
) {
  const BaseProcessor = workletScope.AudioWorkletProcessor;
  class EnhancedPcmWorkletProcessor extends BaseProcessor {
    private readonly core: ClickFreeWorkletCore;

    constructor(options?: { processorOptions?: WorkletCoreConfig }) {
      super();
      const opts = options?.processorOptions ?? {};
      const sr = opts.sampleRate ?? workletScope.sampleRate ?? 48000;
      this.core = new ClickFreeWorkletCore({ ...opts, sampleRate: sr });
      this.port.onmessage = (event) => {
        if (event?.data && typeof event.data.type === "string") {
          this.core.handleMessage(event.data);
        }
      };
    }

    process(_inputs: Float32Array[][], outputs: Float32Array[][]): boolean {
      const output = outputs[0];
      if (!output || output.length === 0) return true;
      const left = output[0];
      if (!left) return true;
      const right = output[1] ?? left;
      this.core.processBlock(left, right);
      return true;
    }
  }

  workletScope.registerProcessor(AUDIO_WORKLET_PROCESSOR_NAME, EnhancedPcmWorkletProcessor);
}
