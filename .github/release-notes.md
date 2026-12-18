*Breath of Fire III*, natively, version {version}. You need your own copy of the US disc
(SLUS-00422) as a `.cue`/`.bin` image or an extracted folder; no game data ships here.

This is the Enhanced edition: the port with save states, rewind, fast-forward, widescreen,
filters and input rebinding. Full campaign coverage is incomplete. Original hardware timing,
every wide camera and 60 fps interpolation are unverified. Keep a separate save when testing mods.

Classic is released separately from the bof3-classic repository.

## Editions

| Edition      | Archive                                  | What it is                                                                                  |
| ------------ | ---------------------------------------- | ------------------------------------------------------------------------------------------- |
| **Enhanced** | `bof3-enhanced-<version>-<os>-<arch>`     | The port with save states, rewind, fast-forward, widescreen, filters and input rebinding.    |

Enhanced supports separately distributed profiles and scripts. Follow the instructions included with each pack.

Unpack the archive for your platform (Linux or macOS on x64 or arm64, Windows on x64) and run the binary with
the disc as its argument, or start it and drop the disc on its window. macOS builds need a Vulkan
loader (MoltenVK, for example from the Vulkan SDK) until it ships inside the app.

Verify a download with `sha256sum --check --ignore-missing SHA256SUMS.txt` and
`gh attestation verify <archive> --repo {repo}`. Releases also carry an attested SPDX SBOM
(`sbom.spdx.json`); see [Verifying downloads](docs/verifying.md) for details.
