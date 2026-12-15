# Agent guidance

- Keep the workspace checkout clean. Develop in a worktree and push verified changes directly to
  Enhanced main. Decomp changes use a pull request in the Decomp repository.
- Keep `third_party/bof3-decomp` read-only (refresh upstream via `make sync`).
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
