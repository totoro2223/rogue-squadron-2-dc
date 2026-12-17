"""The game's own interface art, from the extracted disc, for the Dreamcast build.

python ui_assets.py <extracted data dir> <disc dir>

Writes <disc dir>/ui.r2u: u32 "R2UI", u32 count, then per sprite u16 width, height,
texture width, height (powers of two), u32 offset, and the ARGB4444 pixels
(texture size, rows top to bottom). And <disc dir>/title.r2b: the title picture,
1024 x 512 RGB565, the 640 x 450 image in the top left corner.
The order of SPRITES is the order of the Sprite enum in ui.h.
"""
import os
import struct
import sys


# (file, entry in the staticGame container or None)
SPRITES = [
    ("staticGame/us", "sLfNumbers"),   # 10 digits, 27 wide each
    ("staticGame/us", "sLfOuter"),     # ring of the left gauge
    ("staticGame/us", "sRdFrame"),     # radar panel
    ("staticGame/us", "sRdFrameA"),    # radar arc
    ("staticGame/us", "sRdObj"),       # radar blip
    ("staticGame/us", "hud_cross_l"),  # crosshair
    ("staticGame/us", "hud_cross_ll"),
    ("staticGame/us", "hud_cross_rl"),
    ("staticGame/us", "hud_lock_l"),   # lock-on brackets
    ("staticGame/us", "hud_lock_s"),
    ("staticGame/us", "hud_lckarw_c"),
    ("overlays/titleStart", None),
    ("overlays/titleOptions", None),
]


def a3(v):
    if v & 0x8000:
        return (v >> 10 & 31) * 255 // 31, (v >> 5 & 31) * 255 // 31, (v & 31) * 255 // 31, 255
    return (v >> 8 & 15) * 17, (v >> 4 & 15) * 17, (v & 15) * 17, (v >> 12 & 7) * 255 // 7


def decode(d, off):
    """RGBA Image of the texture whose 32 byte header is at off. The game's own format codes."""
    w, h, f = struct.unpack_from(">HHH", d, off)
    p = off + 32
    px = {}
    if f in (0, 1, 2, 3, 5, 9):  # I4, I8, IA4, IA8, C8 + RGB5A3 palette, RGB5A3
        bw, bh = {0: (8, 8), 1: (8, 4), 2: (8, 4), 3: (4, 4), 5: (8, 4), 9: (4, 4)}[f]
        W, H = -(-w // bw) * bw, -(-h // bh) * bh
        pal = None
        if f == 5:
            pal = [a3(struct.unpack_from(">H", d, p + W * H + 2 * i)[0]) for i in range(256)]
        for ty in range(0, H, bh):
            for tx in range(0, W, bw):
                for y in range(bh):
                    for x in range(bw):
                        if f == 0:
                            v = d[p + (y * 8 + x) // 2]
                            v = (v >> 4 if x % 2 == 0 else v & 15) * 17
                            c = (v, v, v, v)
                        elif f == 1:
                            v = d[p]; p += 1; c = (v, v, v, v)
                        elif f == 2:
                            v = d[p]; p += 1; i = (v & 15) * 17; c = (i, i, i, (v >> 4) * 17)
                        elif f == 3:
                            c = (d[p + 1],) * 3 + (d[p],); p += 2
                        elif f == 5:
                            c = pal[d[p]]; p += 1
                        else:
                            c = a3(struct.unpack_from(">H", d, p)[0]); p += 2
                        px[tx + x, ty + y] = c
                if f == 0:
                    p += 32
    elif f in (0x0a, 0x0b):  # RGBA8: 4 x 4 tiles, AR then GB
        for ty in range(0, -(-h // 4) * 4, 4):
            for tx in range(0, -(-w // 4) * 4, 4):
                for i in range(16):
                    a, r = d[p + 2 * i], d[p + 2 * i + 1]
                    g, b = d[p + 32 + 2 * i], d[p + 33 + 2 * i]
                    px[tx + i % 4, ty + i // 4] = (r, g, b, a)
                p += 64
    elif f == 0x0c:  # CMPR: 8 x 8 tiles of four DXT1 blocks
        def rgb(c):
            return (c >> 11) * 255 // 31, (c >> 5 & 63) * 255 // 63, (c & 31) * 255 // 31
        for ty in range(0, h, 8):
            for tx in range(0, w, 8):
                for bx, by in ((0, 0), (4, 0), (0, 4), (4, 4)):
                    c0, c1, bits = struct.unpack_from(">HHI", d, p)
                    p += 8
                    u, v = rgb(c0), rgb(c1)
                    if c0 > c1:
                        pal = [u, v, tuple((5 * i + 3 * j) >> 3 for i, j in zip(u, v)),
                               tuple((3 * i + 5 * j) >> 3 for i, j in zip(u, v))]
                    else:
                        mid = tuple((i + j) >> 1 for i, j in zip(u, v))
                        pal = [u, v, mid, mid]
                    for i in range(16):
                        px[tx + bx + (i & 3), ty + by + (i >> 2)] = pal[bits >> (30 - 2 * i) & 3] + (255,)
    else:
        raise ValueError("texture format %d" % f)
    return w, h, px


def entry(d, name):
    length = struct.unpack_from(">I", d, len(d) - 4)[0]
    for at in range(len(d) - length, len(d), 48):
        if d[at:at + 32].split(b"\0")[0].decode() == name:
            return struct.unpack_from(">I", d, at + 32)[0]
    raise KeyError(name)


def pow2(n):
    p = 8
    while p < n:
        p *= 2
    return p


def argb4444(w, h, px, tw, th):
    out = bytearray()
    for y in range(th):
        for x in range(tw):
            r, g, b, a = px[x, y] if x < w and y < h else (0, 0, 0, 0)
            out += struct.pack("<H", (a >> 4) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | b >> 4)
    return bytes(out)


def main(source, out):
    os.makedirs(out, exist_ok=True)
    blobs, head = [], b""
    count = len(SPRITES)
    at = 8 + 12 * count
    for path, name in SPRITES:
        d = open(os.path.join(source, path), "rb").read()
        w, h, px = decode(d, entry(d, name) if name else 0)
        tw, th = pow2(w), pow2(h)
        data = argb4444(w, h, px, tw, th)
        head += struct.pack("<HHHHI", w, h, tw, th, at)
        blobs.append(data)
        at += len(data)
    with open(os.path.join(out, "ui.r2u"), "wb") as f:
        f.write(b"R2UI" + struct.pack("<I", count) + head + b"".join(blobs))
    w, h, px = decode(open(os.path.join(source, "backdrop/title"), "rb").read(), 0)
    out565 = bytearray()
    for y in range(512):
        for x in range(1024):
            r, g, b, _ = px[x, y] if x < w and y < h else (0, 0, 0, 0)
            out565 += struct.pack("<H", (r >> 3) << 11 | (g >> 2) << 5 | b >> 3)
    with open(os.path.join(out, "title.r2b"), "wb") as f:
        f.write(out565)
    print("ui.r2u: %d sprites, %d bytes; title.r2b" % (count, at))
    font(source, out)


def font(source, out):
    """font.r2f: u32 glyph count; per glyph u16 code, x, y, width, height of its box in the atlas,
    u8 top (the baseline's distance from the top of the box), s8 left margin, u8 advance, pad;
    then the 1024 x 256 atlas as ARGB4444 (white, the coverage in the alpha).

    The game's font info lists the glyphs in order, each record carrying the code of
    the glyph before it: the box in a record is that of the next code.
    """
    info = open(os.path.join(source, "fonts/FranklinGothicNo2_24_400_N/info"), "rb").read()
    count = struct.unpack_from(">I", info, 0x48)[0]
    table = b""
    n = 0
    for i in range(count):
        if 0x4C + 16 * i + 16 > len(info):
            break
        code, _, x0, y0, x1, y1, top, lead, adv, _pad = struct.unpack_from(">HHHHHHBbBB", info, 0x4C + 16 * i)
        code += 1
        if code > 255:  # after the glyphs comes a table of pairs
            break
        table += struct.pack("<HHHHHBbBB", code, x0, y0, x1 - x0, y1 - y0, top, lead, adv, 0)
        n += 1
    w, h, px = decode(open(os.path.join(source, "fonts/FranklinGothicNo2_24_400_N/map"), "rb").read(), 0)
    pixels = argb4444(w, h, {k: (255, 255, 255, v[3]) for k, v in px.items()}, 1024, 256)
    with open(os.path.join(out, "font.r2f"), "wb") as f:
        f.write(struct.pack("<I", n) + table + pixels)
    print("font.r2f: %d glyphs" % n)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(*sys.argv[1:])
