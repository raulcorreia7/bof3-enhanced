# Updates, downloads and mods

## Launcher updates

`bof3-launcher` is the normal entry point beside `bof3-enhanced`. It starts before the game window
and startup movie, checks the release feed, and launches the game immediately when the build is up
to date or the network is unavailable. Automatic check failures stay quiet and never hold up play.

When a newer release or registered content update is available, the launcher shows a single calm
update card sized from the client/platform display resolution (legible on Steam Deck 1280×800 and
bounded within SMPTE safe zones across 4:3 through 32:9) with the version range
(`v0.14.1 -> v0.15.0 · 27.4 MB`), a **SHA-256 Verified** badge, up to 3 concise human highlights
with an expandable **View Full Release Notes** disclosure, and any registered content summary:

- **Update & Restart** downloads, verifies SHA-256, extracts, stages, and restarts into the updated
  build with a live progress bar (`MB / MB`, `%`, and clear phase labels: `Checking` ->
  `Downloading` -> `Verifying SHA-256` -> `Staging` -> `Ready to Restart`).
- **Remind Later** starts the current build without changing it (and acts as non-blocking **Cancel**
  while an update is downloading or staging).
- **Skip This Version** ignores automatic prompts for that release until a newer version ships (or
  you clear it in **System -> Updates**).
- If verification, extraction, or installation fails, the card explains the problem in plain
  language with `"Your current version was not changed."`, **Try Again**, and **Remind Later**.
- If nothing is chosen, the launcher counts down visibly and continues with the current game after
  `updates.prompt_timeout_seconds` (default 10 seconds; `0` waits forever). Choosing **Later** skips
  the wait. Offline or failed automatic checks continue without looping.

The card uses large focusable buttons and works with keyboard (`Left`/`Right` or `Tab`/`Shift+Tab`
to move, `Enter`/`Space` to confirm, `Escape` to choose Later), controller (D-pad/stick, bottom face
button or Start, right face button/Back) and mouse. Layout constraints are tested at 640×360 and
Steam Deck 1280×800 as well as desktop sizes.

### What Update now does

1. Resolves the configured update source and verifies its HTTPS URL policy.
1. Downloads `SHA256SUMS.txt` and the platform archive for this OS and CPU into a unique writable
   temporary folder. The temporary root prefers SDL's per-user data path, then platform temp folders
   (`/tmp`, `%TEMP%`, `%LOCALAPPDATA%`), the game data folder and the install folder.
1. Checks the archive URL allowlist, declared asset size and SHA-256 digest.
1. Safely extracts the archive into a fresh unique working folder. Traversal paths, absolute paths,
   drive or `:` names, links, unsupported entries, excessive counts, oversized files and
   decompression bombs are rejected.
1. Builds a merged install tree in one sibling staging folder (`INSTALL_DIR.update-staging`) while
   preserving user files (`saves/`, `mods/`, `mod-storage/`, `guides/`, `languages/`, `states/`,
   `cache/`, `bof3.toml`, `portable.txt` and logs). No recursive `.update-new` folders are created.
1. On Linux and macOS the launcher swaps the install and staging folders atomically while the game
   has not started. The previous install stays at `INSTALL_DIR.previous` for rollback. On Windows a
   small self-copied helper in the writable temp root waits for the launcher to exit, performs the
   same swap with rollback, cleans the temporary folder and starts the updated game. If a swap
   fails, the previous install is restored before the card reports failure.
1. Temporary staging and download folders are removed; stale `bof3-update-*`,
   `bof3-update-helper-*`, `.update-new` and old staging/backup siblings are bounded and cleaned. No
   administrator access is required. A read-only install parent or unavailable writable temp root
   produces a clear error and manual-installer fallback instead of a half-updated install.

To restore the saved previous install, use `bash install.sh --rollback` (or `install.ps1 -Rollback`
on Windows); it restores `INSTALL_DIR.previous`.

### Release channels and versioning

Releases are compared using **SemVer 2.0.0** precedence (numeric prerelease identifiers compare
numerically, so `0.14.0-rc.10` is newer than `0.14.0-rc.2`). Non-stable channels scan the recent
release feed, skip drafts, and pick the highest matching version rather than blindly taking the
first entry:

- **`stable`** (default): official full releases only.
- **`beta`** / **`dev`** / **`prerelease`**: includes release candidates and test builds, while
  still picking a newer stable release if one has already shipped.

Update behavior is read from `bof3.toml` by the launcher and by **System -> Updates**:

```toml
[system.updates]
check_automatically = true
prompt_enabled = true           # false: skip the prompt and continue unless auto_apply/content.auto_update applies
auto_apply = false              # true: apply available game/content updates without asking
show_changelog = true           # false: hide release notes from the startup card
prompt_timeout_seconds = 10     # auto-continue countdown; 0 waits forever
check_frequency_hours = 0       # minimum hours between automatic checks; 0 checks every startup
channel = "stable"              # stable, beta, dev, or prerelease
target = "auto"                 # auto matches the running platform
repository = "raulcorreia7/bof3-enhanced"
feed_url = ""                   # custom release JSON URL
download_base = ""              # custom release asset base URL
allow_custom_source = false     # explicit opt-in for non-official HTTPS sources
skip_version = ""               # release version skipped by automatic prompts
```

Empty `feed_url` and `download_base` values derive the official GitHub API and download URLs from
`repository` and `channel`. Any non-default repository, channel, feed URL or download base is
considered a custom source and requires `allow_custom_source = true`. Custom sources must be HTTPS;
URL validation rejects credentials, fragments, traversal and encoded traversal, and malformed
targets or channels. Default sources remain restricted to the project's GitHub repositories and
release asset hosts. `--set updates.key=value` and `--set content.key=value` overrides apply for
that launch, and `--config FILE` selects another settings file. The same update/prompt settings are
editable in **System → Updates** and documented in the generated TOML reference in
[Settings and controls](settings.md#toml-reference).

### Registered upstream content

The launcher can also update content files from a small registered manifest, not only the game
binary. Configure the manifest and update policy under `[system.content]`:

```toml
[system.content]
enabled = true
manifest_url = "https://github.com/raulcorreia7/bof3-enhanced/releases/latest/download/content-registry.toml"
manifest_file = ""              # local manifest path; requires allow_custom_source = true
allow_custom_source = false     # allow custom HTTPS sources outside the official allowlist
auto_update = false             # apply content-only updates without asking (updates.auto_apply applies all)
```

With empty `manifest_url` and `manifest_file`, the launcher looks for `content-registry.toml` beside
the executable. A remote manifest must be HTTPS and, by default, on the official GitHub release
allowlist; a custom HTTPS URL or local manifest requires
`system.content.allow_custom_source = true`. Content URLs are never accepted from arbitrary
command-line arguments or unregistered URLs: every download must appear in the manifest, pass the
same HTTPS/URL policy (official allowlist by default, explicit HTTPS opt-in for custom sources),
match its declared byte size and SHA-256, and is staged only after verification.

Example registry manifest (`content-registry.toml`):

```toml
version = 1

[[entries]]
id = "language-pack"
type = "pk4"                    # immutable file: pk4, file, archive, or files/loose list
revision = "2026-12-21"        # "version" is accepted as an alias
channel = "stable"              # optional filter matching updates.channel ("any" or omitted = all)
url = "https://github.com/raulcorreia7/bof3-mods/releases/download/languages/languages.zip"
size = 1048576
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
target_root = "install"         # install = game folder, data = settings/user data folder
target = "languages/languages.zip"

[[entries]]
id = "extra-guides"
type = "files"                  # "loose" is an alias; each file has its own URL/size/SHA-256
revision = "1"
target_root = "data"
target = "guides"               # base directory; file paths are relative to it

[[entries.files]]
path = "official-guide.md"
url = "https://content.example.org/guides/official-guide.md"
size = 2048
sha256 = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210"

[[entries]]
id = "locale-archive"
type = "archive"                # .zip, .tar.gz or .tgz; a single wrapper folder is stripped
revision = "3"
url = "https://github.com/raulcorreia7/bof3-enhanced/releases/download/content/locales.tar.gz"
size = 4096
sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
target_root = "install"
target = "languages"
```

The types define file replacement and cleanup:

- `file` and `pk4` install/replace one immutable file at `target`; `pk4` is installed as an opaque
  immutable pack file after size/SHA-256 verification.
- `files` (alias `loose`) install a list of immutable relative files under `target`, each verified
  individually.
- `archive` safely extracts a verified `.zip`, `.tar.gz` or `.tgz` into `target`; traversal,
  absolute/drive paths, links and oversized archives are rejected before staging.

Installed state is recorded in `content-state.toml` in the settings data folder as the owned entry
IDs, revisions, source digest and installed file paths/sizes/SHA-256 values. At check time the
launcher compares that state with the manifest and verifies existing owned files; only entries whose
revision, source digest, target/root or installed bytes changed are downloaded. Removed manifest
entries and files removed from a changed entry are deleted from the install/data roots, but only
when they were recorded as owned by the registry; unrelated user saves, mods, `mod-storage`,
settings, guides and language files are never deleted. Paths under `saves/`, `states/`, `crashes/`,
`mod-storage/`, configuration/log files and launcher/game binaries are rejected for registered
content targets.

Content jobs share the updater's unique writable temp roots and state machine phases. All selected
sources are downloaded, then size/SHA-256 verified, then extracted/copied into a fresh staging tree.
Installation is a transaction: each target is written to a same-directory temporary file and
atomically renamed (so cross-filesystem temp roots work), replaced files and stale owned files are
backed up under the temp work folder, and any failure rolls back every file and the state file.
Successful installations save `content-state.toml` atomically and remove backups/staging. When a
game self-update is also selected, content is applied first, the self-update staging copies the
updated tree, and a self-update failure rolls content back too; user data is preserved throughout.
Selected content sources/archives and downloadable mod packs (including optional 60fps opening movie
packs) are capped at 256 MiB, 4096 installed files and 1 GiB extracted bytes. Mod store updates
atomically replace installed `.zip` packs (cleaning any stale `bof3-<id>.zip` or legacy `.pk4` copy)
after SHA-256 and manifest validation. Custom mod catalogs support `https://`, `sftp://` (no
embedded password), `file://` (or local folder/file paths), and loopback `http://` sources through
`platform::net::ITransport` (`CURL::libcurl` where enabled, with platform fallbacks). Remote
plaintext `http://` sources, embedded SFTP passwords, symlinks, and path traversal are rejected.

### Integrity and signing status

The updater keeps the release pipeline's protections: HTTPS-only URLs restricted to the project's
GitHub repositories and release asset hosts for official sources, `SHA256SUMS.txt` SHA-256
verification, GitHub release attestations (`gh attestation verify` in installers), and the
SBOM/checksum release workflow. Detached Ed25519/minisign release signing still needs a release
keypair and CI secret, and is intentionally not replaced with a custom crypto scheme here. Until
that signing step is wired into the release pipeline, treat SHA-256 and GitHub provenance as the
current authenticity boundary and follow [Verifying downloads](verifying.md).

In-game, **System -> Updates** puts everything in one place:

- **Installed Build & Status**: live updater status alongside your Engine version and commit, Game
  module version/commit/ABI, and pinned Decomp commit.
- **Update Actions**: **Check for Updates**, **Update Now (Restart)**, **Stage for Next Launch**,
  and (when a version is currently skipped) **Clear Skipped Version**.
- **Preferences**: live **Release Channel** switching (takes effect immediately without restarting),
  automatic check/prompt/apply toggles, and registered content options.
- **Recovery & Advanced Sources**: **Verify Files**, **Force Reinstall / Repair**, and custom feed
  or repository overrides.

When an update is found in-game, a calm centered card (decoupled from internal game resolution and
scaled for Steam Deck 1280×800 readability) shows the version range, archive size, **SHA-256
Verified** badge, 3 concise highlights with an expandable **View Full Release Notes** disclosure,
and **Update & Restart**, **Remind Later**, and **Skip This Version**. During an active update, the
card transitions to a live progress bar with non-blocking **Cancel** and safe error fallback. The
launcher exposes the same verified flow from the command line via `--check-update` and
`--download-update`.

## Command-line update tools

The launcher owns update checks and downloads for scripts and advanced use:

```sh
bof3-launcher --check-update
bof3-launcher --download-update --out ~/Downloads
```

`--check-update` compares the running version with the release feed and prints the update status or
the release asset URL. `--download-update` downloads `SHA256SUMS.txt` and the archive for this OS
and CPU, verifies the digest and writes the archive atomically into `--out` (or the current folder).
Both commands use the same `[system.updates]` configuration and URL policy as the automatic launcher
flow. Install a downloaded archive with the one-line installer or re-run the installer to update in
place:

```sh
curl -fsSL https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.sh | bash
```

The installers save the previous install in `INSTALL_DIR.previous`; restore it with
`bash install.sh --rollback` (or `install.ps1 -Rollback` on Windows). On Linux the installer takes
the icon set and `bof3-enhanced.desktop` from the archive's bundled `steam/` directory, so clean
installs work offline; only older archives without `steam/` fall back to repository assets.

Automatic checks honor `updates.check_frequency_hours` using `update-check.txt` in the settings data
folder: 0 checks every startup; a positive value skips redundant automatic checks until the interval
elapses. Manual launcher update commands bypass that cache.

## Network implementation

There is no libcurl link dependency. `src/engine/platform/net/http_client_os.cpp` uses:

- **Linux/macOS:** the SDL3 process API to run the system `curl` binary (`--proto =https`, timeouts,
  size limit, manual redirects).
- **Windows:** WinHTTP with TLS, manual redirect handling and an explicit GitHub API user agent.

Redirects are followed up to five hops, but only to the project's GitHub release/API URLs and
GitHub's release asset hosts (`objects.githubusercontent.com`,
`release-assets.githubusercontent.com`, `github-releases.githubusercontent.com`). URL checks reject
non-HTTPS schemes, credentials, traversal and encoded traversal, and the `bof3-mods`,
`bof3-enhanced`, `bof3-classic` and `bof3-downloads` repositories are the only allowed GitHub
sources. GitHub API responses and release redirects require the API `Accept`/`User-Agent` headers
and preserve query strings; signed asset redirect URLs contain percent-encoded characters, so
traversal checks apply to the URL path only.

## Mods

Catalog refreshes and pack downloads/installs run on a background worker, so the game and menu stay
responsive while curl/WinHTTP is waiting; results are collected at the frame boundary and shown as
toasts. The in-game **System → Mod Store** uses the same HTTP client and allowlist:

1. Refreshes `https://github.com/raulcorreia7/bof3-mods/releases/latest/download/catalog.toml`
   (through GitHub's latest-release and asset redirects).
1. Lists compatible packs with version state: `NotInstalled`, `UpToDate`, `UpdateAvailable`,
   `Incompatible` (based on semver, API version and installed SHA-256).
1. **Install/Reinstall** downloads the pack from its catalog URL, verifies the catalog's SHA-256 and
   byte size, writes a temporary `.zip`, validates its manifest/archive, and atomically swaps it
   into `mods/`.
1. **Remove** deletes the installed `.zip` (and any legacy `.pk4`); **Update All** installs every
   compatible update in one step.

### Custom mod places

The official `bof3-mods` catalog is always loaded. Users can add their own catalog URLs with
`--mod-source URL` (repeatable) or the `[mods] catalog_urls` array in `bof3.toml`:

```toml
[mods]
catalog_urls = [
  "https://example.org/mods/catalog.toml",
  "https://mods.example.net/releases/latest/download/catalog.toml",
]
```

Custom catalogs must be a TOML array of strings; a single string is rejected. Custom catalogs and
their pack URLs must be HTTPS; the URL policy rejects credentials, traversal and fragments, while
any HTTPS host is accepted because the user explicitly supplied the source. Custom catalogs still
require every pack to match its declared size and SHA-256 before the same ZIP manifest validation
and atomic install run. Built-in catalog entries remain restricted to the project's GitHub release
hosts.

Manual installation is still supported: copy a trusted `.zip` (or legacy `.pk4`) pack beside the
settings file or the executable. Mods and settings are never replaced by a game update; the update
backup/rollback only swaps the installed game files.

## Universal component updater

The component updater (`src/engine/updater/component_updater.h`) uses the shared
`platform::net::ITransport` interface to update engine binaries, game modules (`game.so` /
`game.dylib` / `game.dll`), engine assets (fonts, shaders, locales), and `.zip` mod packs either
independently or in one atomic transaction.

### Component manifest format

Component manifests use unified base version `schema = 1` (or `schema_version = 1`):

```toml
schema = 1
channel = "stable"

[[components]]
id = "engine"
kind = "engine"
version = "0.7.0"
target = "linux-x64"
url = "bof3-enhanced"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"

[[components]]
id = "game-module"
kind = "game_module"
version = "0.7.0"
target = "linux-x64"
abi_version = 1
url = "game.so"
sha256 = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210"

[[components]]
id = "shaders"
kind = "assets"
version = "0.7.0"
url = "assets/shaders.tar.gz"
archive = true
sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"

[[components]]
id = "example-mod"
kind = "mod"
version = "1.0.0"
url = "mods/example-mod.zip"
destination = "example-mod.zip"
sha256 = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
```

Relative `url` values resolve against the manifest URI via `platform::net::ResolveRelativeUri`.
Custom sources support `https://`, loopback `http://`, `sftp://` (without embedded passwords), and
`file://` paths under `TransferPolicy::UserConfigured`.

### Safety guarantees

- Every component payload must pass SHA-256 verification before staging.
- Game module updates check `abi_version` against `runtime::kGameModuleABIVersion` and probe the
  staged shared library via `runtime::LoadedGameModule::Probe` before replacing the active module.
- Engine and asset updates reject protected user paths (`saves/`, `mods/`, `mod-storage/`,
  `guides/`, `states/`, `crashes/`, `cache/`, `bof3.toml`, `portable.txt`, logs, and state files).
- Engine and asset updates and `ExtractUpdateArchive` reject bundled 60fps opening movie assets
  (`opening-60fps*.zip`, `bof3-opening-60fps*.zip`, `opening-60fps*.pk4`, `bof3-opening-60fps*.pk4`,
  `opening-*.mpg`, `media/movies/*.mpg`), matching `tools/check_release_assets.py`.
- Overwritten files and stale `bof3-<id>.zip` / `.pk4` packs are backed up before replacement. Any
  failure during apply rolls back every file and restores `components-state.toml`.

## Build and module version metadata

Builds embed Engine version and commit, Game module version, commit, and ABI version (via
`runtime::GameModuleDescriptor`), and the pinned Decomp commit (`cmake/BuildCommit.cmake`,
`src/engine/core/build_info.h`). The active values appear in `--version`, `--build-info`,
`--doctor`, **System -> Updates -> Installed Build**, **Diagnostics -> Build & Modules**, and the
Dev Room **Diagnostics -> Build & modules** view.
