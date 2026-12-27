"""PPM (P6) -> PNG with the standard library only: ppm2png.py <folder>"""
import pathlib, struct, sys, zlib

for p in pathlib.Path(sys.argv[1]).glob("*.ppm"):
    raw = p.read_bytes()
    _, size, _, px = raw.split(b"\n", 3)
    w, h = map(int, size.split())
    rows = b"".join(b"\0" + px[y * w * 3:(y + 1) * w * 3] for y in range(h))
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    p.with_suffix(".png").write_bytes(
        b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))
    p.unlink()
