#!/usr/bin/env python3
"""The game's craft selection hangar at Yavin (level 20 of the disc), for the console.

  python tools/dreamcast/hangar.py <extracted data dir> <disc dir>

Writes <disc>/hangar/: room.r2m, <craft>.r2m, <craft>_mid.r2m and <craft>_far.r2m (the parked craft), ywing_fly.r2m (to fly it),
hangar.bin and hangar.txt (the game's Spanish words of the screen).

The level holds where each craft is parked, and one take-off scene per craft the player may choose, 180 frames
long, with the craft's place and the camera's. Its first frame is the view the selector has of that craft.

hangar.bin: u32 parked, per craft: u32 model (0 X-wing, 1 Y-wing), f32 x, y, z, yaw;
  u32 choosable, per craft: u32 parked index, then 181 frames of 9 floats:
  craft x, y, z, heading, camera x, y, z, pitch, yaw
"""
import math
import os
import re
import struct
import sys

import frontend
import level
import world

FRAMES = 181
ROOM_VERTICES = 18000  # the room holds 77 thousand
# The craft in front, the others. In front: the whole Y-wing; the X-wing holds 80 thousand, more than a frame takes.
CRAFT_VERTICES, MID_VERTICES, FAR_VERTICES = 44000, 10000, 1800
MODELS = {"xwing_hangar": 0, "ywing_hangar_calamari": 1}
NAMES = ("xwing", "ywing")


def r2m(found, textures, centred=False):
    """The viewer's format (pack.py) from level.model()'s batches."""
    points = [p for _, _, strips in found for s in strips for p, _, _ in s]
    middle = [(min(c) + max(c)) / 2 for c in zip(*points)] if centred else [0, 0, 0]
    radius = max(math.dist(p, middle) for p in points)
    keys = list(dict.fromkeys(k for k, _, _ in found if k))
    body = [level.texture(*textures[k]) for k in keys]
    for key, color, strips in found:
        body.append(struct.pack("<iI", keys.index(key) if key else -1, sum(map(len, strips)) | sum(color[3:]) << 30))
        body += [struct.pack("<5f2I", *(p[i] - middle[i] for i in range(3)), *uv, world.pack_shade(n, color),
                             i == len(s) - 1) for s in strips for i, (p, n, uv) in enumerate(s)]
    return struct.pack("<4sIfI", b"R2M2", len(keys), radius, len(found)) + b"".join(body)


def blocks(found, size=40):
    """The batches cut by where their strips are, in squares of `size` metres: the console skips whole blocks."""
    out = {}
    for n, (key, color, strips) in enumerate(found):
        for s in strips:
            x, z = (sum(c[0][a] for c in s) / len(s) for a in (0, 2))
            out.setdefault((n, int(x // size), int(z // size)), (key, color, []))[2].append(s)
    return list(out.values())


def coarse(found, budget, cell):
    """Simplified from cubes of `cell` metres up until it has `budget` vertices."""
    if world.vertices(found) <= budget:
        return found
    while True:
        out = level.simplify(found, cell)
        if world.vertices(out) <= budget:
            return out
        cell *= 1.25


def main(source, out):
    out = os.path.join(out, "hangar")
    os.makedirs(out, exist_ok=True)
    root = os.path.join(source, "..")
    read = lambda p: open(os.path.join(root, p), "rb").read()
    shared, scene = read("lvlPack05/l20/00"), read("lvlPack05/l20/01")
    sections, here = level.table(shared), level.table(scene)
    where = level.pool(shared, sections)
    textures = {}

    def write(name, found, side=128, centred=False):
        level.MAX_SIDE = side
        data = r2m(found, textures, centred)
        with open(os.path.join(out, name + ".r2m"), "wb") as f:
            f.write(data)
        print("%s: %d KB, %d vertices" % (name, len(data) // 1024, world.vertices(found)))

    fetch = lambda name: level.model(shared, sections, name, textures, where)
    room = blocks(coarse(fetch("gfxhangaryavin"), ROOM_VERTICES, 0.3))
    assert len(room) <= 256, len(room)  # MAX_PARTS of the console
    print("room: %d blocks" % len(room))
    write("room", room)
    for model, i in MODELS.items():
        found = fetch(model)
        write(NAMES[i], coarse(found, CRAFT_VERTICES, 0.01), 512)
        write(NAMES[i] + "_mid", coarse(found, MID_VERTICES, 0.03), 128)
        write(NAMES[i] + "_far", coarse(found, FAR_VERTICES, 0.1), 64)

    # the Y-wing to fly (every level brings an X-wing of its own)
    pack = read("lvlPack01/l04/00")
    textures.clear()
    found = level.model(pack, level.table(pack), "ywing_wm", textures, level.pool(pack, level.table(pack)))
    write("ywing_fly", coarse(found, 8000, 0.05), 256, True)

    parked = []
    for cls, _, data in world.records(scene, here):
        model = next((MODELS[t.decode()] for t in re.findall(rb"[A-Za-z_]{6,}", data) if t.decode() in MODELS), None)
        if cls == 0x96 and model is not None:
            x, y, z, _, yaw = struct.unpack_from(">5f", data, 16)
            parked.append((model, x, y, z, math.radians(yaw)))

    picks = []
    for n in range(5):
        a, size = sections["cut2000%d_an" % n]
        blob = shared[a:a + size]
        tracks = frontend.tracks(blob[struct.unpack_from(">I", blob)[0]:])
        frames = [[frontend.sample(length, segs, min(f, length)) for length, segs in tracks] for f in range(FRAMES)]
        # tracks: the craft's place, its turns (the heading is the middle one of three, or the first of two), the camera
        yaw = 4 if len(tracks) == 11 else 3
        frames = [f[:3] + [f[yaw]] + f[-5:] for f in frames]
        first = frames[0]
        near = min(range(len(parked)), key=lambda i: math.dist(first[:3], parked[i][1:4]))
        assert math.dist(first[:3], parked[near][1:4]) < 1, "take-off %d matches no parked craft" % n
        picks.append((near, frames))
    picks.sort(key=lambda p: math.atan2(parked[p[0]][1], parked[p[0]][3]))  # in turn around the hall

    with open(os.path.join(out, "hangar.bin"), "wb") as f:
        f.write(struct.pack("<I", len(parked)) + b"".join(struct.pack("<I4f", *p) for p in parked))
        f.write(struct.pack("<I", len(picks)))
        for near, frames in picks:
            f.write(struct.pack("<I", near) + b"".join(struct.pack("<9f", *v) for v in frames))

    words = read("data/text/Spanish")
    lines = []
    for key in ("selectCraft", "craftNames/XWING", "craftNames/YWING"):
        m = re.search(rb"Hangar/" + key.encode() + rb"\0", words)
        if not m:
            continue
        p = m.end()
        while words[p] == 0:
            p += 1
        p += 20
        end = p
        while words[end:end + 2] != b"\0\0":
            end += 2
        lines.append(key + "|" + words[p:end].decode("utf-16-be", "replace").replace("\n", " "))
    with open(os.path.join(out, "hangar.txt"), "wb") as f:
        f.write("\n".join(lines).encode("latin-1", "replace") + b"\n")
    print("hangar: %d parked, %d to choose, %d words" % (len(parked), len(picks), len(lines)))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(*sys.argv[1:])
