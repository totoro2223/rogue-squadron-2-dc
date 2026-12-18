#!/usr/bin/env python3
"""Pack the extracted craft models into the files the Dreamcast viewer loads.

Format R2M2, little-endian, everything 4 byte aligned:
  magic, u32 texture count, f32 radius, u32 batch count
  per texture: u16 width, u16 height, RGB565 pixels
  per batch: i32 texture (-1 none), u32 vertex count, then per vertex
    f32 x, y, z, u, v, u32 ARGB, u32 1 if it ends its strip
Centred on the origin.

Usage:
  python tools/dreamcast/pack.py <extracted data dir> <out dir>
  python tools/dreamcast/pack.py --test
"""
import glob
import math
import os
import struct
import sys

import mesh
import vq

LIGHT = (0.37, 0.81, 0.45)


def shade(normal, color):
    """The material colour under a fixed light. ponytail: baked in model space,
    so the light turns with the ship; light at run time when the game needs it."""
    length = math.sqrt(sum(c * c for c in normal)) or 1
    lit = sum(a * b for a, b in zip(normal, LIGHT)) / length
    level = min(255, int(60 + 195 * (0.5 + 0.5 * lit)))
    r, g, b = (c * level // 255 for c in color)
    return 0xFF000000 | r << 16 | g << 8 | b


def rgb565(image):
    return b"".join(struct.pack("<H", (r >> 3) << 11 | (g >> 2) << 5 | b >> 3)
                    for r, g, b in zip(image[0::3], image[1::3], image[2::3]))


VQ_FROM = 16  # the textures at least this wide (both ways) are VQ: an eighth of the size


def texel_data(width, height, image, clear=None):
    """u16 width (with vq.FLAG when VQ), u16 height, then the texels: RGB565 twiddled by the loader,
    or the codebook and indices of a VQ texture (made square). With a `clear` mask (0 or 255 per texel)
    the texels are ARGB1555 and the width carries vq.PUNCH."""
    punch = vq.PUNCH if clear else 0
    if min(width, height) >= VQ_FROM:
        side, data = vq.encode(width, height, image, clear)
        return struct.pack("<2H", side | vq.FLAG | vq.MIPS | punch, side) + data
    if clear:
        texels = struct.pack("<%dH" % (width * height), *(
            (0x8000 if clear[i] else 0) | image[3 * i] >> 3 << 10 | image[3 * i + 1] >> 3 << 5 | image[3 * i + 2] >> 3
            for i in range(width * height)))
        return struct.pack("<2H", width | punch, height) + texels
    return struct.pack("<2H", width, height) + rgb565(image)


def pack(meshes, mats, centred=True):
    batches = {}
    for _, _, strips, material in meshes:
        batches.setdefault(material, []).extend(s for s in strips if len(s) >= 3)
    points = [p for strips in batches.values() for s in strips for p, _, _ in s]
    middle = [(min(c) + max(c)) / 2 for c in zip(*points)] if centred else [0, 0, 0]  # a room keeps its origin
    radius = max(math.dist(p, middle) for p in points)

    textures, body = [], []
    for material, strips in sorted(batches.items()):
        color, texture = mats[material]
        if texture:
            width, height, image = texture
            textures.append(texel_data(width, height, image))
        body.append(struct.pack("<iI", len(textures) - 1 if texture else -1, sum(map(len, strips))))
        body += [struct.pack("<5f2I", *(p[k] - middle[k] for k in range(3)), *uv,
                             shade(n, color), i == len(s) - 1)
                 for s in strips for i, (p, n, uv) in enumerate(s)]
    head = struct.pack("<4sIfI", b"R2M2", len(textures), radius, len(batches))
    return head + b"".join(textures) + b"".join(body)


def test():
    corners = [((0, 0, 0), (0, 0, 1), (0, 0)), ((2, 0, 0), (0, 0, 1), (1, 0)),
               ((0, 2, 0), (0, 0, 1), (0, 1))]
    plain = (255, 255, 255), None
    red = (255, 255, 255), (8, 8, b"\xff\0\0" * 64)
    out = pack([(None, None, [corners], 1), (None, None, [corners], 0)], [red, plain])
    assert out[:8] == b"R2M2\x01\0\0\0" and struct.unpack_from("<I", out, 12) == (2,)
    assert struct.unpack_from("<2HH", out, 16) == (8, 8, 0xF800)
    at = 16 + 4 + 128  # first batch: the textured material
    assert struct.unpack_from("<iI3f", out, at) == (0, 3, -1, -1, 0)
    assert [struct.unpack_from("<I", out, at + 8 + 28 * i + 24)[0] for i in range(3)] == [0, 0, 1]
    assert struct.unpack_from("<i", out, at + 8 + 3 * 28) == (-1,)
    assert len(out) == at + 2 * (8 + 3 * 28)
    print("ok")


if __name__ == "__main__":
    if sys.argv[1:] == ["--test"]:
        test()
    elif len(sys.argv) == 3:
        os.makedirs(sys.argv[2], exist_ok=True)
        found = sorted(glob.glob(os.path.join(sys.argv[1], "plCraft", "*_wm")))
        if not found:
            sys.exit("no craft models in " + sys.argv[1])
        for path in found:
            name = os.path.basename(path)[:-len("_wm")]
            with open(path, "rb") as f:
                raw = f.read()
            data = pack(mesh.load(raw), mesh.materials(raw))
            with open(os.path.join(sys.argv[2], name + ".r2m"), "wb") as f:
                f.write(data)
            print(f"{name}: {len(data) // 1024} KB")
    else:
        sys.exit(__doc__)
