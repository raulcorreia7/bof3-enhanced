# Verifying downloads

Releases are built by the `release` workflow, which prefers configured self-hosted runners and falls
back to GitHub-hosted runners when the matching `SELF_HOSTED_*_RUNNER` variable is empty. Each
archive has a SHA-256 checksum, a Sigstore build-provenance attestation, and an attested SPDX SBOM.

## Checksums

Download `SHA256SUMS.txt` beside the archive, then check it:

```sh
sha256sum --check --ignore-missing SHA256SUMS.txt
```

On macOS use `shasum -a 256 <archive>` and compare it with the entry in `SHA256SUMS.txt`. The
one-line installers check the archive against `SHA256SUMS.txt` before unpacking it.

## Build provenance

The attestation pins the archive digest to the `release` workflow at the release tag:

```sh
gh attestation verify bof3-enhanced-0.6.0-linux-x64.tar.gz \
  --repo raulcorreia7/bof3-enhanced \
  --signer-workflow raulcorreia7/bof3-enhanced/.github/workflows/release.yml \
  --source-ref refs/tags/v0.6.4
```

Use the archive name and tag you downloaded. The command fails if the file was modified, came from
another workflow or repository, or lacks an attestation. Releases before v0.3.0 have no
attestations.

To check offline, download the bundle beside the archive and pass it with `--bundle`:

```sh
gh attestation download bof3-enhanced-0.6.0-linux-x64.tar.gz --repo raulcorreia7/bof3-enhanced
gh attestation verify bof3-enhanced-0.6.0-linux-x64.tar.gz \
  --repo raulcorreia7/bof3-enhanced \
  --bundle sha256:<digest>.jsonl
```

When the GitHub CLI is signed in, the one-line installers run the provenance check before unpacking.

## SBOM

Each release publishes `sbom.spdx.json` generated with [Syft](https://github.com/anchore/syft) and
attests it for the same archives:

```sh
gh attestation verify bof3-enhanced-0.6.0-linux-x64.tar.gz \
  --repo raulcorreia7/bof3-enhanced \
  --predicate-type https://spdx.dev/Document
```

## Immutable releases

Published releases are immutable: the tag and assets cannot be changed or deleted. Compare the
archive from any mirror against the asset digest on the release page before trusting it.
