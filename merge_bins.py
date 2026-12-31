#!/usr/bin/env python3
"""
Create BambuHelper release firmware files.

Usage:
    python merge_bins.py                    # auto-reads version, builds esp32s3
    python merge_bins.py --board cyd        # build CYD firmware
    python merge_bins.py --board tzt_2432   # build TZT L1435-2.4 firmware
    python merge_bins.py --board cyd_2432s024 # build CYD 2.4" ESP32-2432S024 firmware
    python merge_bins.py --board esp32c3    # build ESP32-C3 firmware
    python merge_bins.py --board esp32s3_round  # build ESP32-S3 + GC9A01 round firmware
    python merge_bins.py --board esp32c3_round  # build ESP32-C3 + GC9A01 round firmware
    python merge_bins.py --board esp32s3_zero  # build Waveshare ESP32-S3-Zero firmware
    python merge_bins.py --board ws_lcd_200 # build Waveshare 2.0 firmware
    python merge_bins.py --board ws_lcd_154 # build Waveshare 1.54 firmware
    python merge_bins.py --board ws_lcd_280 # build Waveshare 2.8 firmware (community)
    python merge_bins.py --board ws_lcd_350 # build Waveshare 3.5 firmware (community)
    python merge_bins.py --board freenove_fnk0104s # build Freenove FNK0104S 4.0 firmware (community)
    python merge_bins.py --board ws_lcd_128_nt # build Waveshare LCD 1.28 round firmware (community)
    python merge_bins.py --board ws_amoled_175 # build Waveshare AMOLED 1.75 firmware (experimental)
    python merge_bins.py --board viewe_knob_150 # build VIEWE 1.5 knob firmware
    python merge_bins.py --board viewe_lcd_350 # build VIEWE 3.5 firmware
    python merge_bins.py --board ws_p4_7b  # build Waveshare 7" ESP32-P4 firmware
    python merge_bins.py --board viewe_p4_7 # build VIEWE 7" ESP32-P4 firmware
    python merge_bins.py --board viewe_s31_43 # build VIEWE 4.3" ESP32-S31 firmware
    python merge_bins.py --board m5_stopwatch  # build M5Stack StopWatch firmware (community)
    python merge_bins.py --board fysetc_c3_128 # build FYSETC C3 1.28 round firmware (community)
    python merge_bins.py --board jc3248w535 # build Guition JC3248W535 firmware
    python merge_bins.py --board sc05_x    # build Panlee SC05_X / ZX2D80CE02S firmware
    python merge_bins.py --all              # build all board variants
    python merge_bins.py v2.5               # override version
    python merge_bins.py --ota              # OTA binary only
    python merge_bins.py --full             # Full (WebFlasher) binary only

Output:
    firmware/v2.5/BambuHelper-esp32s3-v2.5-Full.bin
    firmware/v2.5/BambuHelper-esp32s3-v2.5-ota.bin
    firmware/v2.5/BambuHelper-esp32s3_zero-v2.5-Full.bin
    firmware/v2.5/BambuHelper-esp32s3_zero-v2.5-ota.bin
    firmware/v2.5/BambuHelper-cyd-v2.5-Full.bin
    firmware/v2.5/BambuHelper-cyd-v2.5-ota.bin
    firmware/v2.5/BambuHelper-tzt_2432-v2.5-Full.bin
    firmware/v2.5/BambuHelper-tzt_2432-v2.5-ota.bin
    firmware/v2.5/BambuHelper-ws_lcd_200-v2.5-Full.bin
    firmware/v2.5/BambuHelper-ws_lcd_200-v2.5-ota.bin
    firmware/v2.5/BambuHelper-ws_lcd_154-v2.5-Full.bin
    firmware/v2.5/BambuHelper-ws_lcd_154-v2.5-ota.bin
    firmware/v2.5/BambuHelper-esp32c3-v2.5-Full.bin
    firmware/v2.5/BambuHelper-esp32c3-v2.5-ota.bin
"""

import argparse
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'tools'))
import toolchain  # noqa: E402

# Canonical board configurations. board_id must match BOARD_VARIANT used by OTA.
BOARDS = {
    'esp32s3': {
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'esp32s3',
        'board_id': 'esp32s3',
    },
    'esp32s3_round': {
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'esp32s3_round',
        'board_id': 'esp32s3_round',
    },
    'esp32s3_zero': {
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'esp32s3_zero',
        'board_id': 'esp32s3_zero',
    },
    'esp32s3_zero_320': {
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'esp32s3_zero_320',
        'board_id': 'esp32s3_zero_320',
    },
    'cyd': {
        'bootloader_offset': 0x1000,    # Standard ESP32 starts at 0x1000
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'cyd',
        'board_id': 'cyd',
    },
    'tzt_2432': {
        'bootloader_offset': 0x1000,    # Standard ESP32 starts at 0x1000
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'tzt_2432',
        'board_id': 'tzt_2432',
    },
    'cyd_2432s024': {
        'bootloader_offset': 0x1000,    # Standard ESP32 starts at 0x1000
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'cyd_2432s024',
        'board_id': 'cyd_2432s024',
    },
    'ws_lcd_200': {
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'ws_lcd_200',
        'board_id': 'ws_lcd_200',
    },
    'ws_lcd_154': {
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'ws_lcd_154',
        'board_id': 'ws_lcd_154',
    },
    'ws_lcd_280': {
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'ws_lcd_280',
        'board_id': 'ws_lcd_280',
    },
    'ws_lcd_350': {
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'ws_lcd_350',
        'board_id': 'ws_lcd_350',
    },
    'freenove_fnk0104s': {               # community (#212)
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'freenove_fnk0104s',
        'board_id': 'freenove_fnk0104s',
    },
    'ws_lcd_128_nt': {                   # community (#196)
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'ws_lcd_128_nt',
        'board_id': 'ws_lcd_128_nt',
    },
    'ws_lcd_28c': {                      # community / untested (issue #171)
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'ws_lcd_28c',
        'board_id': 'ws_lcd_28c',
    },
    'ws_p4_7b': {
        'bootloader_offset': 0x2000,    # ESP32-P4
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'ws_p4_7b',
        'board_id': 'ws_p4_7b',
    },
    'viewe_p4_7': {
        'bootloader_offset': 0x2000,    # ESP32-P4
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'viewe_p4_7',
        'board_id': 'viewe_p4_7',
    },
    'viewe_s31_43': {
        'bootloader_offset': 0x2000,    # ESP32-S31
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'viewe_s31_43',
        'board_id': 'viewe_s31_43',
    },
    'ws_amoled_175': {                   # community
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'ws_amoled_175',
        'board_id': 'ws_amoled_175',
    },
    'viewe_knob_150': {
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'viewe_knob_150',
        'board_id': 'viewe_knob_150',
    },
    'viewe_lcd_350': {
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'viewe_lcd_350',
        'board_id': 'viewe_lcd_350',
    },
    'm5_stopwatch': {                    # community
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'm5_stopwatch',
        'board_id': 'm5_stopwatch',
    },
    'jc3248w535': {
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'jc3248w535',
        'board_id': 'jc3248w535',
    },
    'wt32_sc01_plus': {                  # community / experimental (issue #123)
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'wt32_sc01_plus',
        'board_id': 'wt32_sc01_plus',
    },
    'es3n28p': {                         # community (issue #125), hw-unconfirmed
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'es3n28p',
        'board_id': 'es3n28p',
    },
    'sc05_x': {                          # community / experimental (ZX2D80CE02S)
        'bootloader_offset': 0x0,       # ESP32-S3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'sc05_x',
        'board_id': 'sc05_x',
    },
    'esp32c3': {
        'bootloader_offset': 0x0,       # ESP32-C3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'esp32c3',
        'board_id': 'esp32c3',
    },
    'esp32c3_round': {
        'bootloader_offset': 0x0,       # ESP32-C3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'esp32c3_round',
        'board_id': 'esp32c3_round',
    },
    'fysetc_c3_128': {                   # community (#221)
        'bootloader_offset': 0x0,       # ESP32-C3 starts at 0x0
        'partitions_offset': 0x8000,
        'firmware_offset': 0x10000,
        'build_env': 'fysetc_c3_128',
        'board_id': 'fysetc_c3_128',
    },
}

BOARD_ALIASES = {
    's3': 'esp32s3',
    'esp32s3': 'esp32s3',
    's3round': 'esp32s3_round',
    's3_round': 'esp32s3_round',
    'esp32s3_round': 'esp32s3_round',
    's3zero': 'esp32s3_zero',
    's3_zero': 'esp32s3_zero',
    'esp32s3_zero': 'esp32s3_zero',
    's3zero320': 'esp32s3_zero_320',
    's3_zero_320': 'esp32s3_zero_320',
    'esp32s3_zero_320': 'esp32s3_zero_320',
    'cyd': 'cyd',
    'cyd_2432s024': 'cyd_2432s024',
    'cyd24': 'cyd_2432s024',
    'tzt': 'tzt_2432',
    'tzt_2432': 'tzt_2432',
    'ws': 'ws_lcd_200',
    'ws_lcd_200': 'ws_lcd_200',
    'ws154': 'ws_lcd_154',
    'ws_lcd_154': 'ws_lcd_154',
    'ws280': 'ws_lcd_280',
    'ws_lcd_280': 'ws_lcd_280',
    'ws350': 'ws_lcd_350',
    'ws_lcd_350': 'ws_lcd_350',
    'fnk0104s': 'freenove_fnk0104s',
    'freenove_fnk0104s': 'freenove_fnk0104s',
    'ws128nt': 'ws_lcd_128_nt',
    'ws_lcd_128_nt': 'ws_lcd_128_nt',
    'ws28c': 'ws_lcd_28c',
    'ws_lcd_28c': 'ws_lcd_28c',
    'ws_p4_7b': 'ws_p4_7b',
    'viewe_p4_7': 'viewe_p4_7',
    'viewe_s31_43': 'viewe_s31_43',
    'amoled175': 'ws_amoled_175',
    'ws_amoled_175': 'ws_amoled_175',
    'viewe_knob_150': 'viewe_knob_150',
    'viewe_lcd_350': 'viewe_lcd_350',
    'stopwatch': 'm5_stopwatch',
    'm5_stopwatch': 'm5_stopwatch',
    'jc': 'jc3248w535',
    'jc3248w535': 'jc3248w535',
    'sc01': 'wt32_sc01_plus',
    'sc01plus': 'wt32_sc01_plus',
    'wt32_sc01_plus': 'wt32_sc01_plus',
    'sc05': 'sc05_x',
    'sc05x': 'sc05_x',
    'sc05_x': 'sc05_x',
    'zx2d80ce02s': 'sc05_x',
    'wt32s3_28s': 'sc05_x',
    'es3n28p': 'es3n28p',
    'es3': 'es3n28p',
    'c3': 'esp32c3',
    'esp32c3': 'esp32c3',
    'c3round': 'esp32c3_round',
    'c3_round': 'esp32c3_round',
    'esp32c3_round': 'esp32c3_round',
    'fysetc': 'fysetc_c3_128',
    'fysetc_c3_128': 'fysetc_c3_128',
}

CONFIG_H = os.path.join('include', 'config.h')


def read_version_from_config():
    """Extract FW_VERSION from config.h."""
    if not os.path.exists(CONFIG_H):
        return None
    with open(CONFIG_H, 'r') as f:
        for line in f:
            m = re.match(r'#define\s+FW_VERSION\s+"([^"]+)"', line)
            if m:
                return m.group(1)
    return None


def get_paths(version, board):
    """Return output directory and file paths for a given version and board."""
    cfg = BOARDS[board]
    out_dir = os.path.join('firmware', version)
    board_id = cfg['board_id']
    full = os.path.join(out_dir, f'BambuHelper-{board_id}-{version}-Full.bin')
    ota = os.path.join(out_dir, f'BambuHelper-{board_id}-{version}-ota.bin')
    return out_dir, full, ota


def resolve_board(board):
    """Map CLI alias to canonical board id used by BOARD_VARIANT and release assets."""
    return BOARD_ALIASES[board]


def build_outputs(version, board, ota_only=False, full_only=False):
    """Build requested output files for one board."""
    out_dir, merged_path, ota_path = get_paths(version, board)
    print(f"Version: {version}  Board: {board}\n")

    if ota_only:
        return create_ota_binary(out_dir, ota_path, board)
    if full_only:
        return merge_binaries(out_dir, merged_path, board)

    s1 = merge_binaries(out_dir, merged_path, board)
    s2 = create_ota_binary(out_dir, ota_path, board)
    success = s1 and s2

    if success:
        board_id = BOARDS[board]['board_id']
        print(f"\n{'='*60}")
        print(f"Release {version} ({board_id}) ready in {out_dir}/")
        print(f"{'='*60}")
        print(f"\nGitHub Release - attach both files:")
        print(f"  BambuHelper-{board_id}-{version}-Full.bin  - new users (ESP Web Flasher)")
        print(f"  BambuHelper-{board_id}-{version}-ota.bin   - existing users (Web UI update)")

    return success


def create_ota_binary(out_dir, out_path, board):
    """Copy firmware.bin as OTA update file."""
    cfg = BOARDS[board]
    firmware = os.path.join(toolchain.build_dir(cfg['build_env']), 'firmware.bin')
    if not os.path.exists(firmware):
        print(f"Error: {firmware} not found. Build {cfg['build_env']} first.")
        return False

    os.makedirs(out_dir, exist_ok=True)

    with open(firmware, 'rb') as src, open(out_path, 'wb') as dst:
        dst.write(src.read())

    size = os.path.getsize(out_path)
    print(f"  OTA:  {out_path} ({size / 1024:.1f} KB)")
    return True


def merge_binaries(out_dir, out_path, board):
    """Merge bootloader + partitions + boot_app0 + firmware into a single flashable binary."""
    cfg = BOARDS[board]
    build_dir = toolchain.build_dir(cfg['build_env'])
    bootloader = os.path.join(build_dir, 'bootloader.bin')
    partitions = os.path.join(build_dir, 'partitions.bin')
    firmware = os.path.join(build_dir, 'firmware.bin')

    # boot_app0.bin initialises the OTA-data partition so the bootloader
    # knows which app slot to run.  PlatformIO flashes it automatically
    # during USB upload, but the merged Full binary must include it too.
    boot_app0 = None
    for candidate in [
        os.path.join(build_dir, 'boot_app0.bin'),
        os.path.expanduser(
            '~/.platformio/packages/framework-arduinoespressif32/'
            'tools/partitions/boot_app0.bin'),
        os.path.join(
            'C:/', '.platformio', 'packages',
            'framework-arduinoespressif32',
            'tools', 'partitions', 'boot_app0.bin'),
    ]:
        if os.path.exists(candidate):
            boot_app0 = candidate
            break
    if boot_app0 is None:
        print("Error: boot_app0.bin not found.")
        return False

    for path in [bootloader, partitions, firmware]:
        if not os.path.exists(path):
            print(f"Error: {path} not found. Build {cfg['build_env']} first.")
            return False

    os.makedirs(out_dir, exist_ok=True)

    bl_offset = cfg['bootloader_offset']
    pt_offset = cfg['partitions_offset']
    otadata_offset = 0xE000
    fw_offset = cfg['firmware_offset']

    with open(out_path, 'wb') as out:
        # Pad to bootloader offset
        if bl_offset > 0:
            out.write(b'\xFF' * bl_offset)

        with open(bootloader, 'rb') as f:
            bl = f.read()
            out.write(bl)

        # Pad to partitions offset
        current = bl_offset + len(bl)
        if current > pt_offset:
            print(f"Error: {bootloader} runs into the partition table.")
            return False
        out.write(b'\xFF' * (pt_offset - current))

        with open(partitions, 'rb') as f:
            pt = f.read()
            out.write(pt)

        # Pad to OTA data offset and write boot_app0.bin
        current = pt_offset + len(pt)
        out.write(b'\xFF' * (otadata_offset - current))

        with open(boot_app0, 'rb') as f:
            ota = f.read()
            out.write(ota)

        # Pad to firmware offset
        current = otadata_offset + len(ota)
        out.write(b'\xFF' * (fw_offset - current))

        with open(firmware, 'rb') as f:
            fw = f.read()
            out.write(fw)

    total = os.path.getsize(out_path)
    print(f"  Full: {out_path} ({total / 1024:.1f} KB)")
    return True


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description='Create BambuHelper release firmware')
    parser.add_argument('version', nargs='?', default=None, help='Version (default: read from config.h)')
    parser.add_argument('--board', choices=list(BOARD_ALIASES.keys()), default='esp32s3',
                        help='Board target (aliases supported: s3, c3, ws)')
    parser.add_argument('--all', action='store_true', help='Generate binaries for all supported boards')
    parser.add_argument('--ota', action='store_true', help='OTA binary only')
    parser.add_argument('--full', action='store_true', help='Full (WebFlasher) binary only')
    args = parser.parse_args()

    version = args.version or read_version_from_config()
    if not version:
        print("Error: could not read FW_VERSION from config.h. Pass version as argument.")
        sys.exit(1)

    if args.all:
        success = True
        for idx, board in enumerate(BOARDS.keys()):
            if idx > 0:
                print(f"\n{'-'*60}\n")
            success = build_outputs(version, board, ota_only=args.ota, full_only=args.full) and success
    else:
        board = resolve_board(args.board)
        success = build_outputs(version, board, ota_only=args.ota, full_only=args.full)

    sys.exit(0 if success else 1)
