#!/usr/bin/env python3
"""VQ textures for the PowerVR: 2 KB codebook + one byte per 2x2 texels, twiddled. An eighth of
the size of RGB565, so a texture can have twice the side in less memory. Uses KallistiOS's pvrtex
(its ELBG codebook search) and a cache, as encoding takes a moment.

  encode(width, height, rgb)  ->  (side, bytes)   rgb: 3 bytes per texel; side: the texture is made square

Usage: python tools/dreamcast/vq.py --test
"""
import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import zlib

PVRTEX = os.environ.get("PVRTEX", r"D:\DreamSDK\opt\toolchains\dc\kos\utils\pvrtex\pvrtex.exe")
CACHE = os.path.join(tempfile.gettempdir(), "r2dc_vq")
FLAG = 0x8000  # in the width of a texture of a level or craft file: it is VQ
MIPS = 0x4000  # ... and it carries mipmaps (all textures made here do)
PUNCH = 0x2000  # its texels are ARGB1555: clear ones are not drawn


def png(width, height, rgb, channels=3):
    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))

    rows = b"".join(b"\0" + rgb[y * width * channels:(y + 1) * width * channels] for y in range(height))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", width, height, 8, 2 if channels == 3 else 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


def square(width, height, rgb, channels=3):
    """The same picture as a square (the hardware wants VQ textures square): each axis stretched, nearest."""
    side = max(width, height)
    if width == height:
        return side, rgb
    out = bytearray()
    for y in range(side):
        row = (y * height // side) * width
        for x in range(side):
            at = (row + x * width // side) * channels
            out += rgb[at:at + channels]
    return side, bytes(out)


def size(side):
    """Bytes of a mipmapped VQ texture: codebook, a byte per 2x2 texels of every level, one more for 1x1."""
    return 2048 + sum((s * s) // 4 for s in (side >> i for i in range(side.bit_length() - 1))) + 1


def encode(width, height, rgb, clear=None):
    channels = 4 if clear else 3
    if clear:
        rgb = b"".join(rgb[3 * i:3 * i + 3] + clear[i:i + 1] for i in range(width * height))
    side, rgb = square(width, height, rgb, channels)
    key = hashlib.sha1((b"a" if clear else b"m") + struct.pack("<2I", width, height) + rgb).hexdigest()
    cached = os.path.join(CACHE, key)
    if os.path.exists(cached):
        with open(cached, "rb") as f:
            return side, f.read()
    os.makedirs(CACHE, exist_ok=True)
    src, dst = cached + ".png", cached + ".pvr"
    with open(src, "wb") as f:
        f.write(png(side, side, rgb, channels))
    subprocess.run([PVRTEX, "-i", src, "-o", dst, "-f", "ARGB1555" if clear else "RGB565", "-c", "-m"], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    with open(dst, "rb") as f:
        pvr = f.read()
    os.remove(src), os.remove(dst)
    start = pvr.index(b"PVRT") + 16  # PVRT, u32 size, then 8 bytes of format and size
    data = pvr[start:]
    assert len(data) == size(side), (len(data), side)
    with open(cached, "wb") as f:
        f.write(data)
    return side, data


def test():
    ramp = b"".join(bytes((x * 4, y * 4, 128)) for y in range(64) for x in range(64))
    side, data = encode(64, 64, ramp)
    assert side == 64 and len(data) == size(64) == 3414
    assert square(2, 1, bytes(6)) == (2, bytes(12))
    print("ok")


if __name__ == "__main__":
    if sys.argv[1:] == ["--test"]:
        test()
    else:
        sys.exit(__doc__)
