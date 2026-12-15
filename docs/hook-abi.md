# Inversion-of-Control Hook ABI

`src/api/hooks/bof3_hook_abi.h` is a zero-dependency C11 header defining the two-layer hook contract
between `bof3-decomp/enhanced` and every consumer (C++ QoL modules, Luau scripts, and native `.pk4`
plugins in C, C++, or Rust).

## Why Inversion of Control

The decompiled game core stays a pure producer: it never imports or branches on cheats, Luau,
haptics, RetroAchievements, or UI overlays. Every consumer subscribes to the same priority-ordered
bus so feature ordering is deterministic, `--vanilla` disables the entire bus in one check, and
read-only observers always observe the final resolved simulation outcome.

- **Layer 1 (Generic ABI):** versioned, fixed-layout C11 structs (`Bof3HookTableSurface`,
  `Bof3HookEvent`, `Bof3HookPayload`, `Bof3HookRegistration`, `Bof3HookRegistryApi`) and function
  pointers with no heap ownership transferred across the boundary.
- **Layer 2 (BOF3 Domains):** domain identifiers (`battle.*`, `field.*`, `shop.*`, `menu.*`,
  `dragon.*`, `master.*`, `fishing.*`, `fairy.*`, `audio.*`, `input.*`) and inline alias helpers
  mapping domain names onto canonical producer hook names.

## Three primitives

| Primitive               | ABI type / flag                   | Guarantee                                                                                   |
| ----------------------- | --------------------------------- | ------------------------------------------------------------------------------------------- |
| Table / Data Surfaces   | `Bof3HookTableSurface`            | Bounded view (`row_size`, `row_count`, `rows`) over a resident game table.                  |
| Read-Only Domain Events | `BOF3_HOOK_PRIMITIVE_EVENT`       | Delivered on a copied payload; handlers cannot mutate values or cancel producer behavior.   |
| Priority Interceptors   | `BOF3_HOOK_PRIMITIVE_INTERCEPTOR` | Ordered pipeline returning `BOF3_HOOK_CONTINUE`, `BOF3_HOOK_MODIFY`, or `BOF3_HOOK_CANCEL`. |

Cancelation (`BOF3_HOOK_CANCEL`) is honored only when the producer sets `BOF3_HOOK_FLAG_CANCELABLE`.

## Five priority bands

Handlers run in ascending numeric priority; ties within a band break deterministically by
registration handle.

| Band                              | Priority | Guarantee & rationale                                                                                                                                                |
| --------------------------------- | -------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `BOF3_HOOK_PRIORITY_VANILLA_FIX`  | `100`    | Runs first to restore intended retail invariants before any mod or assist inspects the value.                                                                        |
| `BOF3_HOOK_PRIORITY_DATA_MOD`     | `200`    | Applies table and balance baseline adjustments after bug fixes and before behavioral rules.                                                                          |
| `BOF3_HOOK_PRIORITY_BEHAVIOR_MOD` | `300`    | Runs scriptable gameplay mechanics (affixes, chains, remixes) on top of adjusted baselines.                                                                          |
| `BOF3_HOOK_PRIORITY_PLAYER_QOL`   | `400`    | Applies player-configured multipliers, accessibility, and QoL overrides so user choice wins.                                                                         |
| `BOF3_HOOK_PRIORITY_OBSERVER`     | `900`    | Runs last on a read-only payload copy for haptics, telemetry, UI, and achievement tracking; cannot mutate or cancel, and never fires for an already-canceled action. |
