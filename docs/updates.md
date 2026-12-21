# Updates, downloads and mods

## Launcher updates

`bof3-launcher` is the normal entry point beside `bof3-enhanced`. It starts before the game window
and startup movie, checks the release feed, and launches the game immediately when the build is up
to date or the network is unavailable. Automatic check failures stay quiet and never hold up play.

When a newer release is available, the launcher shows a single update card over the game artwork:

- **Update now** downloads, verifies and installs the release, then starts the updated game.
- **Later** starts the current build without changing it. The choice is not remembered.
- If verification, extraction or installation fails, the card explains the problem in plain
  language with **Try Again** and **Later**. The current install is left usable and the technical
  detail appears as secondary text.

The card uses large focusable buttons and works with keyboard (`Left`/`Right` or `Tab`/`Shift+Tab`
to move, `Enter`/`Space` to confirm, `Escape` to choose Later), controller (D-pad/stick, bottom face
button or Start, right face button/Back) and mouse. Layout constraints are tested at 640×360 and
Steam Deck 1280×800 as well as desktop sizes.

### What Update now does

1. Resolves the configured update source and verifies its HTTPS URL policy.
1. Downloads `SHA256SUMS.txt` and the platform archive for this OS and CPU into a unique writable
   temporary folder. The temporary root prefers SDL's per-user data path, then platform temp
   folders (`/tmp`, `%TEMP%`, `%LOCALAPPDATA%`), the game data folder and the install folder.
1. Checks the archive URL allowlist, declared asset size and SHA-256 digest.
1. Safely extracts the archive into a fresh unique working folder. Traversal paths, absolute paths,
   drive or `:` names, links, unsupported entries, excessive counts, oversized files and
   decompression bombs are rejected.
1. Builds a merged install tree in one sibling staging folder (`INSTALL_DIR.update-staging`) while
   preserving user files (`saves/`, `mods/`, `guides/`, `languages/`, `states/`, `cache/`,
   `bof3.toml`, `portable.txt` and logs). No recursive `.update-new` folders are created.
1. On Linux and macOS the launcher swaps the install and staging folders atomically while the game
   has not started. The previous install stays at `INSTALL_DIR.previous` for rollback. On Windows a
   small self-copied helper in the writable temp root waits for the launcher to exit, performs the
   same swap with rollback, cleans the temporary folder and starts the updated game.
   If a swap fails, the previous install is restored before the card reports failure.
1. Temporary staging and download folders are removed; stale `bof3-update-*`,
   `bof3-update-helper-*`, `.update-new` and old staging/backup siblings are bounded and cleaned.
   No administrator access is required. A read-only install parent or unavailable writable temp
   root produces a clear error and manual-installer fallback instead of a half-updated install.

To restore the saved previous install, use `bash install.sh --rollback` (or
`install.ps1 -Rollback` on Windows); it restores `INSTALL_DIR.previous`.

### Configurable update source

Update behavior is read from `bof3.toml` by the launcher and by System → Updates:

```toml
[system.updates]
check_automatically = true
channel = "stable"              # stable (latest release) or prerelease (newest release)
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
release asset hosts. `--set updates.key=value` overrides apply for that launch, and
`--config FILE` selects another settings file.

### Integrity and signing status

The updater keeps the release pipeline's protections: HTTPS-only URLs restricted to the project's
GitHub repositories and release asset hosts for official sources, `SHA256SUMS.txt` SHA-256
verification, GitHub release attestations (`gh attestation verify` in installers), and the
SBOM/checksum release workflow. Detached Ed25519/minisign release signing still needs a release
keypair and CI secret, and is intentionally not replaced with a custom crypto scheme here. Until
that signing step is wired into the release pipeline, treat SHA-256 and GitHub provenance as the
current authenticity boundary and follow [Verifying downloads](verifying.md).

## Command-line update tools

The launcher owns update checks and downloads for scripts and advanced use:

```sh
bof3-launcher --check-update
bof3-launcher --download-update --out ~/Downloads
```

`--check-update` compares the running version with the release feed and prints the update status
or the release asset URL. `--download-update` downloads `SHA256SUMS.txt` and the archive for this
OS and CPU, verifies the digest and writes the archive atomically into `--out` (or the current
folder). Both commands use the same `[system.updates]` configuration and URL policy as the automatic
launcher flow. Install a downloaded archive with the one-line installer or re-run the installer to
update in place:

```sh
curl -fsSL https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.sh | bash
```

The installers save the previous install in `INSTALL_DIR.previous`; restore it with
`bash install.sh --rollback` (or `install.ps1 -Rollback` on Windows). On Linux the installer takes
the icon set and `bof3-enhanced.desktop` from the archive's bundled `steam/` directory, so clean
installs work offline; only older archives without `steam/` fall back to repository assets.

## Network implementation

There is no libcurl link dependency. `src/platform/net/http_client_os.cpp` uses:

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
   byte size, writes a temporary `.pk4`, validates its manifest/archive, and atomically swaps it
   into `mods/`.
1. **Remove** deletes the installed `.pk4`; **Update All** installs every compatible update in one
   step.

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
require every pack to match its declared size and SHA-256 before the same PK4 manifest validation
and atomic install run. Built-in catalog entries remain restricted to the project's GitHub release
hosts.

Manual installation is still supported: copy a trusted `.pk4` beside the settings file or the
executable. Mods and settings are never replaced by a game update; the update backup/rollback only
swaps the installed game files.
