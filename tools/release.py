#!/usr/bin/env python3
"""
End-to-end release builder for BambuHelper.

Runs the full release pipeline for the web-flasher boards:
    1. Reads FW_VERSION from include/config.h
    2. Locates pio.exe (PATH first, then ~/.platformio/penv/Scripts/pio.exe)
    3. Builds every RELEASE_BOARDS env with its own toolchain (tools/toolchain.py)
    4. Checks each firmware.bin against its own app partition and refuses to go
       further if one does not fit - the build summary does NOT answer this
    5. Checks that the error tables and the portal's mirror are one snapshot
    6. Runs merge_bins.py for each board to generate Full.bin + ota.bin
    7. Copies only the Full.bin files into docs/firmware/latest/ (web flasher
       binaries) - ota.bin stays in firmware/v<ver>/ for the GitHub Release
    8. Writes docs/firmware/latest/VERSION

Releasing does NOT touch docs/errors/hms_en.json. That mirror and the tables
compiled into the firmware must come from one feed snapshot, and a release can
only move one of them - the tables are source files, already built by the time
this script runs. Refresh both together with a deliberate
`python tools/gen_error_tables.py`, rebuild, and commit; the check in step 5
then confirms they still agree before anything is published.

Old BambuHelper-*-Full.bin files in docs/firmware/latest/ are left in place;
clean them up manually with `git rm` when they're no longer needed.

Usage:
    python tools/release.py
    python tools/release.py --skip-build       # assume the builds are current
"""

import argparse
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

import toolchain

# Boards published by the web flasher, the same set as BOARDS in docs/flasher.js
# (DIY builds first, then all-in-one boards, CYD-style at the end).
WEB_FLASHER_BOARDS = [
    "esp32s3",
    "esp32s3_round",
    "esp32s3_zero",
    "esp32s3_zero_320",
    "esp32c3",
    "esp32c3_round",
    "fysetc_c3_128",
    "ws_lcd_200",
    "ws_lcd_154",
    "ws_lcd_280",
    "es3n28p",
    "sc05_x",
    "ws_lcd_350",
    "freenove_fnk0104s",
    "ws_lcd_128_nt",
    "ws_lcd_28c",
    "ws_amoled_175",
    "m5_stopwatch",
    "wt32_sc01_plus",
    "jc3248w535",
    "viewe_lcd_350",
    "viewe_knob_150",
    "viewe_s31_43",
    "viewe_p4_7",
    "ws_p4_7b",
    "cyd",
    "tzt_2432",
    "cyd_2432s024",
]

# Flasher boards that have no stable release yet (`beta: true` in docs/flasher.js).
# A pre-release publishes these, and only these, with their own version in
# docs/firmware/latest/VERSION_BETA. Empty this list when they go stable.
WEB_FLASHER_BETA_BOARDS = [
    "ws_lcd_128_nt",
    "viewe_lcd_350",
    "viewe_knob_150",
    "viewe_s31_43",
    "viewe_p4_7",
    "ws_p4_7b",
]

# Files in the GitHub release, but no web flasher card: contributed boards whose
# last changes nobody has confirmed on hardware yet.
RELEASE_ONLY_BOARDS = [
]
RELEASE_BOARDS = WEB_FLASHER_BOARDS + RELEASE_ONLY_BOARDS

REPO_ROOT = Path(__file__).resolve().parent.parent
CONFIG_H = REPO_ROOT / "include" / "config.h"
MERGE_BINS = REPO_ROOT / "merge_bins.py"
DOCS_LATEST = REPO_ROOT / "docs" / "firmware" / "latest"
ERROR_TABLES = REPO_ROOT / "include" / "error_tables"
ERROR_MIRROR = REPO_ROOT / "docs" / "errors" / "hms_en.json"


def read_version() -> str:
    """Extract FW_VERSION from include/config.h."""
    if not CONFIG_H.exists():
        sys.exit(f"error: {CONFIG_H} not found")
    pat = re.compile(r'#define\s+FW_VERSION\s+"([^"]+)"')
    for line in CONFIG_H.read_text().splitlines():
        m = pat.match(line)
        if m:
            return m.group(1)
    sys.exit("error: FW_VERSION not found in include/config.h")


def locate_pio() -> str:
    """Locate the PlatformIO CLI executable."""
    for name in ("pio", "pio.exe"):
        found = shutil.which(name)
        if found:
            return found
    fallback = Path.home() / ".platformio" / "penv" / "Scripts" / "pio.exe"
    if fallback.exists():
        return str(fallback)
    # POSIX fallback for completeness
    posix_fallback = Path.home() / ".platformio" / "penv" / "bin" / "pio"
    if posix_fallback.exists():
        return str(posix_fallback)
    sys.exit(
        "error: pio executable not found.\n"
        "  Tried PATH (pio / pio.exe) and "
        f"{fallback} / {posix_fallback}.\n"
        "  Install PlatformIO Core or add it to PATH."
    )


def run(cmd, cwd=REPO_ROOT):
    """Run a subprocess, exit on failure."""
    print(f"\n$ {' '.join(str(c) for c in cmd)}")
    result = subprocess.run(cmd, cwd=cwd)
    if result.returncode != 0:
        sys.exit(f"error: command failed with exit code {result.returncode}")


def build_envs(pio_path: str):
    """Build every RELEASE_BOARDS env, each with the toolchain it names."""
    toolchain.build(RELEASE_BOARDS, pio_path)


def merge_for_board(board: str):
    """Run merge_bins.py for one board without --full (produces both Full + ota)."""
    run([sys.executable, str(MERGE_BINS), "--board", board])


def check_ota_slots():
    """Refuse to publish an app image that does not fit its own partition.

    The build summary cannot answer this. PlatformIO prints the linker section
    sum; what OTA uploads and what Full.bin embeds is firmware.bin, which
    carries segment padding on top - about 88 KB more on the C3. v3.8.0 shipped
    an esp32c3 image 7,408 bytes past its 1,835,008 byte slot on the strength of
    a build summary claiming 78 KB spare. Such a board boots from a fresh flash,
    because the bootloader loads segments without checking partition bounds, and
    then dies on its first OTA when app1 is written over the tail of app0.
    """
    print("\n--- Checking images against their app partitions ---")
    bad = []
    for board in RELEASE_BOARDS:
        out = toolchain.build_dir(board)
        image = out / "firmware.bin"
        slot = toolchain.app_slot_bytes(out / "partitions.bin")
        size = image.stat().st_size
        print(f"  {board:<20} {size:>9,} / {slot:>9,}  {slot - size:>+9,}"
              + ("   *** OVER ***" if size > slot else ""))
        if size > slot:
            bad.append(f"{board} image is {size:,} B but its app partition is only {slot:,} B "
                       f"({size - slot:,} B over)")
    if bad:
        print()
        for line in bad:
            print(f"error: {line}")
        sys.exit("Refusing to publish - such a build bricks the board on its first OTA.")


def check_images_current(version: str):
    """Refuse leftovers: an image of another toolchain or another version.

    A board that changed toolchains leaves its last old build behind, and
    --skip-build takes whatever is there.
    """
    print("\n--- Checking toolchain and version of the images ---")
    bad = []
    for board in RELEASE_BOARDS:
        out = toolchain.build_dir(board)
        image = out / "firmware.bin"
        if not image.is_file() or not (out / "partitions.bin").is_file():
            sys.exit(f"error: no build of {board} in {out} - build first, or drop --skip-build")
        core, idf = toolchain.core_of(board), toolchain.idf_version(image)
        print(f"  {board:<20} {core}  ESP-IDF {idf or 'unknown'}")
        if not idf.startswith(toolchain.IDF_OF_CORE[core]):
            bad.append(f"{board} names {core}, but its image was built with ESP-IDF {idf or 'unknown'}")
        if version.encode() + b"\0" not in image.read_bytes():
            bad.append(f"{board} image is not {version}")
    if bad:
        print()
        for line in bad:
            print(f"error: {line}")
        sys.exit("Refusing to publish old images - rebuild without --skip-build.")


def _header_define(path: Path, name: str):
    """Value of a `#define <name> "..."` in a generated table header."""
    if not path.is_file():
        return None
    m = re.search(r'#define\s+%s\s+"([^"]+)"' % re.escape(name),
                  path.read_text(encoding="ascii", errors="replace"))
    return m.group(1) if m else None


def check_error_tables():
    """Refuse to publish when the error tables and the mirror are different feeds.

    Three artefacts answer the same question about one HMS code. hms_table.h
    carries the text and ships to 8/16 MB boards; hms_known.h carries only the
    key set and ships where the text table does not; docs/errors/hms_en.json is
    what the portal fetches in the user's browser. A code missing from one of
    them is suppressed on the device, or listed with nothing to describe it.

    They only agree if they came from the same feed snapshot, which is why the
    generator writes all three in one run. Publishing is where the drift would
    escape, so it is checked here rather than trusted.
    """
    print("\n--- Checking error tables against the portal mirror ---")
    table = _header_define(ERROR_TABLES / "hms_table.h", "HMS_TABLE_VER")
    known = _header_define(ERROR_TABLES / "hms_known.h", "HMS_KNOWN_VER")
    full = _header_define(ERROR_TABLES / "print_error_table.h", "PRINT_ERROR_TABLE_VER")
    lite = _header_define(ERROR_TABLES / "print_error_lite.h", "PRINT_ERROR_TABLE_VER")
    models = _header_define(ERROR_TABLES / "error_models.h", "ERROR_MODELS_VER")
    if not ERROR_MIRROR.is_file():
        sys.exit(f"error: {ERROR_MIRROR} not found - run tools/gen_error_tables.py")
    try:
        mirror = str(json.loads(ERROR_MIRROR.read_text(encoding="utf-8"))["ver"])
    except (ValueError, KeyError) as exc:
        sys.exit(f"error: cannot read a feed ver from {ERROR_MIRROR}: {exc}")

    for label, ver in (("hms_table.h", table), ("hms_known.h", known), ("error_models.h", models),
                       ("print_error_table.h", full), ("print_error_lite.h", lite),
                       ("docs/errors/hms_en.json", mirror)):
        print(f"  {label:<26} {ver or 'MISSING'}")

    seen = {v for v in (table, known, models, full, lite, mirror) if v}
    if None in (table, known, models, full, lite):
        sys.exit("error: a generated error table is missing its ver define - "
                 "regenerate with `python tools/gen_error_tables.py`")
    if len(seen) > 1:
        sys.exit("error: the error tables and the portal mirror come from "
                 "different feed snapshots. A device would suppress codes the "
                 "portal still describes, or list codes it cannot.\n"
                 "Fix with a full `python tools/gen_error_tables.py`, rebuild, "
                 "and commit every generated file together.")


def copy_full_to_docs(version: str, boards):
    """Copy *-Full.bin of `boards` from firmware/v<ver>/ to docs/firmware/latest/."""
    src_dir = REPO_ROOT / "firmware" / version
    if not src_dir.exists():
        sys.exit(f"error: {src_dir} not found - did merge_bins run?")

    DOCS_LATEST.mkdir(parents=True, exist_ok=True)

    copied = []
    for board in boards:
        src = src_dir / f"BambuHelper-{board}-{version}-Full.bin"
        if not src.exists():
            sys.exit(f"error: missing {src}")
        dst = DOCS_LATEST / src.name
        shutil.copy2(src, dst)
        copied.append(dst.name)
    return copied


def write_version_file(version: str, name: str = "VERSION"):
    (DOCS_LATEST / name).write_text(version + "\n", encoding="utf-8")


def find_old_full_bins(version: str, boards):
    """List Full.bin files of `boards` in docs/firmware/latest/ that are not for the current version."""
    if not DOCS_LATEST.exists():
        return []
    pat = re.compile(r"^BambuHelper-([^-]+)-(v.+)-Full\.bin$")
    old = []
    for f in DOCS_LATEST.iterdir():
        m = pat.match(f.name)
        if m and m.group(1) in boards and m.group(2) != version:
            old.append(f.name)
    return sorted(old)


def list_ota_assets(version: str):
    """List the ota.bin files ready for `gh release create`."""
    src_dir = REPO_ROOT / "firmware" / version
    if not src_dir.exists():
        return []
    return sorted(
        f.name for f in src_dir.iterdir()
        if f.name.endswith("-ota.bin")
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--skip-build", action="store_true",
                        help="Skip the PlatformIO build step (assume the build dirs are up to date)")
    args = parser.parse_args()

    version = read_version()
    print(f"BambuHelper release: {version}")
    print(f"Boards: {', '.join(RELEASE_BOARDS)}")

    if not args.skip_build:
        pio = locate_pio()
        print(f"PlatformIO: {pio}")
        build_envs(pio)
    else:
        print("Skipping build (--skip-build)")

    # Before anything is merged or copied, so neither a bad build nor a
    # half-refreshed error table can reach docs/firmware/latest/ or a release
    # asset.
    check_images_current(version)
    check_ota_slots()
    check_error_tables()

    print("\n--- Merging binaries ---")
    for board in RELEASE_BOARDS:
        merge_for_board(board)

    # The web flasher serves stable versions, except for boards that have none yet.
    published = WEB_FLASHER_BETA_BOARDS if "-" in version else WEB_FLASHER_BOARDS
    copied = []
    if published:
        print("\n--- Copying Full.bin to docs/firmware/latest/ ---")
        copied = copy_full_to_docs(version, published)
        write_version_file(version, "VERSION_BETA")
        if "-" not in version:
            write_version_file(version)

    print("\n" + "=" * 60)
    print(f"Release {version} ready.")
    print("=" * 60)

    if copied:
        print("\nCopied to docs/firmware/latest/ (for web flasher):")
        for name in copied:
            print(f"  {name}")
        print(f"  {'VERSION_BETA' if '-' in version else 'VERSION, VERSION_BETA'}  ({version})")

    ota_assets = list_ota_assets(version)
    if ota_assets:
        print(f"\nOTA assets ready in firmware/{version}/ (for `gh release create`):")
        for name in ota_assets:
            print(f"  {name}")

    old = find_old_full_bins(version, published) if copied else []
    if old:
        print(f"\nOlder Full.bin files still in docs/firmware/latest/ "
              f"(remove with `git rm` when no longer needed):")
        for name in old:
            print(f"  {name}")

    print("\nNext steps:")
    print("  git add include/config.h" + (" docs/firmware/latest/" if copied else ""))
    print(f'  git commit -m "release: {version}"')
    print("  git push        # first, or the tag lands on the old remote head")
    pre = " --prerelease" if "-" in version else ""
    print(f"  gh release create {version} firmware/{version}/*.bin{pre} --target $(git rev-parse HEAD) --notes \"...\"")


if __name__ == "__main__":
    main()
