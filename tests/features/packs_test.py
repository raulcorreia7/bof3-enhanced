"""Generate disposable PK4s with the standard library, independently of libzip."""

import hashlib
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

from pack_fixture import write_zip


def main() -> None:
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        write_zip(
            root / "base.pk4",
            {
                "profile.toml": "schema_version = 2\n[display.window]\nwidth = 640\n",
                "data/file.emi": b"\x00\x01\xff",
                "scripts/win.luau": "--!strict\nreturn function(v) return 1, 2 end",
                "large.luau": b"x" * (12 * 1024 + 1),
                "large.toml": b"x" * (1024 * 1024 + 1),
                "nul.toml": b"\x00",
            },
        )
        write_zip(
            root / "override.pk4",
            {
                "PROFILE.toml": 'schema_version = 2\n[display.window]\nwidth = 800\n'
                '[disc]\npath = "disc"\n[saves]\ncard1 = "other"\n'
            },
            compression=zipfile.ZIP_DEFLATED,
        )
        write_zip(root / "clash.pk4", {"data/x": "first", "DATA\\X": "second"})
        write_zip(root / "escape.pk4", {"data/../x": "bad"})
        write_zip(
            root / "bomb.pk4",
            {"profile.toml": b"\x00" * (4 * 1024 * 1024)},
            compression=zipfile.ZIP_DEFLATED,
        )
        (root / "disc/BIN").mkdir(parents=True)
        (root / "disc/BIN/PAGE").write_bytes(bytes(2048) + b"abc!")
        write_zip(
            root / "assets.pk4",
            {
                "assets/entries.toml": "[[entries]]\narchive=\"BIN/PAGE\"\nentry=1\n"
                f'file="assets/page"\nsha256="{hashlib.sha256(b"abc").hexdigest()}"\n',
                "assets/page": b"xyz",
            },
        )
        with zipfile.ZipFile(root / "assets.pk4") as archive:
            archive.extractall(root / "loose")
            manifest = archive.read("assets/entries.toml")
        (root / "outside").write_bytes(b"xyz")
        (root / "bad/assets").mkdir(parents=True)
        (root / "bad/assets/entries.toml").write_bytes(
            manifest.replace(b"assets/page", b"assets/../../outside")
        )
        count = 65
        (root / "batch/BIN").mkdir(parents=True)
        (root / "batch/BIN/BATCH").write_bytes(bytes((count + 1) * 2048))
        rows = []
        digest = hashlib.sha256(bytes(1)).hexdigest()
        batch = {}
        for index in range(count):
            path = f"assets/{index}"
            batch[path] = bytes([index + 1])
            rows.append(
                f'[[entries]]\narchive="BIN/BATCH"\nentry={index}\n'
                f'file="{path}"\nsha256="{digest}"\n'
            )
        batch["assets/entries.toml"] = "".join(rows)
        write_zip(root / "batch.pk4", batch)
        damaged = (root / "base.pk4").read_bytes().replace(b"640", b"641")
        (root / "damaged.pk4").write_bytes(damaged)
        (root / "profile.toml").write_text("bad")
        subprocess.run([sys.argv[1]], cwd=root, check=True)


if __name__ == "__main__":
    main()
