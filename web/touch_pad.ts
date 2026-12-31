// Responsive multi-touch PS1 gamepad overlay and live browser Gamepad API status.
// Bit positions match psx::detail in src/compat/psx/pad/pad_bits.h.
export const PAD_BITS = {
  select: 1 << 0,
  start: 1 << 3,
  up: 1 << 4,
  right: 1 << 5,
  down: 1 << 6,
  left: 1 << 7,
  l2: 1 << 8,
  r2: 1 << 9,
  l1: 1 << 10,
  r1: 1 << 11,
  triangle: 1 << 12,
  circle: 1 << 13,
  cross: 1 << 14,
  square: 1 << 15,
} as const;

export type PadButtonName = keyof typeof PAD_BITS;

export interface TouchPadController {
  setVisible(visible: boolean): void;
  isVisible(): boolean;
  releaseAll(): void;
}

export function dpadMaskFromOffset(dx: number, dy: number, radius: number): number {
  const dist = Math.hypot(dx, dy);
  if (dist < radius * 0.18) return 0;
  let mask = 0;
  const threshold = Math.max(radius * 0.22, dist * 0.38);
  if (dx <= -threshold) mask |= PAD_BITS.left;
  else if (dx >= threshold) mask |= PAD_BITS.right;
  if (dy <= -threshold) mask |= PAD_BITS.up;
  else if (dy >= threshold) mask |= PAD_BITS.down;
  return mask;
}

export interface TouchPadOptions {
  haptics?: () => boolean;
}

export function createTouchPad(
  root: HTMLElement,
  onMaskChange: (mask: number) => void,
  options: TouchPadOptions = {},
): TouchPadController {
  const activePointers = new Map<number, number>();
  let visible = false;
  let lastMask = 0;

  const buttons = Array.from(root.querySelectorAll<HTMLElement>("[data-pad]"));

  function syncVisualsAndEmit() {
    let mask = 0;
    for (const bits of activePointers.values()) mask |= bits;
    const newlyPressed = mask & ~lastMask;
    if (newlyPressed !== 0 && options.haptics?.() && typeof navigator !== "undefined") {
      try {
        navigator.vibrate?.(12);
      } catch {
        // Ignore blocked or unsupported vibration.
      }
    }
    lastMask = mask;
    for (const btn of buttons) {
      const key = btn.dataset.pad as PadButtonName | undefined;
      const bit = key ? PAD_BITS[key] : 0;
      btn.classList.toggle("pressed", Boolean(bit && (mask & bit)));
    }
    onMaskChange(mask);
  }

  function releasePointer(pointerId: number) {
    if (activePointers.delete(pointerId)) {
      syncVisualsAndEmit();
    }
  }

  const dpadEl = root.querySelector<HTMLElement>(".touch-dpad");
  const dpadPointers = new Set<number>();

  function tryCapture(el: HTMLElement, pointerId: number) {
    try {
      el.setPointerCapture?.(pointerId);
    } catch {
      // Synthetic PointerEvents or already-ended pointers cannot be captured.
    }
  }

  if (dpadEl) {
    const updateDpadPointer = (event: PointerEvent) => {
      const rect = dpadEl.getBoundingClientRect();
      const cx = rect.left + rect.width / 2;
      const cy = rect.top + rect.height / 2;
      const radius = Math.max(1, Math.min(rect.width, rect.height) / 2);
      const bits = dpadMaskFromOffset(event.clientX - cx, event.clientY - cy, radius);
      activePointers.set(event.pointerId, bits);
      syncVisualsAndEmit();
    };
    dpadEl.addEventListener("pointerdown", (event) => {
      event.preventDefault();
      dpadPointers.add(event.pointerId);
      tryCapture(dpadEl, event.pointerId);
      updateDpadPointer(event);
    });
    const moveDpad = (event: PointerEvent) => {
      if (!dpadPointers.has(event.pointerId)) return;
      event.preventDefault();
      updateDpadPointer(event);
    };
    const endDpad = (event: PointerEvent) => {
      if (!dpadPointers.delete(event.pointerId)) return;
      event.preventDefault();
      releasePointer(event.pointerId);
    };
    dpadEl.addEventListener("pointermove", moveDpad);
    dpadEl.addEventListener("pointerup", endDpad);
    dpadEl.addEventListener("pointercancel", endDpad);
    dpadEl.addEventListener("lostpointercapture", endDpad);
    window.addEventListener("pointermove", moveDpad);
    window.addEventListener("pointerup", endDpad);
    window.addEventListener("pointercancel", endDpad);
  }

  const buttonPointers = new Set<number>();
  for (const btn of buttons) {
    if (dpadEl && dpadEl.contains(btn)) continue;
    const key = btn.dataset.pad as PadButtonName | undefined;
    const bit = key ? PAD_BITS[key] : 0;
    if (!bit) continue;
    btn.addEventListener("pointerdown", (event) => {
      event.preventDefault();
      tryCapture(btn, event.pointerId);
      buttonPointers.add(event.pointerId);
      activePointers.set(event.pointerId, bit);
      syncVisualsAndEmit();
    });
    const end = (event: PointerEvent) => {
      if (!buttonPointers.delete(event.pointerId)) return;
      event.preventDefault();
      releasePointer(event.pointerId);
    };
    btn.addEventListener("pointerup", end);
    btn.addEventListener("pointercancel", end);
    btn.addEventListener("lostpointercapture", end);
  }
  const endButtonWindow = (event: PointerEvent) => {
    if (!buttonPointers.delete(event.pointerId)) return;
    releasePointer(event.pointerId);
  };
  window.addEventListener("pointerup", endButtonWindow);
  window.addEventListener("pointercancel", endButtonWindow);

  window.addEventListener("blur", () => {
    if (activePointers.size === 0 && dpadPointers.size === 0 && buttonPointers.size === 0) return;
    activePointers.clear();
    dpadPointers.clear();
    buttonPointers.clear();
    syncVisualsAndEmit();
  });

  return {
    setVisible(next: boolean) {
      visible = next;
      root.classList.toggle("hidden", !visible);
      if (!visible) {
        activePointers.clear();
        dpadPointers.clear();
        buttonPointers.clear();
        syncVisualsAndEmit();
      }
    },
    isVisible() {
      return visible;
    },
    releaseAll() {
      activePointers.clear();
      dpadPointers.clear();
      buttonPointers.clear();
      syncVisualsAndEmit();
    },
  };
}

export function describeConnectedGamepads(): string {
  if (typeof navigator === "undefined" || typeof navigator.getGamepads !== "function") {
    return "Gamepad API unavailable";
  }
  const pads = Array.from(navigator.getGamepads()).filter(
    (pad): pad is Gamepad => Boolean(pad && pad.connected),
  );
  if (pads.length === 0) return "No gamepad connected (press any button on a controller)";
  return pads.map((pad) => pad.id).join(" | ");
}

export function formatQuickSlotOption(slotIndex: number, mtimeMs: number | null): string {
  const num = slotIndex + 1;
  if (mtimeMs === null || !Number.isFinite(mtimeMs)) {
    return `Quick Slot ${num} (Empty)`;
  }
  const date = new Date(mtimeMs);
  const hh = String(date.getHours()).padStart(2, "0");
  const mm = String(date.getMinutes()).padStart(2, "0");
  return `Quick Slot ${num} (${hh}:${mm})`;
}

export function describeQuickSaveResult(slotIndex: number, status: number): string {
  const num = slotIndex + 1;
  if (status === 1) return `Saved Quick Slot ${num}`;
  if (status === 0) return `Quick Slot ${num} cannot save on this frame; try in gameplay`;
  return `Quick Slot ${num} failed to write`;
}

export function describeQuickLoadResult(slotIndex: number, status: number): string {
  const num = slotIndex + 1;
  if (status === 1) return `Loaded Quick Slot ${num}`;
  if (status === 0) return `Quick Slot ${num} is empty`;
  return `Quick Slot ${num} failed to restore (corrupt or unreadable)`;
}
