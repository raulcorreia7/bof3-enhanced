# CI runners

Enhanced workflows prefer self-hosted runners selected through repository variables and fall back
inline to GitHub-hosted runners when a variable is unset, the run is from a non-owner or fork, or
`vars.USE_GITHUB_HOSTED_RUNNERS` is `'true'`. Inline `runs-on` expressions work directly with
ephemeral scale-to-0 runners without extra resolver jobs or API probe tokens.

## Runner policy

- Repository-owner runs use the matching `SELF_HOSTED_*_RUNNER` (or `DESKTOP_*_RUNNER`) variable
  when set and `vars.USE_GITHUB_HOSTED_RUNNERS != 'true'`, and otherwise fall back to the
  GitHub-hosted runner listed below. Pull requests from forks and `pull_request_target` runs always
  use hosted runners and never reach a self-hosted runner.
- Linux ARM64 checks prefer `SELF_HOSTED_LINUX_ARM64_RUNNER` and fall back to `ubuntu-26.04-arm`.
- Android check and release jobs prefer `SELF_HOSTED_ANDROID_RUNNER`, then
  `SELF_HOSTED_LINUX_RUNNER`, and otherwise fall back to GitHub-hosted `ubuntu-24.04`.
- `desktop.yml` jobs prefer `DESKTOP_LINUX_RUNNER` (then `SELF_HOSTED_LINUX_RUNNER`) and
  `DESKTOP_WINDOWS_RUNNER` (then `SELF_HOSTED_WINDOWS_RUNNER`), falling back to `ubuntu-24.04` and
  `windows-2025`.
- Third-party actions stay pinned to a full commit SHA.

## Variables

| Variable                         | Used by                                                                                                            | Hosted fallback                                   |
| -------------------------------- | ------------------------------------------------------------------------------------------------------------------ | ------------------------------------------------- |
| `SELF_HOSTED_LINUX_RUNNER`       | Check builds, lint, release prepare/publish, Linux/Windows release and Windows MinGW cross-check, Android fallback | `ubuntu-26.04` (checks), `ubuntu-24.04` (release) |
| `SELF_HOSTED_LINUX_ARM64_RUNNER` | Linux ARM64 check builds                                                                                           | `ubuntu-26.04-arm`                                |
| `SELF_HOSTED_WINDOWS_RUNNER`     | Explicit native Windows/MSVC builds (optional; check.yml cross-compiles on Linux)                                  | `windows-2025`                                    |
| `SELF_HOSTED_ANDROID_RUNNER`     | Android check builds and release APK builds                                                                        | `SELF_HOSTED_LINUX_RUNNER`, then `ubuntu-24.04`   |
| `SELF_HOSTED_MACOS_RUNNER`       | macOS check and release builds                                                                                     | `macos-latest`                                    |
| `DESKTOP_LINUX_RUNNER`           | Manual `desktop.yml` Linux run                                                                                     | `SELF_HOSTED_LINUX_RUNNER`, then `ubuntu-24.04`   |
| `DESKTOP_WINDOWS_RUNNER`         | Manual `desktop.yml` Windows run                                                                                   | `SELF_HOSTED_WINDOWS_RUNNER`, then `windows-2025` |
| `vars.USE_GITHUB_HOSTED_RUNNERS` | Set to `'true'` to force GitHub-hosted runners across all workflows                                                | Routes all jobs directly to hosted fallbacks      |

## Jobs

| Workflow      | Runner selection                                                            | Coverage                                         |
| ------------- | --------------------------------------------------------------------------- | ------------------------------------------------ |
| `check.yml`   | Linux x64/arm64, Windows MinGW cross-compile, Android, macOS                | format, static checks, ASan, cross-builds, tests |
| `release.yml` | Linux x64, Windows x86/x64 cross-builds, macOS arm64 (Darwin host), Android | release builds, verification, draft release      |
| `android.yml` | `SELF_HOSTED_ANDROID_RUNNER` or `ubuntu-24.04`; called by `release.yml`     | arm64-v8a and x86_64 APKs on release/dispatch    |
| `desktop.yml` | `DESKTOP_LINUX_RUNNER` / `DESKTOP_WINDOWS_RUNNER` or hosted fallback        | manual desktop checks                            |

The Linux x64 and arm64 images already provide CMake 4.5.2, Ninja 1.13.2, ccache 4.14.4, mold 3.0.0,
Clang 22.1, GCC 14.2, Python with PyYAML, `uv`/`uvx` 0.14.0, Rust 1.100.1 and the documentation
tools. Workflows skip `actions/setup-*`, tool caches and package installs when
`runner.environment == 'self-hosted'`. GitHub-hosted check jobs use `ubuntu-26.04` with GCC 15 and
Clang 22; release jobs stay on Ubuntu 24.04 with GCC 14 so the Linux archive keeps the glibc 2.39
baseline required by SteamOS 3.8 (glibc 2.41). Ubuntu 26.10 ships GCC 15.3/Clang 22.1 and glibc
2.44; it was built and tested locally, but binaries linked there require `GLIBC_2.44` and cannot be
used for the Steam Deck release. Latest compilers are for checks and local development unless the
runtime and sysroot remain on the release baseline.

## Shared actions and caching

Local composite actions under `.github/actions/` deduplicate setup and caching across `check.yml`,
`release.yml`, and `android.yml`:

- `setup-linux-deps` installs profile-scoped apt packages (`gcc15`, `clang22`, `gcc14-release`,
  `lint-headers`, `windows-x64`, `windows-x86`) with `--no-install-recommends` on GitHub-hosted
  Linux runners and is a no-op on self-hosted runners.
- `ccache-restore` enables `CCACHE_COMPRESS=1`, `CCACHE_COMPRESSLEVEL=1`,
  `CCACHE_SLOPPINESS=time_macros,include_file_mtime,include_file_ctime`, and a configurable
  `CCACHE_MAXSIZE` (default `4G`, `16G` on self-hosted runners). On self-hosted runners it reuses
  `/cache/ccache` (or a sibling ccache directory) and exposes `/cache/native-emit` for shared
  decompiler output; on GitHub-hosted runners it restores caches keyed on the pinned
  `third_party/bof3-decomp` commit.
- `ccache-save` prints `ccache -s` on every run and saves caches on GitHub-hosted runners when
  `save` is `true` (default: `refs/heads/main`, plus release tags in `release.yml`).
- `setup-android` installs Android host tools (`ninja-build`, `cmake`, `ccache`,
  `default-jdk-headless`) and SDK packages (`platforms;android-36`, `build-tools;36.0.0`,
  `ndk;30.0.16248370`, `platform-tools`) on GitHub-hosted runners, then exports `ANDROID_HOME`,
  `ANDROID_SDK_ROOT`, and `ANDROID_NDK_HOME`.

`linux-checks` runs the Python unit test suite under `tools/tests`, including `test_workflows.py`
and `test_release_assets.py`. `linux-asan` runs on Clang 22, combining Clang compiler checks with
ASan, UBSan and leak detection in the consolidated 7-job `check.yml` workflow, and uploads a Tier 2
`openbof.attestation.v1` JSON evidence artifact. `nightly-qa.yml` runs the Tier 3 nightly schedule
at 03:23 UTC under the same sanitizers on GitHub-hosted runners and uploads the Tier 3 attestation
artifact.

Run `make test PRESET=linux-x64-tsan` separately to check thread races and lock order.
ThreadSanitizer cannot share a binary with AddressSanitizer or LeakSanitizer. For game replay, use
`--headless --mute --renderer software` with dummy SDL audio to isolate game code from Vulkan driver
threads. `tools/simulate.py --collect` keeps reports in each case's `run.log` and groups findings in
`sanitizer-summary.json`. Any report still fails the case.

## Profile images and mounted data

- The self-hosted Android image carries the licensed SDK/NDK under `/opt/android-sdk`; builds run
  with `ANDROID_HOME` and `ANDROID_NDK_HOME` already set. GitHub-hosted Android jobs use
  `ubuntu-26.04`, install Platform 36, Build Tools 36.0.0, NDK r30 and host JDK/CMake/Ninja, and
  export `ANDROID_HOME`, `ANDROID_SDK_ROOT` and `ANDROID_NDK_HOME` before building.
- MSVC runs on a dedicated self-hosted MSVC runner. The licensed MSVC tree is mounted at
  `/opt/msvc`; no Microsoft binaries are baked into the image.
- macOS runs on a dedicated self-hosted macOS runner with `osxcross`. The Apple SDK is mounted at
  runtime under `/opt/osxcross/SDK/MacOSX*.sdk`; no Apple SDK is baked into the image.

## Known limits

- macOS execution tests require a macOS host. The port's `macos-arm64` and `macos-x64` CMake presets
  require a Darwin host, while the self-hosted macOS profile is Linux with `osxcross`. `check.yml`
  and `release.yml` therefore warn and skip the native macOS build on the Linux profile. When
  `SELF_HOSTED_MACOS_RUNNER` is unset, both workflows fall back to GitHub-hosted `macos-latest` and
  build macOS natively there.
- Android builds target arm64-v8a and x86_64 via the `android-arm64` and `android-x86_64` CMake
  presets. Both presets configure `ANDROID_STL=c++_shared` so `libbof3-enhanced.so` and `libgame.so`
  share one C++ runtime; `android/build.py` strips and packages `libc++_shared.so`, `libSDL3.so`,
  `libbof3-enhanced.so`, and `libgame.so`, and `android/Game.java` loads `c++_shared` first.
- `android.yml` and `release.yml` run `tools/check_release_assets.py` to reject any optional 60fps
  opening movie pack or video file from release artifacts and APKs.
- Windows x64 and Windows x86 are covered by MinGW (native and Linux cross-compile). `check.yml`
  cross-compiles `windows-build` with `x86_64-w64-mingw32-g++` on Linux and verifies the produced
  PE32+ runtime imports statically; native Windows MSVC presets remain available for Windows hosts.
  Runtime tests for the cross-compiled binaries require a native Windows or Wine runner.
- Android APKs (arm64-v8a and x86_64) are built by the reusable `android.yml` workflow during every
  release and verified by the publish job; Linux ARM64 and macOS x64 releases are not produced.
- The self-hosted runners default to 2 CPUs and 3.2 GiB of memory; macOS/Android/MSVC jobs are
  serialized by the runner provider.
