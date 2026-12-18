#!/usr/bin/env python3
"""Sound effects and the explosion animation from your own disc.

Usage:
  python tools/dreamcast/effects.py <extracted data dir> <disc dir>
  python tools/dreamcast/effects.py --test

"audio/data" holds MusyX sample banks: a directory of 32 byte entries ended by
0xFFFFFFFF, the 40 byte DSP ADPCM parameters of each, then the sample data.
"sfx/explo" is 39 CMPR frames of 128x128 with their mip levels.

Writes <disc dir>/sfx/<name>.wav and <disc dir>/explo.r2x: 16 frames of
64x64 RGB565, to be blended additively, and <disc dir>/fx.r2x: the particle
sprites (sfx/glw, sfx/smoke).
"""
import os
import struct
import sys
import wave

import hangar
import level
import mesh
import pack

# Which sample of the effects bank does what. Picked by duration and spectrum,
# not by ear nor from the game's own tables: swap an id if one sounds wrong.
SOUNDS = {"laser": 0x19F, "enemy": 0x19C, "explosion": 0x216, "blast": 0x15B,
          "torpedo": 0x160, "hit": 0x1E4, "flyby": 0x1A6, "engine": 0x180}
LONGEST = 65534  # samples an AICA channel can play
FRAMES, FRAME_BYTES = 16, 10912  # of the explosion: every other one of 39


def directory(data, at):
    """{id: (offset, rate, samples, parameters)} of the bank directory at `at`."""
    out, p, first = {}, at, None
    while p + 32 <= len(data) and data[p:p + 4] != b"\xff\xff\xff\xff":
        ident, zero, offset, pad, _, _, rate, count, _, _, params = struct.unpack_from(">HHIIBBHIIII", data, p)
        if zero or pad or not 4000 <= rate <= 48000:
            return None
        first = at + params if first is None else first
        out[ident] = offset, rate, count, at + params
        p += 32
    return (out, p) if out and first == p + 4 else None


def bank(data, wanted):
    """The first directory holding every id of `wanted`, and where its samples are."""
    for at in range(0, len(data) - 36, 32):
        if data[at + 8:at + 12] != bytes(4) or data[at + 4:at + 8] != bytes(4):
            continue
        found = directory(data, at)
        if found and set(wanted) <= set(found[0]):
            end = max(e[3] for e in found[0].values()) + 40
            return found[0], (end + 31) & ~31
    raise ValueError("no bank holds those samples")


def adpcm(data, at, count, coefs):
    """PCM samples of `count` DSP ADPCM samples: 8 byte frames of 14."""
    out, h1, h2 = [], 0, 0
    while len(out) < count:
        scale = 1 << (data[at] & 15)
        c1, c2 = coefs[2 * (data[at] >> 4):2 * (data[at] >> 4) + 2]
        for k in range(min(14, count - len(out))):
            v = data[at + 1 + k // 2]
            v = v & 15 if k & 1 else v >> 4
            s = ((v - 16 if v > 7 else v) * scale * 2048 + 1024 + c1 * h1 + c2 * h2) >> 11
            h2, h1 = h1, min(max(s, -32768), 32767)
            out.append(h1)
        at += 8
    return out


def i4(data, at, side):
    """GameCube I4: 8x8 tiles of 4 bit grey."""
    out = bytearray(side * side)
    for ty in range(0, side, 8):
        for tx in range(0, side, 8):
            for y in range(8):
                for x in range(0, 8, 2):
                    out[(ty + y) * side + tx + x] = (data[at] >> 4) * 17
                    out[(ty + y) * side + tx + x + 1] = (data[at] & 15) * 17
                    at += 1
    return bytes(out)


def sprites(source):
    """fx.r2x: the white glow (RGB565, added) and four frames of smoke (ARGB4444, its grey as cover), 64x64."""
    with open(os.path.join(source, "sfx", "glw", "glwWhite"), "rb") as f:
        out = pack.rgb565(mesh.cmpr(f.read(), 32, 64, 64))
    with open(os.path.join(source, "sfx", "smoke"), "rb") as f:
        smoke = f.read()
    for k in (0, 5, 10, 15):  # of 20 frames of I4 with their mips, 2720 bytes each
        out += b"".join(struct.pack("<H", (g >> 4) << 12 | 0x0FFF) for g in i4(smoke, 32 + k * 2720, 64))
    return out


def debris(source, out):
    """fx/debris0..6.r2m: the wreckage of sfx/miscDebris, in the viewer's format."""
    def read(name):
        with open(os.path.join(source, "sfx", name), "rb") as f:
            return f.read()

    def joined(names):
        data, sections = b"", {}
        for name, key in names:
            part = read(name)
            sections[key] = len(data), len(part)
            data += part + bytes(-len(part) % 32)
        return data, sections

    where = level.pool(*joined([("miscDebris_tpi", "tpool0tpi"), ("miscDebris_tpd", "tpool0tpd")]))
    os.makedirs(os.path.join(out, "fx"), exist_ok=True)
    for i in range(7):
        name = "mdeb%02d" % i
        data, sections = joined([("miscDebris/%s_%s" % (name, k), "%s_%s" % (name, k)) for k in ("ge", "si")])
        textures = {}
        found = level.model(data, sections, name, textures, where)
        side, level.MAX_SIDE = level.MAX_SIDE, 64
        with open(os.path.join(out, "fx", "debris%d.r2m" % i), "wb") as f:
            f.write(hangar.r2m(found, textures, True))
        level.MAX_SIDE = side


def test():
    assert i4(bytes([0xF0]) + bytes(31), 0, 8)[:3] == bytes([255, 0, 0])
    frame = bytes([0x02, 0x1F]) + bytes(6)  # scale 4, nibbles 1 and -1
    assert adpcm(frame, 0, 3, [0] * 16) == [4, -4, 0]
    assert adpcm(frame, 0, 3, [2048] + [0] * 15) == [4, 0, 0]
    head = struct.pack(">HHIIBBHIIII", 7, 0, 0, 0, 60, 0, 16000, 3, 0, 0, 36) + b"\xff" * 4
    assert bank(head + bytes(64), [7]) == ({7: (0, 16000, 3, 36)}, 96)
    print("ok")


def main(source, out):
    with open(os.path.join(source, "audio", "data"), "rb") as f:
        data = f.read()
    entries, base = bank(data, SOUNDS.values())
    os.makedirs(os.path.join(out, "sfx"), exist_ok=True)
    for name, ident in SOUNDS.items():
        offset, rate, count, params = entries[ident]
        if count >> 24:
            raise ValueError(f"sample {ident:x} is not ADPCM")
        pcm = adpcm(data, base + offset, min(count, LONGEST), struct.unpack_from(">16h", data, params + 8))
        with wave.open(os.path.join(out, "sfx", name + ".wav"), "wb") as w:
            w.setparams((1, 2, rate, 0, "NONE", ""))
            w.writeframes(struct.pack(f"<{len(pcm)}h", *pcm))
    with open(os.path.join(source, "sfx", "explo"), "rb") as f:
        explo = f.read()
    with open(os.path.join(out, "explo.r2x"), "wb") as f:
        for k in range(FRAMES):  # the second mip level: 64x64, after 128x128
            f.write(pack.rgb565(mesh.cmpr(explo, 32 + 2 * k * FRAME_BYTES + 8192, 64, 64)))
    with open(os.path.join(out, "fx.r2x"), "wb") as f:
        f.write(sprites(source))
    debris(source, out)
    print(f"{out}: {len(SOUNDS)} sounds, {FRAMES} explosion frames")


if __name__ == "__main__":
    if sys.argv[1:] == ["--test"]:
        test()
    elif len(sys.argv) == 3:
        main(*sys.argv[1:])
    else:
        sys.exit(__doc__)
