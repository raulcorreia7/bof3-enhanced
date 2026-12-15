#!/usr/bin/env bash
# Fetches PsyZ and bof3-decomp at their pinned commits, and the SDL3 PsyZ builds against.
# All other required third-party sources (incl. stb_image, libzip, lz4, luau, toml++) are vendored
# in third_party/ (see third_party/vendor.toml); spdlog and PhysFS are optional with built-in fallbacks.
set -euo pipefail
cd "$(dirname "$0")/.."
if [ "${CI:-}" = "true" ]; then
  git submodule update --init --depth 1 third_party/psyz third_party/SDL third_party/bof3-decomp
else
  git submodule update --init third_party/psyz third_party/SDL third_party/bof3-decomp
fi
