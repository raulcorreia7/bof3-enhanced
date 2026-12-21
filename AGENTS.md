# Agent guidance

- Keep the workspace checkout clean. Work in your own topic branch and worktree, never in a
  shared `main` or `enhanced` checkout. Decomp changes use a pull request in the Decomp repository.
  Never leak the private workspace repository into public repositories.
- Keep `third_party/bof3-decomp` read-only (refresh upstream via `make sync`).
- Retail game fixes go to `bof3-decomp` `main` as a pull request first, then sync through
  `bof3-decomp` `enhanced` into Enhanced. Mods target Enhanced and base hook/mod work on the
  `enhanced` branch or an Enhanced worktree; pack sources live in `bof3-modpacks` and releases in
  `bof3-mods`.
- Author commits and PRs as the repository owner only; omit `Co-authored-by` trailers.
- Run tests silently with `SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy`.
- Pass `make format CHECK=1`, `cmake --build --preset linux-x64 -j`,
  `cmake --build --preset linux-x64 --target all_verify_interface_header_sets -j`,
  `ctest --preset linux-x64 --output-on-failure`, and `make lint` before reporting done.
- When touching rendering, overlays, input, or boot/gameplay paths, capture and visually inspect
  offscreen Vulkan screenshots (`--headless --shot ...`) against a real disc image.
- Code comments and docstrings (C, C++, Luau, Python) must explain **what** a symbol or invariant
  does in domain terms (and **why** where non-obvious), never narrating **how** the code works
  step-by-step.
- Follow [CONTRIBUTING.md](CONTRIBUTING.md) for engineering rules and checks.
