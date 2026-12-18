#!/usr/bin/env python3
"""Pack one phase of a tiled level of your own disc for the Dreamcast build.

A level file holds "tmap" (the tile grid), "_tileNN" sections (tile NN, detail
levels NNNN_0 and NNNN_1) and "dat" (placed objects). Models shared by the
phases (turret, player craft) live in the level's file 00.

Usage:
  python tools/dreamcast/level.py <level dir> <phase file> <out.r2l>
  python tools/dreamcast/level.py --test

Format R2L2, little-endian, everything 4 byte aligned:
  magic, u32 textures, u32 models, u32 width, u32 depth, f32 origin x, origin z,
  f32 cell, u32 objects
  per texture: u16 width, height, RGB565
  per model: u32 batches; per batch: i32 texture, u32 vertices, then vertices as
    in pack.py (not recentred)
  width*depth bytes: tile | quarter turns << 6, padded to 4
  per object: u32 kind | ships of a flight << 8 | (its path + 1) << 16,
    f32 x, y, z, yaw (radians)
    kind 7 is a flight of ships no rule counts, 8 a speed change on a path,
    9 where a path's ships leave; their "yaw" is the craft (CRAFT), the new
    speed and whether they blow up
  u32 rules; per rule: u32 owner, u32 bytes, the rule as in the level file
  u32 paths; per path: u32 points, f32 x, y, z of each (B-spline control points)
Models 0-31 are tiles near, 32-63 tiles far, then the ones listed in EXTRAS.
"""
import math
import os
import struct
import sys

import mesh
import pack

TILES = 32  # tile numbers go up to 29 (world.py)
# file of the level directory or None for the phase file, section name, and the
# cube size in metres the model is simplified to (0: as it is)
EXTRAS = [("00", "dsTurret", 0), (None, "dsDefTower", 0), ("00", "XWing_wm", .35), ("02", "tieAI", .35),
          (None, "gfxds1barrier02", 0), (None, "gfxDS1ExhaustPortHole", 0),
          ("02", "tieAI", .8), ("02", "tieAI", 1.8),  # the TIE farther away
          ("00", "XWing_wm", .8), ("00", "XWing_wm", 1.8), ("02", "YWing_wm", .6), ("02", "YWing_wm", 1.8),
          (None, "MillenniumFalcon_wm", 1.0), (None, "tieVader", .35)]
MAX_SIDE = 128  # textures are halved until they fit: 8 MB of video memory
# turret, tower, trench barrier, exhaust port, restart point, player start
KINDS = {0x30: 1, 0x32: 2, 0x31: 3, 0x33: 4, 0x08: 6, 0x07: 0}
FLOCK, UNIT = 0x87, 0x23  # fighter flights and the fighters that fly in them
GLOBAL, UNIT_OF = 0xFFFFFFFF, 0x10000  # owners of rules that are not an object's
# class of a flight's craft type -> craft: X-wing, Y-wing, Falcon, Vader, TIE
CRAFT = {0x6E: 0, 0x6F: 1, 0x71: 2, 0x27: 3, UNIT: 4}
ORDER, PACE = 0x1A, 0x1B  # points on a path: something happens, the speed changes
REMOVE = 0x31  # the action that takes a craft off the level


def table(data):
    """{section name: (offset, size)}; unlike mesh.sections, keyed by full name."""
    length = struct.unpack_from(">I", data, len(data) - 4)[0]
    out = {}
    for at in range(len(data) - length, len(data), 48):
        name = data[at:at + 32].split(b"\0")[0].decode("latin1")
        if name:
            out.setdefault(name, struct.unpack_from(">II", data, at + 32))
    return out


def pool(data, sections):
    """{20 byte id: (file, offset)} of every texture the file carries."""
    index = [v[0] for k, v in sections.items() if k.startswith("tpool") and k.endswith("tpi")]
    pixels = [v[0] for k, v in sections.items() if k.startswith("tpool") and k.endswith("tpd")]
    out = {}
    for head, base in zip(index, pixels):
        for i in range(struct.unpack_from(">I", data, head + 4)[0]):
            at = head + 8 + 24 * i
            offset = base + struct.unpack_from(">I", data, at + 20)[0]
            if offset < len(data):  # some entries point outside the file
                out[data[at:at + 20]] = data, offset
    return out


def model(data, sections, name, textures, where):
    """[(texture key or None, color, strips)] or [] if the file has no such model.

    textures collects {20 byte id: (width, height, offset of the CMPR data)}.
    """
    if name + "_ge" not in sections:
        return []
    base = sections[name + "_ge"][0]
    head = sections[name + "_si"][0]
    parts = [(bone, material, mesh.mesh(data, base, record, formats)[2])
             for record, formats, material, bone in mesh.walk(data, base, True)]
    foil = foils(parts) if name.lower().startswith("xwing") else {}
    batches = {}
    for bone, material, strips in parts:
        batches.setdefault((material, foil.get(bone, 0)), []).extend(s for s in strips if len(s) >= 3)
    out = []
    for (material, wing), strips in sorted(batches.items()):
        at = head + 8 + 0x110 * material
        width, height = struct.unpack_from(">HH", data, at + 0x34)
        key = None
        if width:
            key = data[at + 0x48:at + 0x5C]
            if key not in where:
                key = None  # ponytail: texture held by neither file, drawn flat
            else:
                textures.setdefault(key, (width, height) + where[key] + (data[at + 0x39],))
        out.append((key, tuple(data[at + 0x18:at + 0x1B]) + (wing,), strips))  # the colour, then the S-foil it is on
    return out


def foils(parts):
    """{bone: 1 or 2} for the bones that hold an S-foil: those reaching past 3 m to the sides. 1 is the pair on the
    diagonal where x and y have the same sign, 2 the other one; game.cpp turns them opposite ways to close them."""
    lean = {}
    for bone, _, strips in parts:
        for strip in strips:
            for p, _, _ in strip:
                if abs(p[0]) > 3:
                    lean[bone] = lean.get(bone, 0) + p[0] * p[1]
    return {bone: 1 if v > 0 else 2 for bone, v in lean.items()}


def stripped(triangles):
    """Triangle strips covering the triangles, greedily (nothing is culled, so the winding does not matter).
    A corner is (position, normal, uv); the same position and uv are the same corner."""
    ids = [[(c[0], tuple(c[2])) for c in t] for t in triangles]
    edges = {}
    for i, t in enumerate(ids):
        for a, b in ((0, 1), (1, 2), (2, 0)):
            edges.setdefault(frozenset((t[a], t[b])), []).append(i)
    used, out = bytearray(len(ids)), []

    def next_to(a, b):
        for i in edges.get(frozenset((a, b)), ()):
            if not used[i]:
                return i

    for first, t in enumerate(ids):
        if used[first]:
            continue
        used[first] = 1
        # start on the turn of the corners whose last edge leads somewhere
        turn = next((k for k in range(3) if next_to(t[(k + 1) % 3], t[(k + 2) % 3]) is not None), 0)
        keys = [t[(turn + k) % 3] for k in range(3)]
        strip = [triangles[first][(turn + k) % 3] for k in range(3)]
        while True:
            i = next_to(keys[-2], keys[-1])
            if i is None:
                break
            used[i] = 1
            k = next((k for k in range(3) if ids[i][k] not in keys[-2:]), 0)
            keys.append(ids[i][k])
            strip.append(triangles[i][k])
        out.append(strip)
    return out


def simplify(batches, size):
    """A lower detail level: vertices sharing a cube of `size` become one, and
    the triangles that collapse go away. Corners of a cube whose uv are close share one, and
    the triangles are stitched into strips.
    """
    floor = math.floor  # unrolled: this is where packing every level spends its time
    # a wing's vertices stay apart from the body's: they move
    cube = lambda p, wing: (floor(p[0] / size), floor(p[1] / size), floor(p[2] / size), wing)
    points = {}
    for _, color, strips in batches:
        for strip in strips:
            for p, _, _ in strip:
                points.setdefault(cube(p, color[3:] if isinstance(color, tuple) else ()), set()).add(tuple(p))
    centre = {k: tuple(sum(c) / len(v) for c in zip(*v)) for k, v in points.items()}
    out, seen, uvs = [], set(), {}
    for key, color, strips in batches:
        kept = []
        for strip in strips:
            for i in range(len(strip) - 2):
                corners = strip[i:i + 3]
                cubes = [cube(p, color[3:] if isinstance(color, tuple) else ()) for p, _, _ in corners]
                face = frozenset(cubes)
                if len(face) < 3 or face in seen:
                    continue
                seen.add(face)
                kept.append([uvs.setdefault((key, c, round(uv[0] * 24), round(uv[1] * 24)), (centre[c], n, uv))
                             for c, (_, n, uv) in zip(cubes, corners)])
        if kept:
            out.append((key, color, stripped(kept)))
    return out


def halve(image, width, height):
    """Half size, averaging 2x2 texels."""
    out = bytearray()
    row = width * 3
    for y in range(0, height, 2):
        for x in range(0, width, 2):
            a = y * row + x * 3
            b = a + (row if y + 1 < height else 0)
            out += bytes((image[a + c] + image[a + 3 + c] + image[b + c] + image[b + 3 + c]) >> 2
                         for c in range(3))
    return bytes(out)


def texture(width, height, data, offset, fmt=14):
    image = (mesh.rgba8 if fmt == 6 else mesh.cmpr)(data, offset, width, height)
    clear = mesh.alpha(data, offset, width, height) if fmt == 14 else b""
    if clear.count(0) * 100 <= len(clear):  # hardly any: opaque
        clear = None
    while max(width, height) > MAX_SIDE and min(width, height) > 8:
        image = halve(image, width, height)
        if clear:  # the mask is halved as a grey picture, then cut in the middle
            grey = halve(bytes(v for a in clear for v in (a, a, a)), width, height)
            clear = bytes(255 if a >= 128 else 0 for a in grey[::3])
        width, height = width // 2, height // 2
    return pack.texel_data(width, height, image, clear)


def rules(data, at, end):
    """[bytes] of the mission rules inside one object record: u8 1, conditions,
    actions, 0, u16 words, 0, then instructions of u8 opcode, u8 words, u16."""
    out = []
    while at + 8 <= end:
        one, conditions, actions, zero, words, pad = struct.unpack_from(">4B2H", data, at)
        if one == 1 and not zero and not pad and words and conditions + actions:
            p, left = at + 8, conditions + actions
            while left and p + 4 <= end and 1 <= data[p + 1] <= 4:
                p, left = p + 4 * data[p + 1], left - 1
            if not left and p == at + 8 + 4 * words <= end:
                out.append(data[at:p])
                at = p
                continue
        at += 4
    return out


def splines(data, sections):
    """[(id, [(x, y, z)])], the flight paths in map coordinates.

    "dat" describes each one (word 6 counts them, word 7 is their table): id,
    origin and number of control points. "spl" holds them in the same order as
    108 byte segments of 4 points and arc length coefficients, each segment one
    point further along.
    """
    if "spl" not in sections:
        return []
    start, at = sections["dat"][0], sections["spl"][0]
    word = lambda o: struct.unpack_from(">I", data, start + o)[0]
    point = lambda o: struct.unpack_from(">3f", data, o)
    out, table = [], word(28)
    for i in range(word(24)):
        head = table + word(table + 4 * i)
        origin, count = point(start + head + 16), word(head + 28)
        found = [point(at + 12 * k) for k in range(3)]
        found += [point(at + 108 * k + 36) for k in range(count - 3)]
        at += 108 * (count - 3)
        out.append((word(head + 4) >> 16, [tuple(map(sum, zip(origin, p))) for p in found]))
    return out


def actions(rule):
    """The action opcodes of one rule."""
    out, p = [], 8
    for i in range(rule[1] + rule[2]):
        if i >= rule[1]:
            out.append(rule[p])
        p += 4 * rule[p + 1]
    return out


def names(data, sections):
    """{id: name} from the level's debug names."""
    if "dbg" not in sections:
        return {}
    at, size = sections["dbg"]
    block = data[at:at + size]
    word = lambda o: struct.unpack_from(">I", block, o)[0]
    table = word(4)
    base = block.find(b"<Nothing>") - word(table)
    return {i: block[base + word(table + 4 * i):].split(b"\0")[0].decode("latin1") for i in range(word(0))}


def objects(data, sections):
    """([(kind, x, y, z, yaw)], [(owner, rule)]) that the game uses.

    The player's rules are the mission itself; those of a turret, tower or
    flight run when it is destroyed. A flight is an object of kind 5 that names
    the fighter type it flies (id at +0xE0) and how many ships it has (+0xE4);
    that type's rules run for each ship lost.
    """
    start = sections["dat"][0]
    word = lambda o: struct.unpack_from(">I", data, start + o)[0]
    out, script, units, flights = [], [], {}, []
    paths = {ident: i + 1 for i, (ident, _) in enumerate(splines(data, sections))}
    called = names(data, sections)
    records = [word(4) + word(word(4) + 4 * i) for i in range(word(0))]
    classes = {word(at + 4) >> 16: word(at) >> 16 for at in records}
    for at in records:
        kind, cls = KINDS.get(word(at) >> 16), word(at) >> 16
        own = rules(data, start + at + 0x40, start + at + word(at + 8))
        ships = path = 0
        if cls == UNIT:
            units[word(at + 4) >> 16] = own
        if cls == FLOCK and own:
            kind, ships = 5, word(at + 0xE4)
            path = paths.get(word(at + 0x84) & 0xFFFF, 0)
            flights.append((len(out), word(at + 0xE0)))
        x, y, z, _, yaw = struct.unpack_from(">5f", data, start + at + 16)
        yaw = math.radians(yaw)
        if cls == FLOCK and not own:  # ships that only fly: placed if on a path
            path = paths.get(word(at + 0x84) & 0xFFFF, 0)
            craft = CRAFT.get(classes.get(word(at + 0xE0)))
            if path and craft is not None:
                kind, ships, yaw = 7, word(at + 0xE4), float(craft)
        elif cls in (ORDER, PACE):
            path = paths.get(word(at + 0x50) & 0xFFFF, 0)
            value = struct.unpack_from(">f", data, start + at + 0x60)[0]
            if path and cls == PACE and 10 <= value <= 1000:
                kind, yaw = 8, value
            elif path and cls == ORDER:
                dies = called.get(word(at + 4) >> 16, "").endswith("Dies")
                if dies or any(REMOVE in actions(r) for r in own):
                    kind, yaw = 9, float(dies)
        if kind == 0:
            script += [(GLOBAL, r) for r in own]
        elif kind is not None:
            script += [(len(out), r) for r in own]
        if kind is not None:
            out.append((kind | ships << 8 | path << 16, x, y, z, yaw))
    for flight, unit in flights:
        script += [(UNIT_OF + flight, r) for r in units.get(unit, [])]
    return out, script


def grid(data, sections):
    """(width, depth, origin x, origin z, cell, tiles)."""
    start = sections["tmap"][0]
    x, _, z = struct.unpack_from(">3f", data, start + 8)
    cell = struct.unpack_from(">f", data, start + 0x2C)[0]
    width, depth = struct.unpack_from(">2I", data, start + 0x38)
    at = start + struct.unpack_from(">I", data, start + 0x40)[0]
    if not (0 < width <= 1024 and 0 < depth <= 1024 and cell > 0):
        raise ValueError("not a tile map")
    return width, depth, x, z, cell, data[at:at + width * depth]


def build(shared, phase, spare):
    files = {"00": shared, "02": spare, None: phase}
    sections = {k: table(v) for k, v in files.items()}
    textures, models = {}, []
    where = {}
    for k in ("02", "00", None):
        where.update(pool(files[k], sections[k]))
    for lod in (0, 1):
        for n in range(TILES):
            found = []
            for key in (None, "00"):  # a phase may borrow a tile from file 00
                found = model(files[key], sections[key], "%04d_%d" % (n, lod), textures, where)
                if found:
                    break
            models.append(found)
    for key, name, detail in EXTRAS:
        found = model(files[key], sections[key], name, textures, where)
        models.append(simplify(found, detail) if detail else found)

    order = {k: i for i, k in enumerate(textures)}
    body = [texture(*textures[k]) for k in order]
    for batches in models:
        body.append(struct.pack("<I", len(batches)))
        for key, color, strips in batches:
            wing = sum(color[3:] if isinstance(color, tuple) else ()) << 30  # the top bits of the count
            body.append(struct.pack("<iI", -1 if key is None else order[key], sum(map(len, strips)) | wing))
            body += [struct.pack("<5f2I", *p, *uv, pack.shade(n, color[:3]), i == len(s) - 1)
                     for s in strips for i, (p, n, uv) in enumerate(s)]
    width, depth, x, z, cell, tiles = grid(phase, sections[None])
    body.append(tiles + bytes(-len(tiles) % 4))
    placed, script = objects(phase, sections[None])
    body += [struct.pack("<I4f", *o) for o in placed]
    body.append(struct.pack("<I", len(script)))
    body += [struct.pack("<2I", owner, len(rule)) + rule for owner, rule in script]
    paths = splines(phase, sections[None])
    body.append(struct.pack("<I", len(paths)))
    for _, points in paths:
        body.append(struct.pack("<I", len(points)) + b"".join(struct.pack("<3f", *p) for p in points))
    head = struct.pack("<4s4I3fI", b"R2L2", len(order), len(models), width, depth, x, z, cell, len(placed))
    return head + b"".join(body), len(order), sum(map(len, textures and body[:len(order)])), placed


def test():
    assert halve(bytes([0, 0, 0, 4, 4, 4, 8, 8, 8, 12, 12, 12]), 2, 2) == bytes([6, 6, 6])
    # two triangles 0.1 apart merge into one; a sliver disappears
    corner = lambda x, y: ((x, y, 0), (0, 0, 1), (0, 0))
    soup = [("t", 0, [[corner(0, 0), corner(4, 0), corner(0, 4)], [corner(.1, 0), corner(4, .1), corner(0, 4)],
                      [corner(0, 0), corner(.1, .1), corner(4, 0)]])]
    assert [len(strips) for _, _, strips in simplify(soup, 1)] == [1]
    dat = bytearray(0x100)
    struct.pack_into(">2I", dat, 0, 2, 0x20)  # two objects, table at 0x20
    struct.pack_into(">2I", dat, 0x20, 0x20, 0x60)
    struct.pack_into(">I12x5f", dat, 0x40, 0x30 << 16, 1, 0, 2, 0, 180)
    struct.pack_into(">I", dat, 0x80, 0x99 << 16)  # a kind the game ignores
    tmap = bytearray(0x60)
    struct.pack_into(">3f", tmap, 8, -5, 0, -7)
    struct.pack_into(">f", tmap, 0x2C, 100)
    struct.pack_into(">3I", tmap, 0x38, 2, 1, 0x50)
    tmap[0x50:0x52] = b"\x43\x05"
    data = bytes(dat + tmap)
    where = {"dat": (0, 0x100), "tmap": (0x100, 0x60)}
    assert objects(data, where) == ([(1, 1, 0, 2, math.pi)], [])
    rule = bytes([1, 0, 1, 0, 0, 1, 0, 0, 0x4B, 1, 0, 0])
    assert rules(bytes(4) + rule + bytes(4), 0, 20) == [rule]
    assert actions(rule) == [0x4B]
    assert grid(data, where) == (2, 1, -5, -7, 100, b"\x43\x05")
    # a flight of 3 ships of unit 7; each ship lost runs the unit's rule
    flight = bytearray(0x300)
    struct.pack_into(">2I", flight, 0, 2, 0x10)
    struct.pack_into(">2I", flight, 0x10, 0x20, 0x140)
    struct.pack_into(">3I", flight, 0x30, UNIT << 16, 7 << 16, 0x50)
    flight[0x70:0x7C] = rule
    struct.pack_into(">3I", flight, 0x150, FLOCK << 16, 0, 0xF8)
    struct.pack_into(">2I", flight, 0x150 + 0xE0, 7, 3)
    flight[0x150 + 0x40:0x150 + 0x4C] = rule
    placed, script = objects(bytes(flight), {"dat": (0, len(flight))})
    assert [o[0] for o in placed] == [5 | 3 << 8]
    assert script == [(0, rule), (UNIT_OF, rule)]
    # one path of 4 points, id 9, moved by its origin
    dat = bytearray(0x80)
    struct.pack_into(">2I", dat, 24, 1, 0x20)
    struct.pack_into(">I", dat, 0x20, 8)
    struct.pack_into(">I", dat, 0x2C, 9 << 16)
    struct.pack_into(">3fI", dat, 0x38, 100, 0, 0, 4)
    seg = struct.pack(">12f", *range(12)) + bytes(60)
    where = {"dat": (0, 0x80), "spl": (0x80, 108)}
    assert splines(bytes(dat) + seg, where) == [(9, [(100 + k, k + 1, k + 2) for k in (0, 3, 6, 9)])]
    print("ok")


if __name__ == "__main__":
    if sys.argv[1:] == ["--test"]:
        test()
    elif len(sys.argv) == 4:
        files = []
        for name in ("00", sys.argv[2], "02"):
            with open(os.path.join(sys.argv[1], name), "rb") as f:
                files.append(f.read())
        out, count, size, placed = build(*files)
        with open(sys.argv[3], "wb") as f:
            f.write(out)
        kinds = [o[0] for o in placed]
        print(f"{sys.argv[3]}: {len(out) // 1024} KB, {count} textures ({size // 1024} KB), "
              f"{kinds.count(1)} turrets, {kinds.count(2)} towers")
    else:
        sys.exit(__doc__)
