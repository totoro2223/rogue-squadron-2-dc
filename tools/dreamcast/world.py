#!/usr/bin/env python3
"""Pack any level of your own disc, basic version: ground, models, ships, targets.

Unlike level.py (the first mission, with its rules) nothing of the level's script
is read: what can be shot down is decided by the class of each object.

Usage:
  python tools/dreamcast/world.py <extracted dir> <out dir> [lNN ...]    every level, or those named
  python tools/dreamcast/world.py --test

Format: level.py's R2L2 header, textures, models, tile bytes, objects (with the
model of each in the top byte of its first word), no rules, paths, and then
  u32 scenery; per piece: u32 model, f32 x, y, z, yaw
  u32 width, depth of the height field (0: none), f32 cell, f32 step,
  s8 heights and u8 light, padded to 4
Models 0-63 are tiles (near, far), 64 is the player's craft, 65 the sky dome (maybe empty), then triples: near, far,
full (maybe empty).
"""
import math
import os
import re
import struct
import sys

import level
import mesh
import terrain

TILES = 32
PLAYER = 2 * TILES
MAX_MODELS = 224
MAX_TEXTURES = 127
NEAR_VERTICES, FAR_VERTICES = 1800, 450
# Everything that is not a crowd also gets a full mesh, drawn while they are large on screen (game.cpp, draw_far)
FULL_VERTICES, CRAFT_VERTICES = 16000, 3000
FULL_TOTAL = 220000  # per level: 6 MB of main memory
# models whose skeleton scales them (the nodes of their _su); the mesh alone is a fraction of the size
SCALE = {"atstAI": 2.5, "atatAI": 2.3}
SKY = re.compile(r"sky\d\d(_nb)?$", re.I)
# level, pack, phase files
LEVELS = [(0, 0, "01"), (2, 0, "01 02"), (3, 0, "01"), (4, 1, "01 02"), (5, 1, "01"), (6, 1, "01"),
          (7, 1, "01"), (8, 2, "01 02"), (9, 2, "01 02"), (10, 2, "01 02"), (11, 2, "01"), (12, 3, "01"),
          (15, 3, "01"), (16, 4, "01 02"), (17, 4, "01")]
# Where the height field lies under the objects: cells to shift it by in x and z
# (it repeats), and metres to raise it. Found by fitting the heights of the
# things that stand on the ground; the header field that says it is not known.
RELIEF = {0: (12, 28, 12.8), 3: (5, 576, 5.5), 4: (16, 26, -19.8), 6: (740, 206, 468.0),
          7: (19, 563, -0.6), 8: (138, 138, -1019.7), 17: (238, 239, 65.2)}
# the game's kinds (game.cpp)
START, FLIGHT, GROUP, TARGET, SHOOTER = 0, 5, 7, 12, 13
IMPERIAL = {0x23: "tieAI", 0x25: "tieInter", 0x26: "tieBomber", 0x27: "tieVader", 0x75: "ImperialShuttle_wm"}
REBEL = {0x6C: "awing_wm", 0x6D: "bwing_wm", 0x6E: "XWing_wm", 0x6F: "ywing_wm", 0x70: "snowspeeder_wm",
         0x71: "MillenniumFalcon_wm"}
BEAST = {0x85}  # womp rats: the only thing to shoot at over Tatooine
GUNS = {0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x34, 0x38, 0x3F, 0x40, 0x41, 0x44, 0x49, 0x56, 0x57, 0x5A, 0x62,
        0x9B, 0x9C, 0x9D}
TARGETS = {0x28, 0x2A, 0x2B, 0x35, 0x36, 0x3A, 0x3B, 0x3E, 0x43, 0x4A, 0x58, 0x5B, 0x6A, 0x8D, 0x9F}


ASLEEP = 0x80  # in the ships byte of a flight: it waits for a rule to start it
WINS = 1 << 31  # in the rule count: the level's own rules say when it is won
KNOWN = {0x0B, 0x0D, 0x0F, 0x10, 0x11, 0x12, 0x13, 0x14}  # conditions script.cpp can tell


def raw(rule):
    """[(is condition, the instruction's bytes)] of a rule."""
    out, p = [], 8
    for i in range(rule[1] + rule[2]):
        out.append((i < rule[1], rule[p:p + 4 * rule[p + 1]]))
        p += 4 * rule[p + 1]
    return out


def walk(rule):
    """[(is condition, opcode, arg, value word)] of a rule."""
    return [(cond, b[0], b[2] << 8 | b[3], struct.unpack_from(">I", b, 4)[0] if b[1] > 1 else 0)
            for cond, b in raw(rule)]


def seen(rule):
    """The objects a rule's distance conditions look at."""
    return {i for cond, b in raw(rule) if cond and b[0] == 0x0B for i in (b[2] << 8 | b[3], b[8] << 8 | b[9])}


def written(rules):
    """(bits, counters, timers) that some rule of the list sets: the others are the game's own."""
    bits, counters, timers = set(), set(), set()
    for rule in rules:
        for cond, op, arg, value in walk(rule):
            if cond:
                continue
            if op == 0x54:
                bits.add(arg & 127)
            elif op == 0x50:
                counters.add(arg & 255)
            elif op == 0x51:
                counters.add(value >> 16 & 255)
            elif op == 0x4D:
                timers.add(arg & 63)
    return bits, counters, timers


def sure(rule, known):
    """Whether script.cpp can tell if all of the rule's conditions hold: it knows the
    kind, and whatever it looks at is something the level's own rules write."""
    bits, counters, timers = known[:3]
    alive, placed = known[3:] if len(known) > 3 else (None, None)  # objects with a health, with a place
    for cond, op, arg, value in walk(rule):
        if not cond:
            continue
        if op not in KNOWN:
            return False
        if placed is not None and (op in (0x0D, 0x0F) and arg not in alive or op == 0x0B and not seen(rule) <= placed):
            return False
        if op == 0x14 and (arg >> 15 and arg >> 8 & 127 not in bits) or op == 0x11 and arg >> 8 & 63 not in timers:
            return False
        if op == 0x13 and arg >> 8 not in counters:
            return False
        if op == 0x12 and (arg >> 8 not in counters or value >> 24 not in counters):
            return False
    return True


def started(rule, known):
    """Ids of the flights this rule starts, if the game can tell when it does."""
    return {arg for cond, op, arg, value in walk(rule) if not cond and op == 0x41 and value >> 16} \
        if sure(rule, known) else set()


def decides(rule, known):
    """A rule that wins the level (end of the mission, no reason of failure)."""
    return sure(rule, known) and any(op == 0x2F and not arg >> 8 for cond, op, arg, _ in walk(rule) if not cond)


def records(data, sections):
    """[(class, id, record bytes)] of the placed objects."""
    start = sections["dat"][0]
    word = lambda o: struct.unpack_from(">I", data, start + o)[0]
    out = []
    for i in range(word(0)):
        at = word(word(4) + 4 * i)
        at += word(4)
        out.append((word(at) >> 16, word(at + 4) >> 16, data[start + at:start + at + word(at + 8)]))
    return out


def named(record, known):
    """The first model name written inside a record, or None."""
    for text in re.findall(rb"[A-Za-z_][A-Za-z0-9_]{3,31}(?=\0)", record):
        name = known.get(text.decode().lower())
        if name:
            return name
    return None


def vertices(batches):
    return sum(len(s) for _, _, strips in batches for s in strips)


def scaled(batches, k):
    return [(key, color, [[([c * k for c in p], n, uv) for p, n, uv in s] for s in strips])
            for key, color, strips in batches]


def reduced(batches, budget):
    """The model, simplified until it has about `budget` vertices."""
    if vertices(batches) <= budget:
        return batches
    size = max(max(abs(v) for _, _, strips in batches for s in strips for p, _, _ in s for v in p), 1) / 60
    best = batches
    for _ in range(14):
        found = level.simplify(batches, size)
        if not found:
            break
        best = found
        if vertices(found) <= budget:
            break
        size *= 1.4
    return best


def place(recs, known, imperial_player, called=None):
    """(things, scenery, loose): things are (kind, model, ships, x, y, z, yaw, path, id, rules,
    unit rules); loose are the rules of objects that cannot be destroyed (global ones)."""
    called = called or {}
    enemies, friends = (REBEL, IMPERIAL) if imperial_player else (IMPERIAL, REBEL)
    by_id = {ident: (cls, data) for cls, ident, data in recs}
    templates = {struct.unpack_from(">I", d, 0xE0)[0] for c, _, d in recs if c == level.FLOCK and len(d) >= 0xE8}
    things, scenery, loose = [], [], []
    for cls, ident, data in recs:
        if len(data) < 0x24 or ident in templates:
            continue
        x, y, z, _, yaw = struct.unpack_from(">5f", data, 16)
        yaw = math.radians(yaw)
        own = level.rules(data, 0x40, len(data))
        if cls == 7:
            things.append((START, None, 0, x, y, z, yaw, None, ident, own, []))
        elif cls == level.FLOCK and len(data) >= 0xE8:
            kind_id, ships = struct.unpack_from(">2I", data, 0xE0)
            craft, unit = by_id.get(kind_id, (None, b""))
            ships = min(ships, 8)
            path = struct.unpack_from(">I", data, 0x84)[0] & 0xFFFF
            model = named(unit, known) or known.get((IMPERIAL.get(craft) or REBEL.get(craft) or "").lower())
            if not model or not ships:
                continue
            per_ship = level.rules(unit, 0x40, len(unit))
            if craft in enemies:
                things.append((FLIGHT, model, ships, x, y, z, yaw, path, ident, own, per_ship))
            elif craft in friends:
                things.append((GROUP, model, ships, x, y, z, 0, path, ident, own, per_ship))  # yaw: craft 0, an ally
            elif craft in BEAST:
                for k in range(ships):
                    things.append((TARGET, model, 0, x + 14 * math.cos(k * 2.4) * (k % 3 + 1), y,
                                   z + 14 * math.sin(k * 2.4) * (k % 3 + 1), k * 2.4, None, -1, [], []))
        elif cls not in IMPERIAL and cls not in REBEL:
            model = named(data, known)
            enemy = called.get(ident, "").startswith("nme")  # the level's own name for what is hostile
            if model and (cls in GUNS or cls in TARGETS or enemy):
                things.append((SHOOTER if cls in GUNS else TARGET, model, 0, x, y, z, yaw, None, ident, own, []))
            else:
                if model:
                    scenery.append((model, x, y, z, yaw))
                # a trigger, a radar, a friend: what it checks runs every frame; path marks do their own
                loose += [r for r in own if r[1] and cls not in (0x1A, 0x1B, 0x1C)]
    return things, scenery, loose


def shifted(heights, width, depth, dx, dz):
    """The height field rolled by dx, dz cells; its last row and column repeat the first."""
    n, m = width - 1, depth - 1
    rows = [heights[(r % m) * width:(r % m) * width + n] for r in range(dz, dz + depth)]
    k = dx % n
    return b"".join(row[k:] + row[:k] + row[k:k + 1] for row in rows)


def build(files, imperial_player, shift=(0, 0, 0.0)):
    """files: {None: phase, "00": shared, "02": spare or None, "xw": has the X-wing}"""
    sections = {k: level.table(v) for k, v in files.items() if v}
    phase, here = files[None], sections[None]
    where = {}
    for k in ("xw", "02", "00", None):
        if k in sections:
            where.update(level.pool(files[k], sections[k]))
    known = {}
    for k in ("02", "00", None):
        for name in sections.get(k, ()):
            if name.endswith("_ge"):
                known[name[:-3].lower()] = name[:-3]

    textures = {}

    def fetch(name, order=(None, "00", "02")):
        for k in order:
            if k in sections:
                found = level.model(files[k], sections[k], name, textures, where)
                if found:
                    return found
        return []

    def sky(far):
        """The level's sky dome, as big as `far` times 1.6, around the camera."""
        names = sorted(known.values(), key=lambda n: (n.lower().endswith("_nb"), n))
        for name in names:
            found = SKY.match(name) and fetch(name)
            if found:
                reach = lambda b: max(sum(c * c for c in p) ** 0.5 for _, _, strips in b for s in strips for p, _, _ in s)
                dome = 1.6 * far
                out = scaled(found, dome / reach(found))
                for extra in names:  # the Death Star, asteroids: put just inside the dome, the same size in the sky
                    if re.match(name[:5] + r"_(ds|as\d)$", extra, re.I):
                        part = fetch(extra)
                        if part:
                            out += scaled(part, 0.95 * dome / reach(part))
                return out
        return []

    field = None
    try:
        heights, width, depth, cell, step = terrain.load(phase)
        heights = shifted(heights, width, depth, shift[0], shift[1])
        field = width, depth, cell, step, heights, terrain.light(heights, width, depth, cell, step)
    except (ValueError, KeyError, struct.error):
        pass
    grid_w = grid_d = 0
    origin_x, origin_z, size, tiles = 0.0, 0.0, 100.0, b""
    if not field and "tmap" in here:
        grid_w, grid_d, origin_x, origin_z, size, tiles = level.grid(phase, here)

    models = [[] for _ in range(PLAYER)]
    if tiles:
        for lod in (0, 1):
            for n in range(TILES):
                models[lod * TILES + n] = fetch("%04d_%d" % (n, lod), (None, "00"))
    own = fetch(known.get("tievader" if imperial_player else "xwing_wm", ""), ("00", "02", None))
    own = own or fetch("XWing_wm", ("xw",))  # not every level carries it
    models.append(reduced(own, FULL_VERTICES))  # seen from behind, 22 m away: always large
    sharp = {key for key, _, _ in own if key}  # textures kept at twice the side
    models.append(sky(1500.0 if field or tiles else 6000.0))  # as far as game.cpp sees: SKY

    recs = records(phase, here)
    things, scenery, loose = place(recs, known, imperial_player, level.names(phase, here))
    spot = {ident: struct.unpack_from(">3f", data, 16) for _, ident, data in recs if len(data) >= 0x24}
    alive = {t[8] for t in things if t[0] in (START, FLIGHT, GROUP, TARGET, SHOOTER)}
    splines = dict(level.splines(phase, here))
    # the level's own list is longer than we can hold: the most used models first
    count = {}
    for name in [t[1] for t in things if t[1]] + [s[0] for s in scenery]:
        count[name] = count.get(name, 0) + 1
    fighting = {t[1] for t in things if t[1]}
    index, total = {}, 0
    for name in sorted(count, key=lambda n: (n not in fighting, -count[n], n)):
        if len(models) + 3 > MAX_MODELS:
            break
        found = fetch(name)
        if not found:
            continue
        if name in SCALE:
            found = scaled(found, SCALE[name])
        index[name] = len(models)
        crowd = count[name] > 60  # a forest: every tree has to be cheap
        low = name.lower()
        craft = not crowd and (name in fighting or low.endswith("_wm") or low.startswith("gfx"))
        models.append(reduced(found, NEAR_VERTICES // 6 if crowd else CRAFT_VERTICES if craft else NEAR_VERTICES))
        models.append(reduced(found, FAR_VERTICES // 4 if crowd else FAR_VERTICES))
        full = [] if crowd else reduced(found, FULL_VERTICES)  # transports and cruisers too, not only fighters
        if vertices(full) <= vertices(models[-2]) or total + vertices(full) > FULL_TOTAL:
            full = []
        elif low.endswith("_wm") or low.startswith("tie"):
            sharp.update(key for key, _, _ in full if key)
        total += vertices(full)
        models.append(full)

    # flights that a rule starts later wait until it does; if what starts them is something this
    # port cannot tell (a distance, the player's state) they fly from the beginning
    every = [r for t in things for r in (t[9] if t[0] != GROUP else []) + t[10]] + loose
    while True:  # only rules whose conditions can be told count, and so do only their writes
        known = written(every) + (alive, set(spot))
        left = [r for r in every if sure(r, known)]
        if len(left) == len(every):
            break
        every = left
    starts = set()
    for r in every:
        starts |= started(r, known)

    paths, placed, ids, script = [], [], [], []
    for kind, model, ships, x, y, z, yaw, spline, ident, own, per_ship in things:
        if model and model not in index:
            continue
        path = 0
        if spline in splines and len(splines[spline]) >= 4:
            if spline not in paths and len(paths) < 127:
                paths.append(spline)
            path = paths.index(spline) + 1 if spline in paths else 0
        if kind == GROUP and not path:
            continue  # an ally only flies a path
        asleep = kind == FLIGHT and ident in starts
        here_at = len(placed)
        placed.append((kind | (ships | ASLEEP * asleep) << 8 | path << 16 | index.get(model, 0) << 24, x, y, z, yaw))
        ids.append(ident & 0xFFFF)
        if kind == START:
            script += [(level.GLOBAL, r) for r in own]  # the mission itself
        elif kind in (FLIGHT, TARGET, SHOOTER):
            script += [(here_at, r) for r in own]
        if kind in (FLIGHT, GROUP):
            script += [(level.UNIT_OF + here_at, r) for r in per_ship]
    script += [(level.GLOBAL, r) for r in loose]
    script = [(o, r) for o, r in script if any(r is q for q in every)]  # the rest could only misfire
    scenery = [(index[n], x, y, z, yaw) for n, x, y, z, yaw in scenery if n in index]

    # the textures of the models drawn most come first; past the limit, flat
    order = {k: i for i, k in enumerate(list(textures)[:MAX_TEXTURES])}
    side, body = level.MAX_SIDE, []
    for k in order:
        level.MAX_SIDE = 256 if k in sharp else 128  # VQ: a 128 side costs less than the 64 of RGB565 did
        body.append(level.texture(*textures[k]))
    level.MAX_SIDE = side
    for batches in models:
        body.append(struct.pack("<I", len(batches)))
        for key, color, strips in batches:
            body.append(struct.pack("<iI", order.get(key, -1), sum(map(len, strips)) | sum(color[3:]) << 30))
            body += [struct.pack("<5f2I", *p, *uv, pack_shade(n, color), i == len(s) - 1)
                     for s in strips for i, (p, n, uv) in enumerate(s)]
    body.append(tiles + bytes(-len(tiles) % 4))
    body += [struct.pack("<I4f", *o) for o in placed]
    body.append(struct.pack("<%dH" % len(ids), *ids) + bytes(-2 * len(ids) % 4))
    where = sorted({i for _, r in script for i in seen(r)})  # where the rules measure from, by number
    body.append(struct.pack("<I", len(where)) + b"".join(struct.pack("<I3f", i, *spot[i]) for i in where))
    body.append(struct.pack("<I", len(script) | WINS * any(decides(r, known) for _, r in script)))
    body += [struct.pack("<2I", owner, len(rule)) + rule + bytes(-len(rule) % 4) for owner, rule in script]
    body.append(struct.pack("<I", len(paths)))
    for ident in paths:
        points = splines[ident]
        body.append(struct.pack("<I", len(points)) + b"".join(struct.pack("<3f", *p) for p in points))
    body.append(struct.pack("<I", len(scenery)))
    body += [struct.pack("<I4f", *s) for s in scenery]
    if field:
        width, depth, cell, step, heights, lit = field
        body.append(struct.pack("<2I3f", width, depth, cell, step, shift[2]))
        body.append(heights + lit + bytes(-2 * len(heights) % 4))
    else:
        body.append(struct.pack("<2I3f", 0, 0, 0, 0, 0))
    head = struct.pack("<4s4I3fI", b"R2L2", len(order), len(models), grid_w, grid_d,
                       origin_x, origin_z, size, len(placed))
    enemies = sum((o[0] >> 8 & 127) if o[0] & 255 == FLIGHT else (o[0] & 255) in (TARGET, SHOOTER)
                  for o in placed)
    ground = "relief" if field else "tiles" if tiles else "space"
    wins = sum(decides(r, known) for _, r in script)
    return head + b"".join(body), f"{ground}, {len(models)} models, {enemies} enemies, {len(scenery)} scenery, {len(script)} rules, {wins} win"


def pack_shade(normal, color):
    return level.pack.shade(normal, color[:3])


def read(path):
    if not os.path.exists(path):
        return None
    with open(path, "rb") as f:
        return f.read()


def test():
    assert named(b"\0\0\x01gfxHothTurret\0\0", {"gfxhothturret": "gfxHothTurret"}) == "gfxHothTurret"
    assert named(b"abcd\0", {}) is None

    def record(cls, size=0x100, **words):
        data = bytearray(size)
        struct.pack_into(">5f", data, 16, 1, 2, 3, 0, 180)
        for at, value in words.items():
            struct.pack_into(">I", data, int(at[1:], 16), value)
        return data

    turret = record(0x30)
    turret[0x50:0x56] = b"gun_a\0"
    tie = record(0x23)
    recs = [(7, 1, record(7)), (0x30, 2, bytes(turret)), (0x23, 3, bytes(tie)),
            (level.FLOCK, 4, bytes(record(level.FLOCK, x84=9, xe0=3, xe4=2)))]
    things, scenery, loose = place(recs, {"gun_a": "gun_a", "tieai": "tieAI"}, False)
    assert [(t[0], t[1], t[2], t[7]) for t in things] == [
        (START, None, 0, None), (SHOOTER, "gun_a", 0, None), (FLIGHT, "tieAI", 2, 9)] and not scenery
    win = bytes([1, 1, 1, 0, 0, 3, 0, 0, 0x11, 1, 2, 1, 0x2F, 1, 0, 0])  # timer 2 over: won
    none, timers = (set(), set(), set()), (set(), set(), {2})
    assert decides(win, timers) and not decides(win, none) and not decides(win[:12] + bytes([0x2F, 1, 1, 0]), timers)
    wake = bytes([1, 1, 1, 0, 0, 3, 0, 0, 0x14, 1, 0, 1, 0x41, 2, 0, 9, 0, 1, 0, 0])
    assert started(wake, ({0}, set(), set())) == {9} and not started(wake[:8] + bytes([0x0C]) + wake[9:], none)
    # 3x3 points of period 2, moved one cell in x
    assert shifted(bytes([1, 2, 1, 3, 4, 3, 1, 2, 1]), 3, 3, 1, 0) == bytes([2, 1, 2, 4, 3, 4, 2, 1, 2])
    print("ok")


if __name__ == "__main__":
    if sys.argv[1:] == ["--test"]:
        test()
    elif len(sys.argv) >= 3:
        root, out = os.path.join(sys.argv[1], ".."), sys.argv[2]
        os.makedirs(out, exist_ok=True)
        donor = read(f"{root}/lvlPack00/l01/00")
        for number, pack_number, phases in LEVELS:
            folder = f"{root}/lvlPack{pack_number:02d}/l{number:02d}"
            for phase in phases.split():
                files = {None: read(f"{folder}/{phase}"), "00": read(f"{folder}/00"),
                         "02": read(f"{folder}/02") if phase != "02" else None, "xw": donor}
                name = f"l{number:02d}_{phase}.r2l"
                if sys.argv[3:] and not any(name.startswith(a) for a in sys.argv[3:]):
                    continue  # only the levels named: "l05 l12"
                data, what = build(files, number == 16, RELIEF.get(number, (0, 0, 0.0)))
                with open(f"{out}/{name}", "wb") as f:
                    f.write(data)
                print(f"{name}: {len(data) // 1024} KB, {what}")
    else:
        sys.exit(__doc__)
