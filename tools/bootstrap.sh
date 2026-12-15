#!/usr/bin/env bash
# Fetches PsyZ and bof3-decomp at their pinned commits, and the SDL3 PsyZ builds against.
set -euo pipefail
cd "$(dirname "$0")/.."
if [ "${CI:-}" = "true" ]; then
  git submodule update --init --depth 1 third_party/psyz third_party/SDL third_party/bof3-decomp
else
  git submodule update --init third_party/psyz third_party/SDL third_party/bof3-decomp
fi
