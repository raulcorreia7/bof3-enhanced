# Updates, downloads and mods

## Checking and downloading the game

The Enhanced binary can ask GitHub for the newest published release and stage a verified archive:

```sh
bof3-enhanced --check-update
bof3-enhanced --download-update --out ~/Downloads
```

`--check-update` compares the running version with the latest release tag from the GitHub API and
prints the update status or the release asset URL. `--download-update` downloads `SHA256SUMS.txt`
and the archive for this OS and CPU, verifies the SHA-256 digest, and writes the archive atomically
into `--out` (or the current folder). It does not replace a running executable; install the staged
archive or re-run the one-line installer to update in place:

```sh
curl -fsSL https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.sh | bash
```

The installers save the previous install in `INSTALL_DIR.previous`; restore it with
`bash install.sh --rollback` (or `install.ps1 -Rollback` on Windows). The staged update is only
accepted when the archive comes from the `bof3-enhanced` release path and matches the release
checksum.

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
toasts. The in-game **Play → Mods → Mod Store** uses the same HTTP client and allowlist:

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

A single string remains accepted for migration and is split on whitespace or commas. Custom catalogs
and their pack URLs must be HTTPS; the URL policy rejects credentials, traversal and fragments,
while any HTTPS host is accepted because the user explicitly supplied the source. Custom catalogs
still require every pack to match its declared size and SHA-256 before the same PK4 manifest
validation and atomic install run. Built-in catalog entries remain restricted to the project's
GitHub release hosts.

Manual installation is still supported: copy a trusted `.pk4` beside the settings file or the
executable. Mods and settings are never replaced by a game update; the update backup/rollback only
swaps the installed game files.
