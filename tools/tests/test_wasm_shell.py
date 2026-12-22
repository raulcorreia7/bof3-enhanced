"""Tests for the WebAssembly browser shell, sources.toml loader, CMake presets, and Makefile."""

from __future__ import annotations

import json
import re
import shutil
import subprocess
import tomllib
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent


class WASMShellAndDXTest(unittest.TestCase):
    def test_web_shell_files_exist_and_avoid_bundled_assets(self) -> None:
        web_dir = REPO_ROOT / "web"
        for name in (
            "index.html",
            "sources.js",
            "sources.toml.example",
            "shell.js",
            "styles.css",
            "README.md",
        ):
            self.assertTrue((web_dir / name).is_file(), f"missing web/{name}")

        self.assertFalse(
            (web_dir / "sources.toml").exists(), "web/sources.toml must stay untracked"
        )
        gitignore = (REPO_ROOT / ".gitignore").read_text(encoding="utf-8")
        self.assertIn("web/sources.toml", gitignore.splitlines())

        html = (web_dir / "index.html").read_text(encoding="utf-8")
        self.assertIn('id="canvas"', html)
        self.assertIn('id="load-progress"', html)
        self.assertIn('accept=".cue,.bin,.iso"', html)
        self.assertIn('accept=".mcr,.mcd,.srm,.bof3save"', html)
        self.assertIn('src="sources.js"', html)
        self.assertIn("{{{ SCRIPT }}}", html)

        js = (web_dir / "shell.js").read_text(encoding="utf-8")
        self.assertIn("IDBFS", js)
        self.assertIn("/disc", js)
        self.assertIn("/saves", js)
        self.assertIn("./sources.toml", js)

    def test_sources_toml_example_is_schema_one_with_placeholders_only(self) -> None:
        example_path = REPO_ROOT / "web" / "sources.toml.example"
        parsed = tomllib.loads(example_path.read_text(encoding="utf-8"))
        self.assertEqual(parsed.get("schema"), 1)
        for key in ("disc", "mods", "catalogs", "saves", "runtime"):
            self.assertIn(key, parsed)

        urls: list[str] = []
        if parsed["disc"].get("url"):
            urls.append(parsed["disc"]["url"])
        if parsed["disc"].get("manifest"):
            urls.append(parsed["disc"]["manifest"])
        for entry in parsed["mods"]:
            urls.append(entry["url"])
        for entry in parsed["catalogs"]:
            urls.append(entry["url"])
        for url in urls:
            self.assertTrue(
                url.startswith("https://example.invalid/"),
                f"expected placeholder URL in sources.toml.example, got: {url}",
            )

    def test_sources_js_enforces_strict_schema_one_via_node(self) -> None:
        node = shutil.which("node")
        if node is None:
            self.skipTest("node is not installed")
        script = r"""
const assert = require("node:assert/strict");
const fs = require("node:fs");
const crypto = require("node:crypto");
const sources = require("./web/sources.js");

(async () => {
  const exampleText = fs.readFileSync("./web/sources.toml.example", "utf8");
  const parsed = sources.parseSourcesTOML(exampleText);
  const ok = sources.validateSourcesConfig(parsed);
  assert.equal(ok.ok, true, ok.errors.join("; "));
  assert.equal(ok.config.schema, 1);
  assert.equal(ok.config.disc.cache, "indexeddb");
  assert.equal(ok.config.saves.backend, "idbfs");
  assert.equal(ok.config.runtime.renderer, "auto");

  for (const badSchema of [undefined, 0, 2, "1", true]) {
    const res = sources.validateSourcesConfig({ schema: badSchema });
    assert.equal(res.ok, false, "expected schema rejection for " + String(badSchema));
  }

  const badUrl = sources.validateSourcesConfig({
    schema: 1,
    disc: { url: "javascript:alert(1)" },
  });
  assert.equal(badUrl.ok, false);

  const badHash = sources.validateSourcesConfig({
    schema: 1,
    disc: { sha256: "not-a-hash" },
  });
  assert.equal(badHash.ok, false);

  const badKey = sources.validateSourcesConfig({ schema: 1, unexpected: true });
  assert.equal(badKey.ok, false);

  const payload = Buffer.from("bof3-sources-test");
  const digest = crypto.createHash("sha256").update(payload).digest("hex");
  assert.equal(await sources.verifySHA256(payload, digest), true);
  await assert.rejects(() => sources.verifySHA256(payload, "0".repeat(64)));

  const args = sources.buildRuntimeArgs({
    renderer: "webgl2",
    dev_mode: true,
    vanilla: true,
    locale: "ja",
  });
  assert.deepEqual(args, ["--vanilla", "--dev-mode", "--renderer", "webgl2", "--locale", "ja"]);
})().catch((err) => {
  console.error(err);
  process.exit(1);
});
"""
        proc = subprocess.run(
            [node, "-e", script],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr or proc.stdout)

    def test_cmake_presets_define_wasm_targets(self) -> None:
        data = json.loads((REPO_ROOT / "CMakePresets.json").read_text(encoding="utf-8"))
        configure_names = {entry["name"] for entry in data["configurePresets"]}
        build_names = {entry["name"] for entry in data["buildPresets"]}
        test_names = {entry["name"] for entry in data["testPresets"]}
        for preset in ("wasm-dev", "wasm-release"):
            self.assertIn(preset, configure_names)
            self.assertIn(preset, build_names)
            self.assertIn(preset, test_names)

        by_name = {entry["name"]: entry for entry in data["configurePresets"]}
        dev_vars = by_name["wasm-dev"]["cacheVariables"]
        self.assertEqual(dev_vars["BOF3_USE_LIBCURL"], "OFF")
        self.assertEqual(dev_vars["BOF3_RETROACHIEVEMENTS"], "OFF")
        self.assertEqual(dev_vars["BOF3_CLASSIC"], "OFF")

    def test_makefile_declares_universal_verbs(self) -> None:
        makefile = (REPO_ROOT / "Makefile").read_text(encoding="utf-8")
        targets = set(re.findall(r"^([a-z0-9-]+):(?!=)", makefile, re.MULTILINE))
        expected = {
            "help",
            "doctor",
            "setup",
            "sync",
            "dev",
            "build",
            "release",
            "run",
            "run-dev",
            "test",
            "test-asan",
            "test-rpi3",
            "test-steamdeck",
            "wasm-dev",
            "wasm-release",
            "test-wasm",
            "format",
            "lint",
            "check-fast",
            "check",
            "bench",
            "clean",
            "distclean",
        }
        missing = expected - targets
        self.assertEqual(missing, set(), f"Missing Makefile verbs: {sorted(missing)}")


if __name__ == "__main__":
    unittest.main()
