*Breath of Fire III*, natively, version {version}. You need your own copy of the US disc
(SLUS-00422) as a `.cue`/`.bin` image or an extracted folder; no game data ships here.

This is the Enhanced edition: the port with fast-forward, widescreen, filters, audio mastering,
controller and touch support, and input rebinding. Keep a separate save when testing mods.

Classic is released separately from the bof3-classic repository.

## Platforms

| Platform | Asset | Notes |
| --- | --- | --- |
| **Linux x64 / Steam Deck** | `bof3-enhanced-{version}-linux-x64.tar.gz` | SteamOS 3.8 compatible (`glibc <= 2.41`), launcher, bundled icons and desktop entry |
| **Windows x64** | `bof3-enhanced-{version}-windows-x64.zip` | Self-contained PE32+ binaries and launcher |
| **macOS arm64** | `bof3-enhanced-{version}-macos-arm64.tar.gz` | Apple Silicon; requires a Vulkan loader (MoltenVK) for Vulkan mode |
| **Android (arm64-v8a / x86_64)** | `bof3-enhanced-<abi>-*.apk` | Material launcher with SAF disc import, save backup export, and mod import |

Unpack the archive for your platform and run `bof3-launcher` (or `bof3-enhanced`) with your disc
path, or drop your disc onto the window. On Linux/Steam Deck and macOS, `steam/install.sh` verifies
checksums and provenance attestations automatically.

Verify downloads with `sha256sum --check --ignore-missing SHA256SUMS.txt` and
`gh attestation verify <archive> --repo {repo}`. `SHA256SUMS.txt` covers every uploaded release
asset including the attested SPDX SBOM (`sbom.spdx.json`); see
[Verifying downloads](https://github.com/%7Brepo%7D/blob/main/docs/verifying.md) for details.
