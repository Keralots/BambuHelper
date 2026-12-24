"""Which toolchain an env builds with, and where that leaves its images.

Every env names core2 (Arduino 2.0.17) or core4 (Arduino 4.x) through its
`platform = ${coreN.platform}` line. The two live in separate core dirs and
workspaces - see tools/pio.ps1 - so an image must be picked up from the right
one: .pio/build/ may still hold an old core2 build of a board that has moved on.
"""

import re
import struct
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
IDF_OF_CORE = {"core2": "v4.", "core4": "v6."}
WINDOWS = sys.platform == "win32"


def core_of(env: str) -> str:
    """'core2' or 'core4', as named by the env itself."""
    for ini in [REPO_ROOT / "platformio.ini"] + sorted((REPO_ROOT / "boards").glob("*.ini")):
        m = re.search(r"^\[env:%s\]\n(.*?)(?=^\[|\Z)" % re.escape(env),
                      ini.read_text(encoding="utf-8"), re.M | re.S)
        if not m:
            continue
        cores = re.findall(r"^platform\s*=\s*\$\{(core[24])\.platform\}", m.group(1), re.M)
        if len(cores) != 1:
            sys.exit(f"error: env {env} in {ini.name} must name exactly one toolchain (core2/core4)")
        return cores[0]
    sys.exit(f"error: env {env} not found")


def build_dir(env: str) -> Path:
    """Where a local build of `env` puts its images."""
    if core_of(env) == "core2":
        return REPO_ROOT / ".pio" / "build" / env
    return REPO_ROOT / (".pio-core4" if WINDOWS else ".pio/core4") / "build" / env


def build(envs, pio_path: str):
    """Build every env with its own toolchain, one after the other. Exits on failure."""
    core2 = [e for e in envs if core_of(e) == "core2"]
    core4 = [e for e in envs if core_of(e) == "core4"]
    cmds = []
    if core2:
        cmds.append([pio_path, "run"] + [a for e in core2 for a in ("-e", e)])
    if WINDOWS:
        cmds += [["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                  str(REPO_ROOT / "tools" / "pio.ps1"), "-e", e] for e in core4]
    elif core4:
        cmds.append([pio_path, "run", "-c", "platformio-core4.ini"] + [a for e in core4 for a in ("-e", e)])
    for cmd in cmds:
        print(f"\n$ {' '.join(cmd)}", flush=True)
        rc = subprocess.run(cmd, cwd=REPO_ROOT).returncode
        if rc:
            sys.exit(f"error: build failed with exit code {rc}")


def idf_version(image: Path) -> str:
    """ESP-IDF version from the app descriptor, '' if there is none."""
    head = image.read_bytes()[:288]
    if len(head) < 288 or struct.unpack_from("<I", head, 32)[0] != 0xABCD5432:
        return ""
    return head[144:176].split(b"\0")[0].decode("ascii", "replace")


def app_slot_bytes(partitions: Path) -> int:
    """Size of the smallest app partition in a built partitions.bin, 0 if none."""
    data = partitions.read_bytes()
    sizes = []
    for i in range(0, len(data) - 31, 32):
        magic, kind, _sub, _off, size = struct.unpack_from("<HBBII", data, i)
        if magic != 0x50AA:
            break
        if kind == 0:
            sizes.append(size)
    return min(sizes, default=0)
