import importlib.util
import io
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("recompress_archive", ROOT / "recompress_archive.py")
recompress_archive = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(recompress_archive)


class RecompressTests(unittest.TestCase):
    def test_tar_gz_is_recompressed_reproducibly(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "pkg-bof3-test.tar.gz"
            payload = b"repeatable release payload line\n" * 2000
            with tarfile.open(path, "w:gz", compresslevel=1) as archive:
                info = tarfile.TarInfo("pkg/README.md")
                info.size = len(payload)
                info.mtime = 0
                archive.addfile(info, io.BytesIO(payload))
            before = path.stat().st_size
            self.assertTrue(recompress_archive.recompress(path))
            self.assertLess(path.stat().st_size, before)
            with tarfile.open(path, "r:gz") as archive:
                self.assertEqual(archive.extractfile("pkg/README.md").read(), payload)
            first = path.read_bytes()
            self.assertFalse(recompress_archive.recompress(path))
            self.assertEqual(path.read_bytes(), first)

    def test_zip_uses_deflate_and_preserves_members(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "pkg-bof3-test.zip"
            payload = b"script line\n" * 3000
            with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_STORED) as archive:
                archive.writestr("pkg/script.luau", payload)
                archive.writestr("pkg/", b"")
            before = path.stat().st_size
            self.assertTrue(recompress_archive.recompress(path))
            self.assertLess(path.stat().st_size, before)
            with zipfile.ZipFile(path) as archive:
                self.assertEqual(archive.read("pkg/script.luau"), payload)
                self.assertIsNone(archive.testzip())

    def test_empty_archive_is_kept(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "empty.tar.gz"
            path.write_bytes(b"")
            self.assertFalse(recompress_archive.recompress(path))
            self.assertEqual(path.read_bytes(), b"")


if __name__ == "__main__":
    unittest.main()
