"""Tests for the WebAssembly browser shell, sources.toml loader, archive extractor, and Makefile."""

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
            "archive_extractor.js",
            "sources.toml.example",
            "shell.js",
            "styles.css",
            "README.md",
        ):
            self.assertTrue((web_dir / name).is_file(), f"missing web/{name}")

        self.assertFalse(
            (web_dir / "shell_main.c").exists(),
            "web/shell_main.c stub must stay deleted in favor of real wasm-web build",
        )
        self.assertFalse(
            (web_dir / "sources.toml").exists(), "web/sources.toml must stay untracked"
        )
        gitignore = (REPO_ROOT / ".gitignore").read_text(encoding="utf-8")
        self.assertIn("web/sources.toml", gitignore.splitlines())

        html = (web_dir / "index.html").read_text(encoding="utf-8")
        self.assertIn('id="canvas"', html)
        self.assertIn('id="disc-folder-btn"', html)
        self.assertIn('id="disc-folder-input"', html)
        self.assertIn("webkitdirectory", html)
        self.assertIn('id="load-progress"', html)
        self.assertIn('accept=".7z,.zip,.cue,.bin,.iso,.bfs"', html)
        self.assertIn('accept=".mcr,.mcd,.srm,.bof3save"', html)
        self.assertIn('src="sources.js"', html)
        self.assertIn('src="archive_extractor.js"', html)
        self.assertIn("{{{ SCRIPT }}}", html)

        js = (web_dir / "shell.js").read_text(encoding="utf-8")
        self.assertIn("IDBFS", js)
        self.assertIn("/disc", js)
        self.assertIn("/saves", js)
        self.assertIn("./sources.toml", js)
        self.assertIn("BOF3ArchiveExtractor", js)
        self.assertIn("showDirectoryPicker", js)
        self.assertIn("webkitGetAsEntry", js)
        self.assertIn("callMain", js)
        self.assertIn("resumeWebAudio", js)
        self.assertIn("noInitialRun: true", js)

        dockerfile = (REPO_ROOT / "tools" / "web.Dockerfile").read_text(encoding="utf-8")
        self.assertIn("wasm-web", dockerfile)
        self.assertIn("bof3-enhanced", dockerfile)
        self.assertNotIn("shell_main.c", dockerfile)

        workflow = (REPO_ROOT / ".github" / "workflows" / "web-image.yml").read_text(
            encoding="utf-8"
        )
        self.assertIn("submodules: false", workflow)
        self.assertIn(
            "git submodule update --init --depth 1 third_party/psyz third_party/SDL third_party/bof3-decomp",
            workflow,
        )

    def test_sources_toml_example_is_schema_one_with_placeholders_only(self) -> None:
        example_path = REPO_ROOT / "web" / "sources.toml.example"
        parsed = tomllib.loads(example_path.read_text(encoding="utf-8"))
        self.assertEqual(parsed.get("schema"), 1)
        for key in ("disc", "mods", "catalogs", "saves", "runtime"):
            self.assertIn(key, parsed)
        for disc_key in ("format", "entry_cue", "extractor_wasm_url", "cache"):
            self.assertIn(disc_key, parsed["disc"])

        urls: list[str] = []
        for field in ("url", "manifest", "extractor_wasm_url"):
            if parsed["disc"].get(field):
                urls.append(parsed["disc"][field])
        for entry in parsed["mods"]:
            urls.append(entry["url"])
        for entry in parsed["catalogs"]:
            urls.append(entry["url"])
        for url in urls:
            self.assertTrue(
                url.startswith("https://example.invalid/"),
                f"expected placeholder URL in sources.toml.example, got: {url}",
            )

    def test_sources_and_archive_extractor_via_node(self) -> None:
        node = shutil.which("node")
        if node is None:
            self.skipTest("node is not installed")
        script = r"""
const assert = require("node:assert/strict");
const fs = require("node:fs");
const crypto = require("node:crypto");
const zlib = require("node:zlib");
const sources = require("./web/sources.js");
const extractor = require("./web/archive_extractor.js");

function makeMemoryFS() {
  const files = new Map();
  const dirs = new Set(["/"]);
  return {
    files,
    dirs,
    analyzePath(p) {
      return { exists: dirs.has(p) || files.has(p) };
    },
    mkdir(p) {
      dirs.add(p);
    },
    mkdirTree(p) {
      let cur = "";
      for (const part of p.split("/").filter(Boolean)) {
        cur += "/" + part;
        dirs.add(cur);
      }
    },
    writeFile(p, bytes) {
      files.set(p, new Uint8Array(bytes));
    },
    readFile(p) {
      if (!files.has(p)) throw new Error("ENOENT: " + p);
      return files.get(p);
    },
    readdir(p) {
      const prefix = p === "/" ? "/" : p + "/";
      const names = new Set();
      for (const k of [...dirs, ...files.keys()]) {
        if (k === p || !k.startsWith(prefix)) continue;
        names.add(k.slice(prefix.length).split("/")[0]);
      }
      return [".", "..", ...names];
    },
    stat(p) {
      return { mode: dirs.has(p) ? 0o040755 : 0o100644, isDir: dirs.has(p) };
    },
    isDir(mode) {
      return (mode & 0o170000) === 0o040000;
    },
  };
}

function buildZip(items) {
  const localParts = [];
  const centralParts = [];
  let offset = 0;
  for (const item of items) {
    const nameBuf = Buffer.from(item.name, "utf8");
    const raw = Buffer.from(item.data);
    const compressed = item.deflate ? zlib.deflateRawSync(raw) : raw;
    const method = item.deflate ? 8 : 0;

    const lfh = Buffer.alloc(30);
    lfh.writeUInt32LE(0x04034b50, 0);
    lfh.writeUInt16LE(20, 4);
    lfh.writeUInt16LE(method, 8);
    lfh.writeUInt32LE(compressed.length, 18);
    lfh.writeUInt32LE(raw.length, 22);
    lfh.writeUInt16LE(nameBuf.length, 26);
    localParts.push(lfh, nameBuf, compressed);

    const cdh = Buffer.alloc(46);
    cdh.writeUInt32LE(0x02014b50, 0);
    cdh.writeUInt16LE(20, 4);
    cdh.writeUInt16LE(20, 6);
    cdh.writeUInt16LE(method, 10);
    cdh.writeUInt32LE(compressed.length, 20);
    cdh.writeUInt32LE(raw.length, 24);
    cdh.writeUInt16LE(nameBuf.length, 28);
    cdh.writeUInt32LE(offset, 42);
    centralParts.push(cdh, nameBuf);

    offset += lfh.length + nameBuf.length + compressed.length;
  }
  const cdSize = centralParts.reduce((s, b) => s + b.length, 0);
  const eocd = Buffer.alloc(22);
  eocd.writeUInt32LE(0x06054b50, 0);
  eocd.writeUInt16LE(items.length, 8);
  eocd.writeUInt16LE(items.length, 10);
  eocd.writeUInt32LE(cdSize, 12);
  eocd.writeUInt32LE(offset, 16);
  return new Uint8Array(Buffer.concat([...localParts, ...centralParts, eocd]));
}

(async () => {
  const exampleText = fs.readFileSync("./web/sources.toml.example", "utf8");
  const parsed = sources.parseSourcesTOML(exampleText);
  const ok = sources.validateSourcesConfig(parsed);
  assert.equal(ok.ok, true, ok.errors.join("; "));
  assert.equal(ok.config.schema, 1);
  assert.equal(ok.config.disc.format, "auto");
  assert.equal(ok.config.disc.cache, "indexeddb");
  assert.equal(ok.config.saves.backend, "idbfs");
  assert.equal(ok.config.runtime.renderer, "auto");

  const opfsCfg = sources.validateSourcesConfig({
    schema: 1,
    disc: {
      url: "https://example.invalid/disc.7z",
      format: "7z",
      entry_cue: "Sub/Game.cue",
      extractor_wasm_url: "https://example.invalid/7zz.js",
      cache: "opfs",
    },
  });
  assert.equal(opfsCfg.ok, true, opfsCfg.errors.join("; "));
  assert.equal(opfsCfg.config.disc.cache, "opfs");
  assert.equal(opfsCfg.config.disc.format, "7z");

  for (const badSchema of [undefined, 0, 2, "1", true]) {
    const res = sources.validateSourcesConfig({ schema: badSchema });
    assert.equal(res.ok, false);
  }
  assert.equal(sources.validateSourcesConfig({ schema: 1, disc: { format: "rar" } }).ok, false);
  assert.equal(sources.validateSourcesConfig({ schema: 1, disc: { entry_cue: "../bad.cue" } }).ok, false);
  assert.equal(sources.validateSourcesConfig({ schema: 1, disc: { url: "javascript:alert(1)" } }).ok, false);
  assert.equal(sources.validateSourcesConfig({ schema: 1, disc: { sha256: "not-a-hash" } }).ok, false);
  assert.equal(sources.validateSourcesConfig({ schema: 1, unexpected: true }).ok, false);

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

  // Path traversal rejection.
  for (const badPath of ["../escape.bin", "/abs/disc.iso", "a/../../b.cue", "C:\\disc.bin"]) {
    assert.throws(() => extractor.sanitizeArchivePath(badPath));
  }

  // Real .zip deflate extraction + case-insensitive .cue resolution.
  const cueText = 'FILE "GAME.BIN" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n';
  const zipBytes = buildZip([
    { name: "Disc/game.cue", data: cueText, deflate: true },
    { name: "Disc/game.bin", data: Buffer.alloc(64, 0x2a), deflate: true },
  ]);
  const zipHash = crypto.createHash("sha256").update(zipBytes).digest("hex");
  const vfs1 = makeMemoryFS();
  const cacheMap = new Map();
  const cacheStore = {
    async get(k) { return cacheMap.get(k) || null; },
    async put(k, v) { cacheMap.set(k, v); },
  };
  const zipMount = await extractor.extractAndMountDisc({
    bytes: zipBytes,
    name: "game.zip",
    sha256: zipHash,
    cacheStore,
    fs: vfs1,
  });
  assert.equal(zipMount.format, "zip");
  assert.equal(zipMount.cuePath, "/disc/Disc/game.cue");
  assert.equal(zipMount.tracks.length, 1);
  assert.equal(zipMount.tracks[0].path, "/disc/Disc/game.bin");
  assert.equal(zipMount.fromExtractedCache, false);

  // Cache hit on same SHA-256.
  const vfs2 = makeMemoryFS();
  const zipMount2 = await extractor.extractAndMountDisc({
    bytes: zipBytes,
    name: "game.zip",
    sha256: zipHash,
    cacheStore,
    fs: vfs2,
  });
  assert.equal(zipMount2.fromExtractedCache, true);

  // SHA-256 mismatch rejection.
  await assert.rejects(() =>
    extractor.extractAndMountDisc({
      bytes: zipBytes,
      name: "game.zip",
      sha256: "f".repeat(64),
      cacheStore,
      fs: makeMemoryFS(),
    })
  );

  // Missing .cue track rejection.
  const badCueZip = buildZip([{ name: "bad.cue", data: 'FILE "missing.bin" BINARY\n', deflate: false }]);
  await assert.rejects(
    () => extractor.extractAndMountDisc({ bytes: badCueZip, name: "bad.zip", cacheMode: "none", fs: makeMemoryFS() }),
    /CUE track not found/
  );

  // ZIP traversal rejection.
  const evilZip = buildZip([{ name: "../escape.bin", data: Buffer.from("nope"), deflate: false }]);
  await assert.rejects(() => extractor.extractZipEntries(evilZip));

  // Real .7z header + pluggable extract() adapter + cache-hit-once verification.
  const fake7z = new Uint8Array([...extractor.SEVEN_ZIP_MAGIC, 0x00, 0x04, 0x00, 0x00]);
  let extractCalls = 0;
  const adapter7z = {
    async extract() {
      extractCalls += 1;
      return [
        { path: "track.bin", data: new Uint8Array(32).fill(7) },
      ];
    },
  };
  const szMount1 = await extractor.extractAndMountDisc({
    bytes: fake7z,
    name: "disc.7z",
    adapter: adapter7z,
    cacheStore,
    fs: makeMemoryFS(),
  });
  assert.equal(szMount1.format, "7z");
  assert.equal(szMount1.cuePath, "/disc/auto.cue");
  assert.equal(extractCalls, 1);

  const szMount2 = await extractor.extractAndMountDisc({
    bytes: fake7z,
    name: "disc.7z",
    adapter: adapter7z,
    cacheStore,
    fs: makeMemoryFS(),
  });
  assert.equal(szMount2.fromExtractedCache, true);
  assert.equal(extractCalls, 1);

  // Emscripten 7z-wasm { FS, callMain } adapter path.
  const emFs = makeMemoryFS();
  const szWasmEntries = await extractor.extract7zEntries(fake7z, {
    adapter: {
      async createModule() {
        return {
          FS: emFs,
          callMain(argv) {
            assert.equal(argv[0], "x");
            emFs.mkdirTree("/out/sub");
            emFs.writeFile("/out/sub/disc.iso", new Uint8Array(16).fill(3));
            return 0;
          },
        };
      },
    },
  });
  assert.equal(szWasmEntries.length, 1);
  assert.equal(szWasmEntries[0].path, "sub/disc.iso");

  // Corrupt 7z signature rejection.
  await assert.rejects(
    () => extractor.extract7zEntries(new Uint8Array([1, 2, 3, 4, 5, 6]), { adapter: adapter7z }),
    /signature/
  );

  // .bfs pass-through.
  const bfsBytes = new Uint8Array([0x42, 0x46, 0x53, 0x31]);
  const bfsMount = await extractor.extractAndMountDisc({
    bytes: bfsBytes,
    name: "disc.bfs",
    cacheMode: "none",
    fs: makeMemoryFS(),
  });
  assert.equal(bfsMount.format, "bfs");
  assert.equal(bfsMount.bfsPath, "/disc/disc.bfs");
  assert.equal(bfsMount.cuePath, null);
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
        for preset in ("wasm-dev", "wasm-release", "wasm-web"):
            self.assertIn(preset, configure_names)
            self.assertIn(preset, build_names)
        for preset in ("wasm-dev", "wasm-release"):
            self.assertIn(preset, test_names)

        by_name = {entry["name"]: entry for entry in data["configurePresets"]}
        dev_vars = by_name["wasm-dev"]["cacheVariables"]
        self.assertEqual(dev_vars["BOF3_USE_LIBCURL"], "OFF")
        self.assertEqual(dev_vars["BOF3_RETROACHIEVEMENTS"], "OFF")
        self.assertEqual(dev_vars["BOF3_CLASSIC"], "OFF")

        web_vars = by_name["wasm-web"]["cacheVariables"]
        self.assertEqual(web_vars["BOF3_GAME"], "ON")
        self.assertEqual(web_vars["BOF3_SDL"], "ON")
        self.assertEqual(web_vars["BOF3_ENHANCED"], "ON")
        self.assertEqual(web_vars["BOF3_CLASSIC"], "OFF")
        self.assertEqual(web_vars["BOF3_SIM"], "OFF")
        self.assertEqual(web_vars["BOF3_PK4"], "OFF")
        self.assertEqual(web_vars["BOF3_RETROACHIEVEMENTS"], "OFF")
        self.assertEqual(web_vars["BOF3_WASM_THREADS"], "OFF")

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
