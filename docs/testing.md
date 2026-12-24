# Test architecture

Pick a test at the boundary the change touches. Keep the disc, input, and settings fixed and record
which binaries you compare.

| Change                              | First check                                                                            | Evidence                                         |
| ----------------------------------- | -------------------------------------------------------------------------------------- | ------------------------------------------------ |
| Pure C++ behavior                   | `ctest --preset linux-x64 -L small --output-on-failure`                                | Unit test result                                 |
| Public headers or a dependency edge | `cmake --build --preset linux-x64 --target all_verify_interface_header_sets`           | Independent header compilation                   |
| Input, overlay, or retail behavior  | Reproduce it with a [route](routes.md) and inspect the [offscreen capture](observe.md) | Report, shots, and log                           |
| PS1 hardware parity                 | Follow [lockstep](porting.md#lockstep-parity-and-divergence-workflow)                  | First differing VBlank and state domain          |
| An archive or toolchain change      | Use the [release checks](releasing.md)                                                 | Package contents and binary compatibility checks |
| Graphics, FX, or overlay UI         | Follow [UI and graphics testing](ui-graphics-testing.md)                               | Permutation matrix and conformance suites        |

Keep tests and test-only dependencies out of shipped game binaries and original PS1 builds. Prefer
concise, table-driven unit tests under `tests/` and keep retail routes, GPU conformance, allocation
measurements, emulator lockstep, and release checks independent of external test frameworks.

## Unit-test framework

Unit tests use the vendored [doctest](https://github.com/doctest/doctest) single header at
`third_party/doctest/doctest.h` (MIT, see `third_party/vendor.toml` and `NOTICE`). Do not wrap
doctest in custom assertion or runner macros. C++ tests include `<doctest.h>` and use
`TEST_CASE("suite: behavior")` with `CHECK`, `CHECK_FALSE`, and `CHECK_MESSAGE` directly. C++ is
built with exceptions and RTTI disabled, so `REQUIRE` and doctest's exception assertions are
unavailable; split a case or guard dependent work instead. Register a test with
`bof3_add_test(name source ... DOCTEST)`; `tests/doctest.cmake` provides the vendored include target
and the shared `bof3_doctest_main` runner. Tests need no local `main`, failure counter, or `Check`
helper.

C handler tests keep the handler implementation in C files compiled as C with the decomp ABI
prelude. Add a small C++ doctest translation unit that includes the C ABI header, registers
`TEST_CASE`s, and calls the C functions; link both sources into the test target. Do not add a C-only
assertion framework.

Place unit tests under `tests/<layer>/` mirroring the source layout, named
`<layer>/<feature>_test.cpp` (or `.c` for C handlers), with fixtures beside their layer's tests (or
in a `fixtures/` folder). Routes stay under `tests/routes/` and simulation cases under `tests/sim/`.
Migrate existing `Check` tests in path-disjoint batches, keeping CTest target names, labels,
timeouts, environment, and skip return codes unchanged.

## Gameplay checks

Run the small tests after building the native game. They call the compiled game handlers with
controlled inputs and need no disc.

```sh
ctest --preset linux-x64 -R '^(character_growth|dragon_gene|retail_mechanics)_test$' -V
```

| Test                    | What it checks                                                       |
| ----------------------- | -------------------------------------------------------------------- |
| `character_growth_test` | Ryu at 59 and 60 EXP, learning Purify once, and saved Bunyan bonuses |
| `dragon_gene_test`      | Six gene selections, their AP prices, forms and control flags        |
| `retail_mechanics_test` | Catch records, lure depletion, fairy jobs and merchant progress      |

To check a purchase on the US disc, set `BOF3_DISC` to its CUE and configure with
`-DBOF3_CONTENT_DIR=/path/to/content`. Build and run `shop_stock_test`. The test drives McNeil's Buy
menu, tries a 10-zenny herb with 9 zenny, cancels with 100, then buys one. It reopens a temporary
card and verifies the checksum, inventory and balance. A skipped disc test provides no evidence.

## Replay a local checkpoint

Set `BOF3_DISC` to the original US CUE alongside its two tracks. Start with a new private directory
outside the checkout. Use the same binary and media for generation and verification.

```sh
python3 tools/checkpoints.py list
root=$(mktemp -d)
for action in generate verify; do
    python3 tools/checkpoints.py "$action" dauna-mine --root "$root" \
        --binary build/linux-x64/bin/bof3-enhanced --disc "$BOF3_DISC" || exit 1
done
```

Choose `title`, `dauna-mine`, `dauna-boss` or `mcneil-shop`. Generation locates the overlay,
captures the state and records a reference run. A new process must jump to the saved frame and match
each subsequent digest through the chosen input window. The manifest appears only after that
comparison passes. The shop route takes substantially longer than the opening cases. Keep snapshots,
memory cards and recordings local. Recreate them after changing builds.
