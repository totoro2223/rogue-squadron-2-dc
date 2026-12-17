#!/usr/bin/env python3
"""Extract the height field of a level file (lvlPackNN/lMM/KK) of your own disc.

The "dat" section holds, at +0x44, the offset of the terrain header: +0x24 three
f32 scales (x, height, z), +0x30 u16 width and depth in points, +0x90 u32 offset
(from the header) of the heights, one signed byte per point, row by row.

Usage:
  python tools/dreamcast/terrain.py <level file> <relief.png>
  python tools/dreamcast/terrain.py --pack <level file> <out.r2t>
  python tools/dreamcast/terrain.py --test

Format R2T1, little-endian: magic, u16 width, u16 depth, f32 metres per cell,
f32 metres per height step, width*depth s8 heights, width*depth u8 light.
"""
import math
import os
import struct
import sys

import mesh

SUN = (0.53, 0.66, 0.53)


def load(data):
    """(heights as signed bytes, width, depth, cell size, height step)."""
    start, _ = mesh.sections(data)["dat"]
    head = start + struct.unpack_from(">I", data, start + 0x44)[0]
    cell, step, cell_z = struct.unpack_from(">3f", data, head + 0x24)
    width, depth = struct.unpack_from(">2H", data, head + 0x30)
    at = head + struct.unpack_from(">I", data, head + 0x90)[0]
    heights = data[at:at + width * depth]
    if cell != cell_z or not (1 < width <= 2049 and 1 < depth <= 2049) or len(heights) != width * depth:
        raise ValueError("not a terrain header")
    return heights, width, depth, cell, step


def light(heights, width, depth, cell, step):
    """One byte of sunlight per point, from the slope around it."""
    s = memoryview(heights).cast("b").tolist()
    out = bytearray(width * depth)
    slope = step / (2 * cell)
    for z in range(depth):
        for x in range(width):
            i = z * width + x
            dx = (s[i + (x < width - 1)] - s[i - (x > 0)]) * slope
            dz = (s[i + width * (z < depth - 1)] - s[i - width * (z > 0)]) * slope
            lit = (SUN[1] - SUN[0] * dx - SUN[2] * dz) / math.sqrt(dx * dx + 1 + dz * dz)
            out[i] = max(0, min(255, int(90 + 165 * lit)))
    return bytes(out)


def pack(data):
    heights, width, depth, cell, step = load(data)
    head = struct.pack("<4s2H2f", b"R2T1", width, depth, cell, step)
    return head + heights + light(heights, width, depth, cell, step)


def test():
    dat = bytearray(0x200)
    struct.pack_into(">I", dat, 0x44, 0x80)
    struct.pack_into(">3f", dat, 0x80 + 0x24, 16, 1.6, 16)
    struct.pack_into(">2H", dat, 0x80 + 0x30, 3, 2)
    struct.pack_into(">I", dat, 0x80 + 0x90, 0x100)
    dat[0x180:0x186] = bytes([0, 0, 0, 0, 10, 246])
    entry = struct.pack(">32s4I", b"dat", 0, len(dat), 0, 0)
    out = pack(bytes(dat) + entry + bytes(44) + struct.pack(">I", 96))
    assert out[:8] == b"R2T1\x03\0\x02\0" and len(out) == 16 + 12
    assert out[16:22] == bytes([0, 0, 0, 0, 10, 246])
    assert light(bytes(4), 2, 2, 16, 1.6) == bytes([int(90 + 165 * SUN[1])]) * 4
    print("ok")


if __name__ == "__main__":
    if sys.argv[1:] == ["--test"]:
        test()
    elif len(sys.argv) == 4 and sys.argv[1] == "--pack":
        with open(sys.argv[2], "rb") as f:
            out = pack(f.read())
        os.makedirs(os.path.dirname(sys.argv[3]) or ".", exist_ok=True)
        with open(sys.argv[3], "wb") as f:
            f.write(out)
        print(f"terrain: {len(out) // 1024} KB")
    elif len(sys.argv) == 3:
        from PIL import Image
        with open(sys.argv[1], "rb") as f:
            heights, width, depth, cell, step = load(f.read())
        Image.frombytes("L", (width, depth), light(heights, width, depth, cell, step)).save(sys.argv[2])
        s = memoryview(heights).cast("b").tolist()
        print(f"{width}x{depth} points, {cell:g} m per cell, heights {min(s) * step:.0f} to {max(s) * step:.0f} m")
    else:
        sys.exit(__doc__)
