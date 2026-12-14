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

Use [doctest](https://github.com/doctest/doctest) for new C++ unit tests. CTest also runs the
existing custom runners. Keep retail routes, GPU conformance, allocation measurements, emulator
lockstep, and release checks independent of the unit-test assertion framework.

Enable the initial suite:

```sh
cmake --preset linux-x64 -DBOF3_DOCTEST=ON
cmake --build --preset linux-x64 --target core_doctest
ctest --preset linux-x64 -R core_doctest --output-on-failure
```

The build never downloads doctest. It uses an installed 2.5.3 package, or a checkout of commit
`2d0a9359a60c51affe2a9bebb1be1dca47868151` passed as `-DFETCHCONTENT_SOURCE_DIR_DOCTEST=`. The Linux
CI build checks that commit out, enables this suite and runs `core_doctest` explicitly. Local builds
can leave it off and still run the existing tests.

Migration order: core pure functions, PSX codecs and memory mapping, snapshot fault injection,
overlay interaction and layout, then game fixtures. Preserve existing integration coverage and
report individual test cases. Keep tests and test-only dependencies out of shipped game binaries and
original PS1 builds. For historical C89 or constrained console builds, keep small C ABI probes and
hardware/emulator route tests rather than introducing a C++ test runtime.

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
        --binary build/linux-x64/bof3-enhanced --disc "$BOF3_DISC" || exit 1
done
```

Choose `title`, `dauna-mine`, `dauna-boss` or `mcneil-shop`. Generation locates the overlay,
captures the state and records a reference run. A new process must jump to the saved frame and match
each subsequent digest through the chosen input window. The manifest appears only after that
comparison passes. The shop route takes substantially longer than the opening cases. Keep snapshots,
memory cards and recordings local. Recreate them after changing builds.
