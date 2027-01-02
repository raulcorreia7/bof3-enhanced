"""Package the Enhanced SDL3 Android activity using only the installed Android SDK and NDK."""

import argparse
import hashlib
import os
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path
from typing import NamedTuple

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from check_release_assets import check_pk4_bytes, is_forbidden_asset_name, verify_archive
from mods.validate_bundle import collect_locale_packs, validate
from mods.validate_bundle import collect_mod_packs as selectable_packs

sys.path.pop(0)
HERE = Path(__file__).resolve().parent
ROOT = HERE.parent

EDITION = "enhanced"
KEYSTORE_PASSWORD_ENV = "BOF3_ANDROID_KEYSTORE_PASS"
TEST_PASSWORD = "android"


class Signing(NamedTuple):
    keystore: Path
    password: str
    suffix: str


SDL = ROOT / "third_party/SDL/android-project/app/src/main/java"


def run(*args):
    subprocess.run(args, check=True)


def _version_key(name: str) -> tuple[int, ...]:
    parts = [int(token) for token in re.findall(r"\d+", name)]
    return tuple(parts) if parts else (0,)


ANDROID_ABI_TRIPLES = {
    "arm64-v8a": "aarch64-linux-android",
    "x86_64": "x86_64-linux-android",
}


def find_ndk_strip(ndk: Path) -> Path:
    prebuilt_root = ndk / "toolchains/llvm/prebuilt"
    if not prebuilt_root.is_dir():
        raise FileNotFoundError(f"NDK prebuilt directory not found: {prebuilt_root}")
    for host_dir in sorted(prebuilt_root.iterdir()):
        if not host_dir.is_dir():
            continue
        for binary in ("llvm-strip", "llvm-strip.exe"):
            candidate = host_dir / "bin" / binary
            if candidate.is_file():
                return candidate
    raise FileNotFoundError(f"No llvm-strip found under {prebuilt_root}")


def find_ndk_cpp_shared(ndk: Path, abi: str) -> Path:
    triple = ANDROID_ABI_TRIPLES.get(abi)
    if triple is None:
        raise ValueError(f"Unsupported Android ABI for libc++_shared.so: {abi}")
    prebuilt_root = ndk / "toolchains/llvm/prebuilt"
    if not prebuilt_root.is_dir():
        raise FileNotFoundError(f"NDK prebuilt directory not found: {prebuilt_root}")
    for host_dir in sorted(prebuilt_root.iterdir()):
        if not host_dir.is_dir():
            continue
        candidate = host_dir / "sysroot/usr/lib" / triple / "libc++_shared.so"
        if candidate.is_file():
            return candidate
    raise FileNotFoundError(f"No libc++_shared.so found for {abi} ({triple}) under {prebuilt_root}")


def find_build_tools(sdk: Path) -> Path:
    root = sdk / "build-tools"
    if not root.is_dir():
        raise FileNotFoundError(f"Android build-tools directory not found: {root}")
    candidates = [
        entry
        for entry in root.iterdir()
        if entry.is_dir() and ((entry / "aapt2").is_file() or (entry / "aapt2.exe").is_file())
    ]
    if not candidates:
        raise FileNotFoundError(f"No usable build-tools version found under {root}")
    return max(candidates, key=lambda entry: (_version_key(entry.name), entry.name))


def find_platform_jar(sdk: Path) -> tuple[Path, int]:
    root = sdk / "platforms"
    if not root.is_dir():
        raise FileNotFoundError(f"Android platforms directory not found: {root}")
    candidates: list[tuple[int, Path]] = []
    for entry in root.iterdir():
        match = re.fullmatch(r"android-(\d+)", entry.name)
        jar = entry / "android.jar"
        if match and jar.is_file():
            candidates.append((int(match.group(1)), jar))
    if not candidates:
        raise FileNotFoundError(f"No android.jar found under {root}")
    api_level, jar_path = max(candidates, key=lambda item: item[0])
    return jar_path, api_level


FORBIDDEN_MOVIE_SUFFIXES = (".mp4", ".mkv", ".webm", ".y4m", ".avi", ".mov")
FORBIDDEN_MOVIE_TOKENS = ("60fps", "movie", "opening")


def is_forbidden_movie_asset(name: str) -> bool:
    """Return True for video/movie assets that must never be bundled in the Android APK."""
    if is_forbidden_asset_name(name):
        return True
    lower = Path(name).name.lower()
    if lower.endswith(FORBIDDEN_MOVIE_SUFFIXES):
        return True
    return any(token in lower for token in FORBIDDEN_MOVIE_TOKENS)


def _is_forbidden_pack(path: Path, data: bytes | None = None) -> bool:
    return is_forbidden_movie_asset(path.name) or bool(
        check_pk4_bytes(path.read_bytes() if data is None else data, path.name)
    )


def collect_mod_packs(mods_dir: Path) -> list[Path]:
    return [path for path in selectable_packs(mods_dir) if not _is_forbidden_pack(path)]


def write_pack_assets(out: zipfile.ZipFile, source: str, *, locales=(), mods=()) -> None:
    entries = []
    stamp = hashlib.sha256()
    for folder, packs in (("languages", locales), ("mods", mods)):
        for path in packs:
            data = path.read_bytes()
            if _is_forbidden_pack(path, data):
                raise ValueError(f"Forbidden pack in {folder}: {path}")
            if folder == "mods":
                validate(path)
            asset = f"{folder}/{path.name}"
            out.writestr(f"assets/{asset}", data)
            entries.append(f"{asset}\n")
            stamp.update(hashlib.sha256(data).digest())
    # An empty index authorizes removal. An absent index means extraction failed.
    index = "".join(entries).encode()
    out.writestr("assets/PACKS", index)
    stamp.update(index)
    out.writestr("assets/SOURCE", f"{source}packs={stamp.hexdigest()}\n")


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


MIN_VERSION_CODE = 8


def compute_version_code(version: str) -> int:
    """Derive a strictly monotonic Android integer versionCode (> 7) from SemVer."""
    match = re.match(r"^\s*v?(\d+)\.(\d+)\.(\d+)", version)
    if not match:
        return MIN_VERSION_CODE
    major, minor, patch = (int(group) for group in match.groups())
    code = (major * 10000) + (minor * 100) + patch
    return max(MIN_VERSION_CODE, code)


def compile_resources(work, tools, platform, target_api, api, version):
    stem = f"bof3-{EDITION}"
    manifest = work / "AndroidManifest.xml"
    template = (HERE / manifest.name).read_text()
    rendered = template.replace("PACKAGE_VERSION_CODE", str(compute_version_code(version)))
    manifest.write_text(rendered.replace("PACKAGE_VERSION", version))
    apk = work / f"{stem}.apk"
    gen_dir = work / "gen"
    gen_dir.mkdir(parents=True, exist_ok=True)
    res_dir = HERE / "res"
    link_args = [
        tools / "aapt2",
        "link",
        "-I",
        platform,
        "--manifest",
        manifest,
        "--min-sdk-version",
        api,
        "--target-sdk-version",
        str(target_api),
        "--java",
        gen_dir,
        "-o",
        apk,
    ]
    if res_dir.is_dir():
        res_zip = work / "res.zip"
        run(tools / "aapt2", "compile", "--dir", res_dir, "-o", res_zip)
        link_args.append(res_zip)
    run(*link_args)
    return apk, sorted(gen_dir.rglob("*.java"))


def dex(work, tools, platform, api, gen_sources):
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
        *gen_sources,
    )
    archive = work / "classes.jar"
    run("jar", "cf", archive, "-C", classes, ".")
    run(tools / "d8", "--min-api", api, "--lib", platform, "--output", work, archive)


def package(
    build,
    work,
    apk,
    tools,
    abi,
    signing,
    zip_notice,
    version,
    source,
    *,
    locales=(),
    mods=(),
):
    stem = f"bof3-{EDITION}"
    ndk = Path(os.environ["ANDROID_NDK_HOME"])
    strip = find_ndk_strip(ndk)
    cpp_shared = find_ndk_cpp_shared(ndk, abi)
    with zipfile.ZipFile(apk, "a", compression=zipfile.ZIP_DEFLATED) as out:
        out.write(work / "classes.dex", "classes.dex")
        # Both engine and game module ship as separate shared libraries, so both notices apply.
        for notice in ("NOTICE", "NOTICE-game"):
            out.write(build / notice, f"assets/{notice}")
        write_pack_assets(
            out, f"edition={EDITION}\nversion={version}\n{source}", locales=locales, mods=mods
        )
        if zip_notice:
            out.write(zip_notice, "assets/libzip.txt")
            for license_name in ("LICENSE.txt", "lua_LICENSE.txt"):
                out.write(ROOT / "third_party/luau" / license_name, f"assets/luau/{license_name}")
        run(strip, "--strip-unneeded", "-o", work / "libc++_shared.so", cpp_shared)
        out.write(work / "libc++_shared.so", f"lib/{abi}/libc++_shared.so")
        for lib in ("libSDL3.so", f"lib{stem}.so", "libgame.so"):
            run(strip, "--strip-unneeded", "-o", work / lib, build / "lib" / lib)
            out.write(work / lib, f"lib/{abi}/{lib}")
    aligned = build / f"{stem}-{abi}-unsigned.apk"
    run(tools / "zipalign", "-f", "-P", "16", "4", apk, aligned)
    run(tools / "zipalign", "-c", "-P", "16", "4", aligned)
    violations = verify_archive(aligned)
    if violations:
        raise ValueError("Forbidden assets in APK: " + ", ".join(violations))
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


def _check_java(parser):
    if not SDL.is_dir():
        parser.error(f"SDL Java sources not found at {SDL}; run `make setup` first.")
    sdk = Path(os.environ.get("ANDROID_HOME") or (Path.home() / "Android/sdk"))
    if not sdk.is_dir():
        parser.error(f"Android SDK not found at {sdk}; set ANDROID_HOME.")
    tools = find_build_tools(sdk)
    platform, target_api = find_platform_jar(sdk)
    with tempfile.TemporaryDirectory(prefix="bof3-android-java-check-") as temp:
        work = Path(temp)
        _, gen_sources = compile_resources(work, tools, platform, target_api, "24", "0.0.0-check")
        dex(work, tools, platform, "24", gen_sources)
    print(f"OK: Android resources, manifest, Java, and DEX compiled (targetSdk={target_api})")


def _make_signing(parser, args, work):
    if args.keystore:
        if KEYSTORE_PASSWORD_ENV not in os.environ:
            parser.error(f"Set {KEYSTORE_PASSWORD_ENV} to sign with --keystore.")
        return Signing(args.keystore.resolve(), f"env:{KEYSTORE_PASSWORD_ENV}", "release")
    if args.test_sign:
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
        return signing
    return None


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", nargs="?", type=Path, help="Android CMake build directory")
    parser.add_argument(
        "--check-java",
        action="store_true",
        help="Compile AndroidManifest.xml, res/, Java sources, and DEX without needing an NDK build",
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
        help="Directory of languages.zip or bof3-locale-*.zip language packs (legacy .pk4 accepted)",
    )
    parser.add_argument(
        "--mods-dir",
        type=Path,
        help="Directory of selectable non-language .zip mods (legacy .pk4 accepted)",
    )
    args = parser.parse_args(argv)
    if args.check_java:
        _check_java(parser)
        return
    if args.build is None:
        parser.error("build directory is required unless --check-java is specified")
    build = args.build.resolve()
    cache = dict(
        (line.split(":", 1)[0], line.split("=", 1)[1])
        for line in (build / "CMakeCache.txt").read_text().splitlines()
        if "=" in line and not line.startswith(("#", "//"))
    )
    if cache.get("BOF3_ANDROID_APP") != "ON":
        parser.error("Configure -DBOF3_ANDROID_APP=ON and build Enhanced first.")
    if cache.get("ANDROID_STL") != "c++_shared":
        parser.error(
            "Configure -DANDROID_STL=c++_shared so libbof3-enhanced.so and libgame.so share one C++ runtime."
        )
    locales: list[Path] = []
    if args.locales_dir is not None:
        if cache.get("BOF3_PK4") != "ON":
            parser.error("Configure -DBOF3_PK4=ON to bundle language packs.")
        locales = collect_locale_packs(args.locales_dir)
        if not locales:
            parser.error(f"No languages.zip or bof3-locale-*.zip packs in {args.locales_dir}.")
    mods: list[Path] = []
    if args.mods_dir is not None:
        if cache.get("BOF3_PK4") != "ON":
            parser.error("Configure -DBOF3_PK4=ON to bundle optional packs.")
        mods = collect_mod_packs(args.mods_dir)
        if not mods:
            parser.error(f"No selectable non-language packs in {args.mods_dir}.")
    api = cache["ANDROID_PLATFORM"].removeprefix("android-")
    abi = cache["ANDROID_ABI"]
    if abi not in ("arm64-v8a", "x86_64") or int(api) < 24:
        parser.error("Use arm64-v8a or x86_64 and API 24 or newer.")
    sdk = Path(os.environ["ANDROID_HOME"])
    tools = find_build_tools(sdk)
    platform, target_api = find_platform_jar(sdk)
    with tempfile.TemporaryDirectory(dir=build) as temp:
        work = Path(temp)
        version = cache.get("BOF3_PACKAGE_VERSION") or cache["CMAKE_PROJECT_VERSION"] + "-dev"
        apk, gen_sources = compile_resources(work, tools, platform, target_api, api, version)
        dex(work, tools, platform, api, gen_sources)
        signing = _make_signing(parser, args, work)
        zip_notice = None
        if cache.get("BOF3_PK4") == "ON":
            zip_notice = ROOT / "third_party/libzip/LICENSE"
        decomp = cache.get("BOF3_DECOMP_DIR") or ROOT / "third_party/bof3-decomp"
        source = f"port={commit(ROOT)}\ndecomp={commit(decomp)}\n"
        package(
            build,
            work,
            apk,
            tools,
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
