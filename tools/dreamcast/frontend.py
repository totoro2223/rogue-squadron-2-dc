"""The 3D pieces of the game's front end (the Rebel symbol, the helmet, the medals)
as viewer models, next to the craft: <out>/<name>.r2m.

python frontend.py <extracted data dir> <ships dir>

The front end file is one container of many models that share one texture pool; each
model is cut out here into a container of its own, which mesh.py reads like a craft.
"""
import os
import re
import struct
import sys

import glob

import mesh
import pack
import world

BRIEFING = {"rbrTable": "rbr_table", "rbrCenter": "rbr_center"}
HANGAR_VERTICES = 4500  # of a craft of the hangar, at most (the files hold 20 to 60 thousand triangles)  # the briefing room, in its own file
MODELS = ["rebelSymbol", "helmet", "bronzeMedal", "silverMedal", "goldMedal", "finalMedal"]
PARTS = ("su", "ge", "si", "cl", "tpi", "tpd", "an")


def entries(d):
    n = struct.unpack_from(">I", d, len(d) - 4)[0]
    out = []
    for at in range(len(d) - n, len(d), 48):
        name = d[at:at + 32].split(b"\0")[0].decode("latin1")
        if name:
            out.append((name,) + struct.unpack_from(">II", d, at + 32))
    return out


def model(d, table, name):
    base = next(e for e in table if e[0] == name)
    blob = d[base[1]:base[1] + base[2]]
    parts = [(e[0], e[1] - base[1], e[2]) for e in table
             if e[0].startswith(name + "_") and e[0][len(name) + 1:] in PARTS]
    for kind in ("tpi", "tpd"):  # the textures of every model are in one pool
        pool = next(e for e in table if e[0] == "frontEnd_" + kind)
        parts.append((name + "_" + kind, len(blob), pool[2]))
        blob += d[pool[1]:pool[1] + pool[2]]
    directory = b"".join(n.encode().ljust(32, b"\0") + struct.pack(">II", o, s) + b"\0" * 8 for n, o, s in parts)
    return blob + directory[:-4] + struct.pack(">I", len(directory))


def room(d, table, name):
    """A model of the briefing file: no entry of its own, its parts side by side, one texture pool."""
    parts = [e for e in table if e[0].startswith(name + "_") and e[0][len(name) + 1:] in PARTS]
    start = min(e[1] for e in parts)
    blob = d[start:max(e[1] + e[2] for e in parts)]
    parts = [(e[0], e[1] - start, e[2]) for e in parts]
    for kind in ("tpi", "tpd"):
        pool = next(e for e in table if e[0] == "briefing_room_" + kind)
        parts.append((name + "_" + kind, len(blob), pool[2]))
        blob += d[pool[1]:pool[1] + pool[2]]
    directory = b"".join(n.encode().ljust(32, b"\0") + struct.pack(">II", o, s) + b"\0" * 8 for n, o, s in parts)
    return blob + directory[:-4] + struct.pack(">I", len(directory))


def small(texture, side=128):
    """The texture with every second row and column dropped until it is at most `side` wide."""
    if not texture:
        return texture
    w, h, rgb = texture
    while max(w, h) > side and min(w, h) > 8:
        rgb = b"".join(rgb[(y * w + x) * 3:(y * w + x) * 3 + 3] for y in range(0, h, 2) for x in range(0, w, 2))
        w, h = w // 2, h // 2
    return w, h, rgb


def tracks(blob):
    """[(length, [(start, (c3, c2, c1, c0), end)])] of an _an file: u32 0, f32 1, f32 length, u32 offsets
    of the tracks; a track is u32 flags (segments in the low half), f32 1, f32 length, f32 first time, then
    per segment 4 cubic coefficients (in the time since its start) and where it ends (the last: the length)."""
    n = (struct.unpack_from(">I", blob, 12)[0] - 12) // 4
    out = []
    for at in struct.unpack_from(">%dI" % n, blob, 12):
        flags, _, length, start = struct.unpack_from(">Iff" + "f", blob, at)
        if not flags & 0xFFFF:  # 8 bytes: a value that does not change
            value = struct.unpack_from(">f", blob, at + 4)[0]
            out.append((0.0, [(0.0, (0.0, 0.0, 0.0, value), 0.0)]))
            continue
        p, segs = at + 16, []
        for i in range(flags & 0xFFFF):
            c = struct.unpack_from(">4f", blob, p)
            p += 16
            end = length
            if i < (flags & 0xFFFF) - 1:
                end = struct.unpack_from(">f", blob, p)[0]
                p += 4
            segs.append((start, c, end))
            start = end
        out.append((length, segs))
    return out


def sample(length, segs, frame):
    for start, c, end in segs:
        if frame <= end or end == length:
            u = frame - start
            return ((c[0] * u + c[1]) * u + c[2]) * u + c[3]


def curves(front, table, room_file, room_table):
    """anim.txt: 'name|first frame|value at each frame' of what the screens do when they open."""
    lines = []
    e = next(e for e in table if e[0] == "options_an")
    for i, (length, segs) in enumerate(tracks(front[e[1]:e[1] + e[2]])):
        lines.append("opt.%d|0|%s" % (i, " ".join("%.2f" % sample(length, segs, t) for t in range(int(length) + 1))))
    e = next(e for e in room_table if e[0] == "_rbr_cam0_an")
    cam = tracks(room_file[e[1]:e[1] + e[2]])
    for i in (1, 2, 3):  # where the camera is (x y z) over its first 48 frames; track 0 turns the room once in 2520
        length, segs = cam[i]
        lines.append("cam.%d|1|%s" % (i, " ".join("%.3f" % sample(length, segs, t) for t in range(1, int(length) + 1))))
    return lines


def hangar(source, out):
    """The hangar models of the craft (the ones the game shows on the selection screen), reduced
    and with small textures: <out>/<craft>_ha.r2m"""
    for path in sorted(glob.glob(os.path.join(source, "plCraft", "*_ha"))):
        craft = os.path.basename(path)[:-3]
        if craft == "pilot":
            continue
        raw = open(path, "rb").read()
        mats = [(c, small(t, 128)) for c, t in mesh.materials(raw)]
        batches = {}
        for _, _, strips, material in mesh.load(raw):
            batches.setdefault(material, []).extend(s for s in strips if len(s) >= 3)
        kept = world.reduced([(m, mats[m][0], strips) for m, strips in batches.items()], HANGAR_VERTICES)
        data = pack.pack([(None, None, strips, m) for m, _, strips in kept], mats)
        with open(os.path.join(out, craft + "_ha.r2m"), "wb") as f:
            f.write(data)
        print("%s_ha: %d KB, %d vertices" % (craft, len(data) // 1024, world.vertices(kept)))


def texts(path):
    """{key: text} of the front end's strings. A record is the key (a path), a 0.8f,
    16 bytes of flags and the text in UTF-16 BE."""
    d = open(path, "rb").read()
    out = {}
    for m in re.finditer(rb"FrntEnd/[A-Za-z0-9_/]+\x00", d):
        k = m.end()
        while k < len(d) and d[k] == 0:
            k += 1  # the padding of the key; a float follows
        if k - m.end() > 200:
            continue
        p, t = k + 20, b""
        while d[p:p + 2] != b"\0\0" and p < len(d):
            t += d[p:p + 2]
            p += 2
        out[m.group()[:-1].decode()] = t.decode("utf-16-be", "replace").replace("\ufffd", "?")
    return out


def node(su, i):
    """Translation of node i of a screen's scene (104 byte nodes from 0x5c, x y z at word 22)."""
    return struct.unpack_from(">3f", su, 0x5c + 104 * i + 88)


def piece(d, table, name):
    e = next(e for e in table if e[0] == name)
    return d[e[1]:e[1] + e[2]]


def layout(d, table):
    """[(name, x, y)] in the scene's units (y up, 0 at the middle of the screen)."""
    out = []
    title = piece(d, table, "titleScreen_su")
    for i, name in ((2, "start"), (4, "options")):  # a locator and the text placed from it
        a, b = node(title, i), node(title, i + 1)
        out.append(("title." + name, a[0] + b[0], a[1] + b[1]))
    opts = piece(d, table, "options_su")
    out.append(("opt.title", *node(opts, 2)[:2]))
    for i, name in enumerate(("rogueLeaders", "passcodes", "gameSettings", "videoSettings", "soundSettings",
                              "specialFeatures", "back")):
        out.append(("opt." + name, *node(opts, 3 + 2 * i)[:2]))
    out.append(("symbol", *node(opts, 17)[:2]))
    return out


def main(source, out):
    os.makedirs(out, exist_ok=True)
    d = open(os.path.join(source, "frontend"), "rb").read()
    table = entries(d)
    for name in MODELS:
        raw = model(d, table, name)
        data = pack.pack(mesh.load(raw), mesh.materials(raw))
        with open(os.path.join(out, name + ".r2m"), "wb") as f:
            f.write(data)
        print("%s: %d KB" % (name, len(data) // 1024))
    hangar(source, out)
    room_file = open(os.path.join(source, "briefing"), "rb").read()
    room_table = entries(room_file)
    for name, part in BRIEFING.items():
        raw = room(room_file, room_table, part)
        data = pack.pack(mesh.load(raw), [(c, small(t)) for c, t in mesh.materials(raw)], False)
        with open(os.path.join(out, name + ".r2m"), "wb") as f:
            f.write(data)
        print("%s: %d KB" % (name, len(data) // 1024))
    anim = curves(d, table, room_file, room_table)
    # texts (Spanish, as Latin-1) and where the screens put things: menu.txt, lines "key|text" and "@name|x|y"
    lines = ["@%s|%.2f|%.2f" % row for row in layout(d, table)]
    with open(os.path.join(os.path.dirname(out), "anim.txt"), "w") as f:
        f.write("\n".join(anim) + "\n")
    for key, text in sorted(texts(os.path.join(source, "text", "Spanish")).items()):
        lines.append(key[len("FrntEnd/"):] + "|" + text.replace("\n", " ").replace("|", "/"))
    with open(os.path.join(os.path.dirname(out), "menu.txt"), "wb") as f:
        f.write("\n".join(lines).encode("latin-1", "replace") + b"\n")
    print("menu.txt: %d lines" % len(lines))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(*sys.argv[1:])
