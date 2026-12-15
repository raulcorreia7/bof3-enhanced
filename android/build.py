"""Package the two SDL activities using only the installed Android SDK and NDK."""

import argparse
import json
import os
import subprocess
import tempfile
import tomllib
import zipfile
from pathlib import Path
from typing import NamedTuple

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
EDITIONS = ("classic", "enhanced")
KEYSTORE_PASSWORD_ENV = "BOF3_ANDROID_KEYSTORE_PASS"
TEST_PASSWORD = "android"


class Signing(NamedTuple):
    keystore: Path
    password: str
    suffix: str


SDL = ROOT / "third_party/psyz/external/SDL/android-project/app/src/main/java"


def run(*args):
    subprocess.run(args, check=True)


def commit(repo):
    """Return the checked-out commit of repo, marked when it has local changes."""

    def git(*args):
        return subprocess.run(
            ["git", "-C", repo, *args], check=True, capture_output=True, text=True
        ).stdout.strip()

    try:
        head = git("rev-parse", "HEAD")
        return head + ("-dirty" if git("status", "--porcelain", "--untracked-files=no") else "")
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def generate_index(work):
    disc = tomllib.loads((ROOT / "third_party/bof3-decomp/config/disc.toml").read_text())["disc"]
    entries = []
    for track in [disc["cue"], *disc["tracks"]]:
        name = track["name"]
        if not name or Path(name).name != name or name in (".", ".."):
            raise ValueError(f"Expected a single filename, got {name!r}")
        entries.append(f'new Disc.Track({json.dumps(name)}, {track["size"]}, "{track["sha1"]}")')
    source = work / "DiscIndex.java"
    source.write_text(
        "package org.bof3.port; final class DiscIndex { static final Disc.Track[] TRACKS = {"
        + ",\n".join(entries)
        + "}; }\n"
    )
    return source


def dex(work, tools, platform, api):
    classes = work / "classes"
    classes.mkdir()
    run(
        "javac",
        "--release",
        "11",
        "-encoding",
        "UTF-8",
        "-classpath",
        platform,
        "-d",
        classes,
        *sorted(SDL.rglob("*.java")),
        *sorted(HERE.glob("*.java")),
        generate_index(work),
    )
    archive = work / "classes.jar"
    run("jar", "cf", archive, "-C", classes, ".")
    run(tools / "d8", "--min-api", api, "--lib", platform, "--output", work, archive)


def package(
    edition,
    build,
    work,
    tools,
    platform,
    api,
    abi,
    signing,
    zip_notice,
    version,
    source,
    *,
    locales=(),
    mods=(),
):
    stem = f"bof3-{edition}"
    manifest = work / "AndroidManifest.xml"
    template = (HERE / manifest.name).read_text()
    manifest.write_text(
        template.replace("EDITION", edition)
        .replace("TITLE", edition.title())
        .replace("PACKAGE_VERSION", version)
    )
    apk = work / f"{stem}.apk"
    run(
        tools / "aapt2",
        "link",
        "-I",
        platform,
        "--manifest",
        manifest,
        "--min-sdk-version",
        api,
        "--target-sdk-version",
        "35",
        "-o",
        apk,
    )
    ndk = Path(os.environ["ANDROID_NDK_HOME"])
    strip = ndk / "toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip"
    with zipfile.ZipFile(apk, "a", compression=zipfile.ZIP_DEFLATED) as out:
        out.write(work / "classes.dex", "classes.dex")
        # The game module is linked into the edition library, so both notices apply.
        for notice in ("NOTICE", "NOTICE-game"):
            out.write(build / notice, f"assets/{notice}")
        out.writestr("assets/SOURCE", f"edition={edition}\nversion={version}\n{source}")
        if edition == "enhanced":
            # libzip and Luau are only linked with BOF3_PK4.
            if zip_notice:
                out.write(zip_notice, "assets/libzip.txt")
                for license_name in ("LICENSE.txt", "lua_LICENSE.txt"):
                    out.write(
                        ROOT / "third_party/luau" / license_name, f"assets/luau/{license_name}"
                    )
            for locale in locales:
                out.write(locale, f"assets/languages/{locale.name}")
            for mod in mods:
                out.write(mod, f"assets/mods/{mod.name}")
        for lib in ("libSDL3.so", f"lib{stem}.so"):
            run(strip, "--strip-unneeded", "-o", work / lib, build / "lib" / lib)
            out.write(work / lib, f"lib/{abi}/{lib}")
    aligned = build / f"{stem}-{abi}-unsigned.apk"
    run(tools / "zipalign", "-f", "-P", "16", "4", apk, aligned)
    run(tools / "zipalign", "-c", "-P", "16", "4", aligned)
    print(aligned)
    if signing:
        signed = build / f"{stem}-{abi}-{signing.suffix}.apk"
        run(
            tools / "apksigner",
            "sign",
            "--ks",
            signing.keystore,
            "--ks-pass",
            signing.password,
            "--v4-signing-enabled",
            "false",
            "--out",
            signed,
            aligned,
        )
        run(tools / "apksigner", "verify", "--verbose", signed)
        print(signed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="Android CMake build directory")
    parser.add_argument(
        "--edition",
        choices=(*EDITIONS, "all"),
        default="all",
        help="Edition to package; release builds package each from its own build directory",
    )
    sign = parser.add_mutually_exclusive_group()
    sign.add_argument(
        "--test-sign", action="store_true", help="Sign test APKs with a disposable key"
    )
    sign.add_argument(
        "--keystore",
        type=Path,
        help=f"Sign release APKs with this keystore and the password in {KEYSTORE_PASSWORD_ENV}",
    )
    parser.add_argument(
        "--locales-dir",
        type=Path,
        help="Directory holding languages.pk4 to bundle in Enhanced",
    )
    parser.add_argument(
        "--mods-dir",
        type=Path,
        help="Directory of optional non-language *.pk4 packs to bundle in Enhanced",
    )
    args = parser.parse_args()
    build = args.build.resolve()
    cache = dict(
        (line.split(":", 1)[0], line.split("=", 1)[1])
        for line in (build / "CMakeCache.txt").read_text().splitlines()
        if "=" in line and not line.startswith(("#", "//"))
    )
    if cache.get("BOF3_ANDROID_APP") != "ON":
        parser.error("Configure -DBOF3_ANDROID_APP=ON and build the edition first.")
    editions = EDITIONS if args.edition == "all" else (args.edition,)
    locales = ()
    if args.locales_dir is not None:
        if cache.get("BOF3_PK4") != "ON":
            parser.error("Configure -DBOF3_PK4=ON to bundle language packs.")
        locales = sorted(path for path in args.locales_dir.glob("languages.pk4") if path.is_file())
        if not locales:
            parser.error(f"No languages.pk4 in {args.locales_dir}.")
    mods = ()
    if args.mods_dir is not None:
        if cache.get("BOF3_PK4") != "ON":
            parser.error("Configure -DBOF3_PK4=ON to bundle optional packs.")
        mods = sorted(
            path
            for path in args.mods_dir.glob("*.pk4")
            if path.is_file()
            and path.name != "languages.pk4"
            and not path.name.startswith("bof3-locale-")
        )
        if not mods:
            parser.error(f"No optional non-language *.pk4 packs in {args.mods_dir}.")
    api = cache["ANDROID_PLATFORM"].removeprefix("android-")
    abi = cache["ANDROID_ABI"]
    if abi not in ("arm64-v8a", "x86_64") or int(api) < 24:
        parser.error("Use arm64-v8a or x86_64 and API 24 or newer.")
    sdk = Path(os.environ["ANDROID_HOME"])
    tools = sdk / "build-tools/35.0.0"
    platform = sdk / "platforms/android-35/android.jar"
    with tempfile.TemporaryDirectory(dir=build) as temp:
        work = Path(temp)
        dex(work, tools, platform, api)
        signing = None
        if args.keystore:
            if KEYSTORE_PASSWORD_ENV not in os.environ:
                parser.error(f"Set {KEYSTORE_PASSWORD_ENV} to sign with --keystore.")
            signing = Signing(args.keystore.resolve(), f"env:{KEYSTORE_PASSWORD_ENV}", "release")
        elif args.test_sign:
            signing = Signing(work / "test.p12", f"pass:{TEST_PASSWORD}", "test")
            run(
                "keytool",
                "-genkeypair",
                "-keystore",
                signing.keystore,
                "-alias",
                "test",
                "-storepass",
                TEST_PASSWORD,
                "-keypass",
                TEST_PASSWORD,
                "-keyalg",
                "RSA",
                "-keysize",
                "2048",
                "-validity",
                "30",
                "-dname",
                "CN=Disposable Android Test",
            )
        zip_notice = None
        if cache.get("BOF3_PK4") == "ON":
            zip_notice = ROOT / "third_party/libzip/LICENSE"
        version = cache.get("BOF3_PACKAGE_VERSION") or cache["CMAKE_PROJECT_VERSION"] + "-dev"
        decomp = cache.get("BOF3_DECOMP_DIR") or ROOT / "third_party/bof3-decomp"
        source = f"port={commit(ROOT)}\ndecomp={commit(decomp)}\n"
        for edition in editions:
            package(
                edition,
                build,
                work,
                tools,
                platform,
                api,
                abi,
                signing,
                zip_notice,
                version,
                source,
                locales=locales,
                mods=mods,
            )


if __name__ == "__main__":
    main()
