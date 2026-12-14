# Virtual disc files and native modules

The native port runs matching C game code through generated overlay slots. The PS1 CD loader reads
EMI archives, including mixed code and data entries.
[Architecture](architecture.md#5-image-emi-load) traces an image load. The path-addressed interface
below is implemented. The storage and resource experiments in [Next steps](#next-steps) are
proposals.

## First step: path-addressed storage

`IDiscFileSystem` describes a read-only snapshot of normalized file paths, file lengths, and raw
file bytes. `OpenFileDisc` adapts that snapshot to the existing sector interface. The extracted
directory provider uses the same adapter. The raw CUE source remains unchanged; XA and CD-DA must
retain their sector semantics.

The extracted-directory provider ships today. ZIP and generated-file providers are proposed.
Enhanced [PK4 packs](packs.md) use a separate content path. Do not bind arbitrary new file names by
sorted position: the game's compiled slot table assumes the retail file order. Use a verified base
manifest with explicit slot identities before adding mounts. Reject overlapping extents and
initially require replacement archives to fit their original allocation. Variable-sized files need a
separately validated logical slot mapping or direct file loading.

## Code and data

- Keep the matching decompilation and Classic's retail loading path intact.
- Use the existing native module tables and overlay registry as the code provider. Select modules
  using the game revision and stable image identity, never an arbitrary code pointer from a mod.
- On PC, execute the compiled host implementation. Do not execute code from EMI or embed host
  executable binaries in EMI files.
- On PSX, retain linked MIPS overlay images and the original disc build. Enhanced console builds may
  generate a different platform-specific overlay layout.
- Preserve the original EMI header, timing, embedded data, absolute pointers and overlay mutable
  state until their semantics are verified. Type 0 is not synonymous with code.
- Only omit executable ranges after proving that their bytes are unused as data and that the
  loader's progression, identity words and data bindings still match. Do not strip whole mixed
  code/data entries.

## Next steps

1. Introduce a verified slot manifest and a layered read-only file provider for Enhanced.
1. Expose bounded EMI entry views and validate replacements before constructing virtual sectors.
1. Add a content-level resource resolver; keep native module resolution separate.
1. Keep any future content replacement hooks behind typed compile-time seams.
1. Migrate gameplay modules incrementally to C++/EnTT, keeping behavioural parity tests.

The full retail parity gate is required before merging changes to boot, disc or overlay behavior.
