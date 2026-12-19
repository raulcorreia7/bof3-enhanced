# CI runners

CI runs on self-hosted runners selected through repository variables. GitHub-hosted runners are only
used as a fallback for untrusted fork pull requests.

## Runner policy

- Trusted runs (push, schedule, `workflow_dispatch`, release) use the label stored in the matching
  `SELF_HOSTED_*_RUNNER` repository variable. An unset variable leaves the job skipped; it never
  falls back silently to GitHub-hosted.
- Pull requests from forks run on `ubuntu-24.04` (or the matching hosted fallback in `check.yml`).
  Fork pull requests never run on self-hosted runners.
- Profile jobs are gated on their variable. Until the matching runner exists the job is skipped
  visibly.
- Third-party actions stay pinned to a full commit SHA.

## Variables

| Variable                         | Used by                                     |
| -------------------------------- | ------------------------------------------- |
| `SELF_HOSTED_LINUX_RUNNER`       | Check builds, lint, release prepare/publish |
| `SELF_HOSTED_LINUX_ARM64_RUNNER` | Linux arm64 build and tests, release arm64  |
| `SELF_HOSTED_WINDOWS_RUNNER`     | Native Windows MinGW build and tests        |
| `SELF_HOSTED_MSVC_RUNNER`        | Windows MSVC build via Wine                 |
| `SELF_HOSTED_ANDROID_RUNNER`     | Android APK builds                          |
| `SELF_HOSTED_MACOS_RUNNER`       | macOS builds                                |
| `DESKTOP_LINUX_RUNNER`           | Manual `desktop.yml` Linux run              |
| `DESKTOP_WINDOWS_RUNNER`         | Manual `desktop.yml` Windows run            |

## Jobs

| Workflow      | Runner selection                                      | Coverage                                              |
| ------------- | ----------------------------------------------------- | ----------------------------------------------------- |
| `check.yml`   | Linux x64, Linux arm64, Windows, MSVC, Android, macOS | format, static checks, clang-tidy, ASan, builds/tests |
| `release.yml` | Linux x64, Linux arm64, macOS                         | release builds, verification, draft release           |
| `android.yml` | Android profile                                       | arm64-v8a and x86_64 APKs on tags/dispatch            |
| `desktop.yml` | `DESKTOP_*_RUNNER` variables                          | manual desktop checks                                 |

The Linux x64 and arm64 images already provide CMake, Ninja, ccache, mold, Clang, GCC, Python with
PyYAML, `uv`/`uvx`, and the Rust and documentation tools. Workflows skip `actions/setup-*`, tool
caches and package installs when `runner.environment == 'self-hosted'`.

## Profile images and mounted data

- The Android image carries the licensed SDK/NDK under `/opt/android-sdk`; builds run with
  `ANDROID_HOME` and `ANDROID_NDK_HOME` already set.
- MSVC runs on a dedicated self-hosted MSVC runner. The licensed MSVC tree is mounted at
  `/opt/msvc`; no Microsoft binaries are baked into the image.
- macOS runs on a dedicated self-hosted macOS runner with `osxcross`. The Apple SDK is mounted at
  runtime under `/opt/osxcross/SDK/MacOSX*.sdk`; no Apple SDK is baked into the image.

## Known limits

- macOS execution tests still require a macOS host. The port's `macos-arm64` and `macos-x64` CMake
  presets currently require a Darwin host, while the self-hosted macOS profile is Linux with
  `osxcross`. `check.yml` and `release.yml` therefore skip the native macOS build on the Linux
  profile with a visible warning until a cross-compile preset and compile-only verification path are
  added. Fork pull requests keep using the GitHub-hosted macOS fallback.
- Android builds target arm64-v8a and x86_64.
- Windows x64 is covered by both MinGW (native and Linux cross-compile) and MSVC via Wine.
- The self-hosted runners default to 2 CPUs and 3.2 GiB of memory; macOS/Android/MSVC jobs are
  serialized by the runner provider.
