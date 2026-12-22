# Coding style

This document defines the coding standards for C++, C glue, headers, and supporting scripts in
`bof3-enhanced`. It does not govern byte-matching retail C inside the read-only
`third_party/bof3-decomp` submodule; those conventions live in `bof3-decomp`.

Every file, line, folder, abstraction, doc, and word of prose must earn its keep
(`readability >= speed > sprawl`); cut boilerplate, dead files, speculative wrappers, and filler.

Automated formatting and linting rules live in `.clang-format`, `.clang-tidy`, `arch_rules.txt`, and
`tools/ast-grep/check_boundaries.py`. When this document and a tool config disagree, update the
stale reference rather than weakening a check.

## Interfaces and layer boundaries

Keep dependencies strictly downward along the layer DAG defined in `arch_rules.txt` and mapped in
[architecture.md](architecture.md).

- Keep interfaces shallow, explicit, and testable without host globals or hidden singletons.
- Keep pure contracts free of upper-layer dependencies: `hooks_abi` (`src/api/hooks/`) and `modding`
  (`src/features/mods/script/`) build without `platform`, `core`, `psx`, `game`, `frontend`,
  `engine`, `app`, or `third_party` headers.
- Keep all mod API surfaces inside `src/features/mods/script/` and `src/api/mod/mod_api.h`
  (namespace `modding`). Do not add a versioned mod API directory or versioned `modding`
  sub-namespace.
- Put OS, SDL3, and rendering-backend details behind adapters in `src/platform/` and `src/base/`; do
  not leak `SDL3/`, shader headers, or `third_party/psyz/` into `core`, `machine`, `game`, or pure
  drawing UI modules.
- Pass narrow interfaces, value types, or `std::span` / `std::string_view` across boundaries instead
  of exposing internal container layouts or concrete host classes.
- Never silently alter a layer rule or expand `tools/ast-grep/boundaries/baseline.txt` to hide a new
  upward include. Remove resolved entries from the baseline in the same change.

### Language and ABI boundary

Everything below the application layer (engine, runtime, renderer, audio/SPU, format, and game
backends) is implemented in C++ under `src/`, exposing narrow C ABI headers for cross-language, FFI,
and plugin consumers (for example `src/api/hooks/bof3_hook_abi.h`, `src/api/runtime/game_module.h`,
and `src/api/mod/mod_api.h`) or C++ ABI interfaces for native C++ consumers.

Rust is allowed at the application and consumer layer only: standalone CLIs, desktop GUI editors and
inspectors, packaging and inspection tools, and out-of-process reference harnesses such as
`tools/reference/`. Do not implement engine, runtime, renderer, audio/SPU, format, or game backends
in Rust, and do not duplicate C++ backend logic inside Rust consumers.

### Target namespace map

Every subsystem must stay extensible, trivially replaceable, moddable, clean, organized, and
reusable. Keep internal `.cpp` helpers in an anonymous namespace, and place header internals in
`detail` only inside their owning namespace.

| Namespace                               | Responsibility                                                                           |
| --------------------------------------- | ---------------------------------------------------------------------------------------- |
| `core`                                  | Foundation primitives, math, hashing, logging, and utilities                             |
| `platform::{gfx,audio,input,net,media}` | Swappable OS and hardware backends                                                       |
| `psx`                                   | Virtual PS1 console (bus, GPU/VRAM, SPU, CD-ROM, ordering table)                         |
| `runtime`                               | Engine host, session, saves, updater, settings, launcher, classic host, and achievements |
| `ui`                                    | Overlay, HUD, widgets, themes, and fonts                                                 |
| `modding`                               | Luau scripting, packs, catalog, and runtime overrides                                    |
| `bof3`                                  | Game module, hooks, retail bindings, and gameplay formulas                               |

### Engineering approach

Apply modern idTech (7/8) engineering practices where they fit: data-oriented flat arrays and
handles, zero per-frame heap allocations on hot paths, explicit pass data boundaries, narrow
swappable engine/game DLL interfaces, composition over inheritance, zero legacy `id*` prefixes, and
`readability >= speed > sprawl`. Prefer explicit state (`enum class State` or `std::variant` with
validated `TransitionTo`) over scattered booleans, flags, or stacked conditional branches. Enforce
strict typed interfaces, ABIs, and arguments with clean prefix-free generic naming, prefer clear
data structures over clever code unless there is a clear measurable gain, and solve foundational
edge cases at the seam so edge cases become normal cases cleanly everywhere. Replace raw magic hex
literals with named typed constants or `enum class` values, and prefer `std::move_only_function` or
`std::function` over manual `void*` plus function-pointer callbacks outside strict `extern "C"` ABIs
and zero-allocation hot paths. Always reuse libraries already in the repository before hand-rolling
custom implementations or introducing a new dependency, and only add a new library when it is
clearly better. Avoid artificial, synthetic, or fixed-width limitations across types and platforms
by computing in modern floating-point, wide native types (`float`, `double`, `std::int64_t`), and
dynamic containers unless bit-exact PS1 retail parity is specifically required (such as `--vanilla`
or hardware SPU). Use `core::kEpsilon<T>`, `NearZero`, and `NearlyEqual` instead of ad-hoc magic
float epsilon literals.

## Naming and prefix policy

Drop unnecessary prefixes (`Bof3`, `Enhanced`, `C`, and similar hungarian or project tags) on
generic engine, platform, UI, rendering, scripting, and tooling code. Those layers must stay clean,
generic, and reusable in any engine or game.

- Reserve game-specific prefixes (`Bof3`, `bof3_`) strictly for game-specific layers and data
  structures (for example `src/game/`, game-specific public ABI files under `src/api/`, and retail
  format bindings).
- Do not add `C` class prefixes (such as `CApp` or `CSDL3Video`) or `Enhanced` prefixes to new types
  or files. Existing legacy names remain untouched outside scoped cleanups; do not copy them into
  new code.
- Use simple, concrete domain names that read cleanly in their owning namespace (`core::`,
  `platform::`, `psx::`, `runtime::`, `ui::`, `modding::`, `bof3::`).
- Spell out `I` prefixes only where an established pure-interface pattern already requires it (such
  as `IDiscSource`, `IVideo`, `IFeature`).

## Functions, types, files, and arguments

Follow `.clang-tidy` identifier rules (enforced with `WarningsAsErrors: "*"`) and `.clang-format`
layout rules (`LLVM` base, Allman braces, 4-space indent, 100-column limit, left pointer alignment).

| Construct                | Convention                           | Example                               |
| ------------------------ | ------------------------------------ | ------------------------------------- |
| Namespaces               | `lower_case`                         | `core`, `platform`, `runtime`, `ui`   |
| Classes and structs      | `CamelCase`, noun phrase             | `TextureDecodeCache`, `DiscHeader`    |
| Enums and enum constants | `CamelCase` (prefer `enum class`)    | `Capability::RenderWrite`             |
| Functions and methods    | `CamelCase`, leading action verb     | `LoadCatalog`, `ValidateManifest`     |
| Public struct members    | `lower_case` (snake_case)            | `max_entries`, `entry_count`          |
| Private/protected fields | `m_` + `lower_case`                  | `m_entries`, `m_worker`               |
| Locals and parameters    | `lower_case` (snake_case)            | `pack_path`, `frame_index`            |
| `constexpr` / constants  | `k` + `CamelCase`                    | `kBaseSchemaVersion`, `kMaxKeyBytes`  |
| Static / global storage  | `s_` / `g_` + `lower_case` (avoid)   | `s_initialized`, `g_active_console`   |
| Macros                   | `UPPER_CASE` (minimize usage)        | `BOF3_GAME`, `BOF3_PK4`               |
| Files                    | `lower_snake_case.{h,cpp,c,py,luau}` | `catalog_provider.cpp`, `mod_store.h` |

Additional rules for functions and arguments:

- Start function and method names with an action verb (`Open`, `Load`, `Parse`, `Validate`, `Build`,
  `Apply`, `Clear`, `Write`, `Render`) so call sites read as clear operations. Use `Is`/`Has`/`Can`
  for pure Boolean queries.
- Write established acronyms in uppercase inside `CamelCase` types, enum constants, functions,
  methods, and `k`-prefixed constants (`UI`, `IO`, `API`, `ABI`, `GPU`, `CPU`, `SPU`, `HUD`, `JSON`,
  `TOML`, `URL`, `HTTP`, `PNG`, `VRAM`, `VFS`, `SHA256`, `UTF8`, `ID`; for example `UIState`,
  `IOError`, `GPUContext`, `PathUTF8`, `VerifySHA256`, `kVRAMWidth`, `ArenaID`). Keep acronyms
  lowercase in namespaces, `lower_case` variables, fields, and parameters, and `lower_snake_case`
  filenames (for example `ui`, `vram_bytes`, `path_utf8`, `gpu_context.h`). Leave third-party and OS
  API identifiers (`ImGui*`, `SDL_*`, `Vk*`, `WinHttp*`) and stable `extern "C"` ABI typedefs
  unchanged unless bumped explicitly.
- Avoid vague names such as `Handle`, `Process`, `DoWork`, `Manager`, `Helper`, or `Util` when a
  concrete domain verb or noun applies.
- Keep parameter lists short and ordered consistently: target/state first, required inputs next,
  optional outputs or sinks last. Group 4 or more tightly related parameters into a named options
  struct.
- Prefer non-owning `std::string_view` and `std::span<const T>` for read-only inputs,
  `std::optional` for fallible lookups without error payloads, and explicit result structs when
  callers need diagnostics.
- Use `struct` for plain passive data and aggregates with public `lower_case` fields; use `class`
  when enforcing invariants across `m_` private state.
- Match `.clang-format` include order: own header first, then repository layer headers, third-party
  headers, and standard library headers.

## Minimal `#ifdef` policy

Keep control flow close to the original, unbranched code path. Do not scatter `#ifdef` or `#if`
blocks through core logic or hot loops.

- Isolate platform, compiler, edition, and optional-feature differences behind small `static inline`
  functions, `constexpr` flags, or narrow wrapper headers and defines.
- Express feature gates in one seam (for example an adapter header or registration table) so callers
  invoke one unconditionally typed function.
- Keep optional features compiling cleanly in both enabled and disabled configurations; avoid
  asymmetrical guards that leave symbols undefined or change behavior silently.
- Prefer runtime feature flags and `--vanilla` gating over compile-time forks whenever both editions
  share the same binary contract.

## File decomposition and size limits

Keep files and functions small, cohesive, and single-purpose.

- Honor `.clang-tidy` limits in C++ code: keep functions at or below 50 lines
  (`readability-function-size.LineThreshold`) and cognitive complexity at or below 12
  (`readability-function-cognitive-complexity.Threshold`).
- Give each header and source file one cohesive responsibility. Split a file when it mixes parsing,
  policy, I/O, and rendering, or when unrelated subsystems begin editing the same translation unit.
- Keep headers self-contained and minimal so `all_verify_interface_header_sets` passes cleanly.
  Forward-declare types in headers when a definition is only needed in the `.cpp` file.
- Place tests under `tests/<layer>/` mirroring `src/`; keep `src/` strictly production code.

## Comments and documentation

- Explain **what** a symbol or invariant guarantees and **why** a non-obvious constraint exists;
  never narrate line-by-line control flow.
- Keep comments free of delivery history, task IDs, ticket numbers, or plan phases.
- Write prose docs with sentence-case headings, one canonical home per fact, and no em dashes, en
  dashes, or double-hyphen dashes.

## Verification

Run the checks matching your change before opening or updating a pull request:

```sh
make format CHECK=1
python3 tools/ast-grep/check_boundaries.py --structure
python3 tools/ast-grep/check_boundaries.py
mdformat --check --wrap 100 README.md AGENTS.md docs/*.md
cmake --build --preset linux-x64 --target all_verify_interface_header_sets -j
make lint
```
