# Updates, downloads and mods

## In-game updates (recommended)

Launch **Breath of Fire III Enhanced** normally. After the window and game are running, the port
checks GitHub for a newer release on a background worker, so startup and play never wait for the
network. Offline or failed checks stay quiet and do not interrupt the game.

Open **System → Updates** at any time to:

- turn **Check for Updates Automatically** on or off (`updates.check_automatically` in `bof3.toml`,
  on by default);
- choose **Check for Updates** manually and see the current status;
- choose **Update to `<version>`** when a release is available;
- **Skip This Version** to remember that release (`updates.skip_version`);
- choose **Restart to Update** once the verified update is staged.

When a newer release is found and not skipped, a themed update card appears only at a safe moment
(the title screen or while the overlay menu is open, never mid-battle). It shows the version and
release notes and offers **Update now**, **Later**, and **Skip this version**. Nothing is installed
until you choose **Update now**. **Later** hides that prompt for the current session; **Skip this
version** remembers the choice in `bof3.toml`. A manual check still shows the release even when it
was skipped.

### What Update now does

1. Downloads `SHA256SUMS.txt` and the archive for this OS and CPU on a background worker.
1. Verifies the archive URL is inside the GitHub release allowlist, checks the declared asset size,
   and rejects a SHA-256 mismatch.
1. Safely extracts the archive into a staging directory: unsafe paths (`..`, absolute paths, drive
   or `:` names), symbolic links, unsupported entries, excessive entry counts, oversized files and
   decompression bombs are rejected.
1. Builds a new install tree beside the current one, then replaces shipped binaries and docs while
   preserving `saves/`, `mods/`, `guides/`, `languages/` user files, `bof3.toml`, and logs. The
   previous install is kept at `INSTALL_DIR.previous`.
1. On Linux and macOS the swap happens immediately with rollback on failure; the game keeps running
   until you choose **Restart to update** or **Later**. On Windows a hidden post-exit helper waits
   for the game to close, swaps the prepared tree with backup/restore, and relaunches the game.

The progress card shows download, checksum verification, extraction and installation phases.
**Later** (or Back) hides the card for this session while a background job finishes; **System →
Updates** keeps the latest status. If a download, verification or install fails, the current install
remains usable and the card reports the failure with **Try Again** and **Later**. To restore an
older install after a completed update, use `bash install.sh --rollback` (or `install.ps1 -Rollback`
on Windows); it restores `INSTALL_DIR.previous`.

### Integrity and signing status

The updater keeps the release pipeline's existing protections: HTTPS-only URLs restricted to the
project's GitHub repositories and release asset hosts, `SHA256SUMS.txt` SHA-256 verification, GitHub
release attestations (`gh attestation verify` in installers), and the SBOM/checksum release
workflow. Detached Ed25519/minisign release signing still needs a release keypair and CI secret, and
is intentionally **not** replaced with a custom crypto scheme here. Until that signing step is wired
into the release pipeline, treat the SHA-256 + GitHub provenance checks as the current authenticity
boundary and follow [Verifying downloads](verifying.md).

## Command-line update tools

The in-game flow is the normal path; these commands remain for scripts and advanced use. They stage
verified archives and never replace a running executable:

```sh
bof3-enhanced --check-update
bof3-enhanced --download-update --out ~/Downloads
```

`--check-update` compares the running version with the latest release tag from the GitHub API and
prints the update status or the release asset URL. `--download-update` downloads `SHA256SUMS.txt`
and the archive for this OS and CPU, verifies the digest and writes the archive atomically into
`--out` (or the current folder). Install the staged archive with the one-line installer, or re-run
the same one-line line to update in place:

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

### Background worker shutdown

Update checks, downloads and staging run on a background worker so the frame loop never waits for
HTTP timeouts. Closing the game or leaving the session stops the worker without blocking: queued
jobs are dropped and an in-flight job finishes on a detached thread that owns shared worker state.
Late results are discarded after shutdown, and callbacks capture only value data such as the install
directory, never the session or overlay objects.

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
