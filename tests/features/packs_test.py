"""Generate disposable PK4s with the standard library, independently of libzip."""

import hashlib
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path


def main() -> None:
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        with zipfile.ZipFile(root / "base.pk4", "w") as archive:
            archive.writestr(
                "profile.toml", "schema_version = 2\n[display.window]\nwidth = 640\n"
            )
            archive.writestr("data/file.emi", b"\x00\x01\xff")
            archive.writestr(
                "scripts/win.luau",
                "--!strict\nreturn function(v) return 1, 2 end",
            )
            archive.writestr("large.luau", b"x" * (12 * 1024 + 1))
            archive.writestr("large.toml", b"x" * (1024 * 1024 + 1))
            archive.writestr("nul.toml", b"\x00")
        with zipfile.ZipFile(root / "override.pk4", "w", zipfile.ZIP_DEFLATED) as archive:
            archive.writestr(
                "PROFILE.toml",
                'schema_version = 2\n[display.window]\nwidth = 800\n'
                '[disc]\npath = "disc"\n[saves]\ncard1 = "other"\n',
            )
        with zipfile.ZipFile(root / "clash.pk4", "w") as archive:
            archive.writestr("data/x", "first")
            archive.writestr("DATA\\X", "second")
        with zipfile.ZipFile(root / "escape.pk4", "w") as archive:
            archive.writestr("data/../x", "bad")
        with zipfile.ZipFile(root / "bomb.pk4", "w", zipfile.ZIP_DEFLATED) as archive:
            archive.writestr("profile.toml", b"\x00" * (4 * 1024 * 1024))
        (root / "disc/BIN").mkdir(parents=True)
        (root / "disc/BIN/PAGE").write_bytes(bytes(2048) + b"abc!")
        with zipfile.ZipFile(root / "assets.pk4", "w") as archive:
            archive.writestr(
                "assets/entries.toml",
                '[[entries]]\narchive="BIN/PAGE"\nentry=1\nfile="assets/page"\n'
                f'sha256="{hashlib.sha256(b"abc").hexdigest()}"\n',
            )
            archive.writestr("assets/page", b"xyz")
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
        with zipfile.ZipFile(root / "batch.pk4", "w") as archive:
            rows = []
            digest = hashlib.sha256(bytes(1)).hexdigest()
            for index in range(count):
                path = f"assets/{index}"
                archive.writestr(path, bytes([index + 1]))
                rows.append(
                    f'[[entries]]\narchive="BIN/BATCH"\nentry={index}\n'
                    f'file="{path}"\nsha256="{digest}"\n'
                )
            archive.writestr("assets/entries.toml", "".join(rows))
        damaged = (root / "base.pk4").read_bytes().replace(b"640", b"641")
        (root / "damaged.pk4").write_bytes(damaged)
        (root / "profile.toml").write_text("bad")
        subprocess.run([sys.argv[1]], cwd=root, check=True)


if __name__ == "__main__":
    main()
