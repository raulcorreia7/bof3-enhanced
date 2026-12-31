# Security policy

Report a vulnerability privately: open the repository's Security tab and choose
[Report a vulnerability](https://github.com/raulcorreia7/bof3-enhanced/security/advisories/new).
Do not open a public issue for it. Include the affected file or command and the steps to reproduce.
Do not attach game data.

## Scope

The disc, save-state, mod archive, Luau script sandbox, and updater paths read untrusted files and network responses. Sandbox escapes, path traversal, out-of-bounds access, and arbitrary file writes are in scope.

## Supported versions

The latest release and `main`.
