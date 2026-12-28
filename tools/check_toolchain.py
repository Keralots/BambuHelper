"""Pre-build step: stop a core4 build that shares its core dir with core2.

The two platforms break each other's packages in one folder (see tools/pio.ps1).
PlatformIO 6.1 refuses a core4 board by itself; 6.2 and newer would build it into
the shared folder and leave the core2 boards broken. A folder that only holds
core4 is fine, which is how the CI builds.
"""
import json
import os
import sys
from pathlib import Path


def core2_platform(core_dir):
    """Version of an espressif32 6.x platform installed in core_dir, '' if none."""
    for manifest in sorted(Path(core_dir).glob("platforms/*/platform.json")):
        data = json.loads(manifest.read_text(encoding="utf-8"))
        version = str(data.get("version", ""))
        if data.get("name") == "espressif32" and version.split(".")[0] == "6":
            return version
    return ""


def check(env_name, platform, core_dir):
    """Error text, or '' when the build may go on."""
    if "pioarduino" not in platform:
        return ""
    found = core2_platform(core_dir)
    if not found:
        return ""
    unset = "env -u PLATFORMIO_CORE_DIR " if os.environ.get("PLATFORMIO_CORE_DIR") else ""
    return (
        f"\n*** {env_name} needs the core4 toolchain, but {core_dir} also holds core2 "
        f"(espressif32 {found}).\n"
        "*** The two break each other in one folder. Build this board with:\n"
        f"***   Windows:       powershell -ExecutionPolicy Bypass -File tools\\pio.ps1 -e {env_name}\n"
        f"***   Linux / macOS: {unset}pio run -c platformio-core4.ini -e {env_name}\n"
        "*** See \"Building From Source\" in README.md.\n"
    )


if "Import" in globals():
    Import("env")  # noqa: F821 - injected by PlatformIO/SCons
    error = check(env["PIOENV"], env.GetProjectOption("platform"),  # noqa: F821
                  env.subst("$PROJECT_CORE_DIR"))  # noqa: F821
    if error:
        sys.stderr.write(error)
        env.Exit(1)  # noqa: F821
