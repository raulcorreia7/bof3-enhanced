import hashlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import speedrun  # noqa: E402


class SpeedrunGateTest(unittest.TestCase):
    def test_exact_bytes_required(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            expected = {"game.bin": (3, hashlib.sha1(b"abc").hexdigest())}
            path = root / "game.bin"
            with self.assertRaises(ValueError):
                speedrun.verify_artifacts(root, expected)
            path.write_bytes(b"abc")
            self.assertEqual(
                speedrun.verify_artifacts(root, expected), {"game.bin": expected["game.bin"][1]}
            )
            path.write_bytes(b"abd")
            with self.assertRaises(ValueError):
                speedrun.verify_artifacts(root, expected)
            path.write_bytes(b"abcd")
            with self.assertRaises(ValueError):
                speedrun.verify_artifacts(root, expected)

    @patch.object(speedrun, "git_output")
    def test_checkout_fails_closed(self, git):
        git.side_effect = ["wrong"]
        with self.assertRaises(ValueError):
            speedrun.verify_checkout(Path("."))
        git.side_effect = [speedrun.DECOMP_COMMIT, " M src/game.c"]
        with self.assertRaises(ValueError):
            speedrun.verify_checkout(Path("."))
        git.side_effect = [speedrun.DECOMP_COMMIT, ""]
        speedrun.verify_checkout(Path("."))

    @patch.object(speedrun, "verify_checkout")
    @patch.object(speedrun.subprocess, "run")
    def test_require_all_images_and_recheck_after_rebuild(self, run, checkout):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            hashes = root / "build" / "classic-verify" / "images.sha1"
            hashes.parent.mkdir(parents=True)
            hashes.write_text("image\n" * 427)
            with self.assertRaisesRegex(ValueError, "428"):
                speedrun.build_matching(root)
            self.assertEqual(run.call_args.args[0][-1], "check")

            hashes.write_text("image\n" * 428)
            checkout.side_effect = [None, ValueError("dirty after rebuild")]
            with self.assertRaisesRegex(ValueError, "dirty after rebuild"):
                speedrun.build_matching(root)
            self.assertEqual(run.call_args.args[0][-1], "disc")

    @patch.object(speedrun.subprocess, "Popen")
    def test_timer_requires_verified_media(self, launch):
        names = list(speedrun.ARTIFACTS)
        self.assertEqual(len(names), 3)
        expected = {name: (3, hashlib.sha1(b"abc").hexdigest()) for name in names}
        with tempfile.TemporaryDirectory() as folder, patch.dict(speedrun.ARTIFACTS, expected):
            args = ["--disc-dir", folder, "--timer", sys.executable]
            for name in names:
                (Path(folder) / name).write_bytes(b"abc")
            last = Path(folder) / names[-1]
            last.write_bytes(b"abd")
            with patch("sys.stderr", io.StringIO()), self.assertRaises(SystemExit) as failure:
                speedrun.main(args)
            self.assertEqual(failure.exception.code, 1)
            launch.assert_not_called()

            last.write_bytes(b"abc")
            with patch("sys.stdout", new_callable=io.StringIO) as output:
                speedrun.main(args)
            receipt = json.loads(output.getvalue())
            self.assertEqual(receipt["serial"], "SLUS-00422")
            self.assertTrue(receipt["retail_media"])
            self.assertEqual(list(receipt["sha1"]), names)
            launch.assert_called_once_with([str(Path(sys.executable).resolve())])


if __name__ == "__main__":
    unittest.main()
