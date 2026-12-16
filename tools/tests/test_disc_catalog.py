"""Synthetic metadata for native game disc profiles."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import disc_catalog  # noqa: E402

SHA1 = "abcd" * 10


class DiscCatalogTest(unittest.TestCase):
    def setUp(self) -> None:
        self.files = [
            {"path": f"BIN/F{i}.EMI", "lba": 100 + i, "size": 2048, "sha1": SHA1} for i in range(10)
        ]
        track = {"number": 1, "type": "MODE2/2352", "size": (100 + len(self.files)) * 2352}
        self.manifest = {
            "disc": {"region": "NTSC-U", "serial": "SLUS-00422", "tracks": [track]},
            "iso": {"files": self.files},
        }

    def test_slot_order_normalization_and_extracted_sizes(self) -> None:
        # 149504 bytes fit both 64 raw sectors and 73 ordinary sectors.
        self.files[0].update(path=r"\bin\z.str;1", lba=10, size=2336, sha1=SHA1.upper())
        self.files[1].update(path="a.emi", lba=11, size=149504)
        self.files[2].update(path="SMALL.CNF", lba=84, size=70)
        self.files.reverse()
        entries = disc_catalog.catalog(self.manifest)
        self.assertEqual(entries[-1], disc_catalog.Entry("BIN/Z.STR", 10, 2336, SHA1, True))
        self.assertEqual(entries[-2], disc_catalog.Entry("A.EMI", 11, 149504, SHA1, False))
        self.assertEqual(entries[-3].size, 70)
        serial, boot = disc_catalog.identity(self.manifest["disc"])
        header = disc_catalog.render(entries, serial, boot)
        self.assertIn(f'{{"BIN/Z.STR", 10U, 2336U, "{SHA1}", true}}', header)
        self.assertIn(f'{{"A.EMI", 11U, 149504U, "{SHA1}", false}}', header)
        self.assertEqual(
            header, disc_catalog.render(disc_catalog.catalog(self.manifest), serial, boot)
        )

    def test_disc_identity_is_profile_specific(self) -> None:
        disc = self.manifest["disc"] | {"region": "PAL", "serial": "SLES-01304"}
        self.assertEqual(disc_catalog.identity(disc), ("SLES-01304", "SLES_013.04"))
        self.assertEqual(len(disc_catalog.catalog(self.manifest | {"disc": disc})), 10)
        with self.assertRaisesRegex(ValueError, "serial"):
            disc_catalog.catalog(self.manifest | {"disc": disc | {"serial": "other"}})
        self.files.clear()
        with self.assertRaisesRegex(ValueError, "ISO files"):
            disc_catalog.catalog(self.manifest)

    def test_duplicate_normalized_path(self) -> None:
        self.files[1]["path"] = r"bin\f0.emi;1"
        with self.assertRaisesRegex(ValueError, "duplicate ISO path"):
            disc_catalog.catalog(self.manifest)

    def test_limit_is_the_data_track(self) -> None:
        tracks = self.manifest["disc"]["tracks"]
        tracks.append({"number": 2, "type": "AUDIO", "size": 2352})
        self.files[-1]["size"] += 1
        with self.assertRaisesRegex(ValueError, "exceeds data track"):
            disc_catalog.catalog(self.manifest)
        tracks[0]["size"] += 1
        with self.assertRaisesRegex(ValueError, "invalid data track size"):
            disc_catalog.catalog(self.manifest)

    def test_duplicate_lba_or_overlap(self) -> None:
        first = self.files[0]
        for change in ({"lba": 101}, {"size": 2049}, {"path": "A.STR", "size": 4672}):
            with self.subTest(change=change), self.assertRaisesRegex(ValueError, "overlap"):
                self.files[0] = first | change
                disc_catalog.catalog(self.manifest)

    def test_invalid_file_fields(self) -> None:
        last = self.files[-1]
        for change in (
            {"path": "../A.EMI"},
            {"path": "BIN//A.EMI"},
            {"path": 'A".EMI'},
            {"path": "BAD.STR"},
            {"sha1": "0" * 39},
            {"sha1": "g" * 40},
            {"size": 0},
            {"size": 1 << 32},
            {"lba": True},
            {"lba": -1},
            {"lba": 0xFFFFFFFF},
        ):
            with self.subTest(change=change), self.assertRaises(ValueError):
                self.files[-1] = last | change
                disc_catalog.catalog(self.manifest)
