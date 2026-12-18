#!/usr/bin/env python3
"""Extract meshes and textures from a model resource of your own disc.

The file ends with a directory of sections (see sections): _ge geometry, _si
materials, _tpi texture index, _tpd texture data. The geometry chunk holds
linked lists of meshes (see walk). Mesh record (big-endian): +4 u16 flags, +16
positions, +20 normals, +28 uv, +36 GX display list, +40 its size. Pointers are
relative to the start of the chunk.

Usage:
  python tools/dreamcast/mesh.py <resource> <out.obj> [preview.png]
  python tools/dreamcast/mesh.py --test
"""
import math
import struct
import sys

QUADS, TRIS, STRIP, FAN = 0x80, 0x90, 0x98, 0xA0


def index_sizes(flags):
    """Bytes of each index in a vertex, in GX order: matrix, position, normal, colour, uv."""
    sizes = [("mtx", 1)] if flags & 0x2000 else []
    nrm = 2 if flags & 2 else 1
    if flags & 0x1000:  # normal, binormal and tangent, one index each
        nrm *= 3
    sizes += [("pos", 2 if flags & 1 else 1), ("nrm", nrm)]
    if flags & 0x4000:
        sizes.append(("col", 2 if flags & 4 else 1))
    if flags & 0x8000:
        sizes.append(("uv", 2 if flags & 8 else 1))
    return sizes


def parse_list(data, offset, size, flags, attr="pos"):
    """[(primitive, [index of attr, ...])], or None if this is not a display list."""
    sizes = index_sizes(flags)
    stride = sum(n for _, n in sizes)
    names = [name for name, _ in sizes]
    attr_at = sum(n for _, n in sizes[:names.index(attr)])
    attr_len = dict(sizes)[attr]
    if attr == "nrm" and flags & 0x1000:
        attr_len //= 3  # the normal is the first of the three
    end, out = offset + size, []
    while offset < end:
        op = data[offset]
        if op == 0:  # padding up to 32 bytes
            return out if out and not any(data[offset:end]) else None
        prim = op & 0xF8
        if prim not in (QUADS, TRIS, STRIP, FAN) or offset + 3 > end:
            return None
        count = int.from_bytes(data[offset + 1:offset + 3], "big")
        offset += 3
        if not count or offset + count * stride > end:
            return None
        starts = range(offset + attr_at, offset + attr_at + count * stride, stride)
        out.append((prim, [int.from_bytes(data[s:s + attr_len], "big") for s in starts]))
        offset += count * stride
    return out


def triangles(prim, v):
    if prim == TRIS:
        return [tuple(v[i:i + 3]) for i in range(0, len(v) - 2, 3)]
    if prim == STRIP:  # every other triangle is wound the other way
        return [(v[i], v[i + 1], v[i + 2]) if i % 2 == 0 else (v[i + 1], v[i], v[i + 2])
                for i in range(len(v) - 2)]
    if prim == FAN:
        return [(v[0], v[i], v[i + 1]) for i in range(1, len(v) - 1)]
    return [t for i in range(0, len(v) - 3, 4)
            for t in ((v[i], v[i + 1], v[i + 2]), (v[i], v[i + 2], v[i + 3]))]


def strips(prim, v):
    """The same surface as triangle strips."""
    if prim == STRIP:
        return [v]
    if prim == QUADS:
        return [[v[i], v[i + 1], v[i + 3], v[i + 2]] for i in range(0, len(v) - 3, 4)]
    return [list(t) for t in triangles(prim, v)]


def sections(data):
    """{suffix: (offset, size)} from the directory of 48 byte entries at the end.

    The first of each suffix is the model itself; later ones are broken-off parts.
    """
    length = struct.unpack_from(">I", data, len(data) - 4)[0]
    out = {}
    for at in range(len(data) - length, len(data), 48):
        name = data[at:at + 32].split(b"\0")[0].decode()
        if name:
            out.setdefault(name.rsplit("_", 1)[-1], struct.unpack_from(">II", data, at + 32))
    return out


def rgba8(data, offset, width, height):
    """RGB bytes of a GX RGBA8 image: 4x4 tiles of 64 bytes, 16 (alpha, red) pairs then 16 (green, blue) pairs."""
    out = bytearray(width * height * 3)
    for ty in range(0, height, 4):
        for tx in range(0, width, 4):
            tile = offset + 64 * ((ty // 4) * ((width + 3) // 4) + tx // 4)
            for i in range(16):
                x, y = tx + i % 4, ty + i // 4
                if x < width and y < height:
                    at = 3 * (y * width + x)
                    out[at] = data[tile + 2 * i + 1]
                    out[at + 1] = data[tile + 32 + 2 * i]
                    out[at + 2] = data[tile + 32 + 2 * i + 1]
    return bytes(out)


def cmpr(data, offset, width, height):
    """RGB bytes of a GX CMPR image: 8x8 tiles of four DXT1 blocks. Alpha is dropped: see alpha()."""
    def rgb(c):
        return ((c >> 11) * 255 // 31, (c >> 5 & 63) * 255 // 63, (c & 31) * 255 // 31)

    out = bytearray(width * height * 3)
    for ty in range(0, height, 8):
        for tx in range(0, width, 8):
            for bx, by in ((0, 0), (4, 0), (0, 4), (4, 4)):
                c0, c1, bits = struct.unpack_from(">HHI", data, offset)
                offset += 8
                a, b = rgb(c0), rgb(c1)
                if c0 > c1:
                    pal = [a, b, [(5 * x + 3 * y) >> 3 for x, y in zip(a, b)],
                           [(3 * x + 5 * y) >> 3 for x, y in zip(a, b)]]
                else:
                    mid = [(x + y) >> 1 for x, y in zip(a, b)]
                    pal = [a, b, mid, mid]
                for i in range(16):
                    x, y = tx + bx + (i & 3), ty + by + (i >> 2)
                    if x < width and y < height:
                        at = 3 * (y * width + x)
                        out[at:at + 3] = bytes(pal[bits >> (30 - 2 * i) & 3])
    return bytes(out)


def alpha(data, offset, width, height):
    """One byte per texel, 0 where a GX CMPR image is clear."""
    out = bytearray(b"\xff" * (width * height))
    for ty in range(0, height, 8):
        for tx in range(0, width, 8):
            for bx, by in ((0, 0), (4, 0), (0, 4), (4, 4)):
                c0, c1, bits = struct.unpack_from(">HHI", data, offset)
                offset += 8
                if c0 <= c1 and bits:
                    for i in range(16):
                        x, y = tx + bx + (i & 3), ty + by + (i >> 2)
                        if x < width and y < height and bits >> (30 - 2 * i) & 3 == 3:
                            out[y * width + x] = 0
    return bytes(out)


def materials(data):
    """[((r, g, b), texture)]; texture is (width, height, RGB bytes) or None.

    _si: "ABME", u32 count, records of 0x110: +0x18 diffuse RGBA, +0x34 width,
    height, +0x39 GX format, +0x48 texture id. _tpi: "SMMJ", u32 count, records
    of 20 byte id and u32 offset into _tpd.
    """
    part = sections(data)
    head = part["si"][0]
    if data[head:head + 4] != b"ABME":
        raise ValueError("no material table")
    where = {}
    if "tpi" in part:
        index = part["tpi"][0]
        for i in range(struct.unpack_from(">I", data, index + 4)[0]):
            at = index + 8 + 24 * i
            where[data[at:at + 20]] = part["tpd"][0] + struct.unpack_from(">I", data, at + 20)[0]
    out = []
    for i in range(struct.unpack_from(">I", data, head + 4)[0]):
        at = head + 8 + 0x110 * i
        width, height = struct.unpack_from(">HH", data, at + 0x34)
        texture = None
        if width:
            if data[at + 0x39] != 14:
                raise ValueError("texture format %d not handled" % data[at + 0x39])
            texture = width, height, cmpr(data, where[data[at + 0x48:at + 0x5C]], width, height)
        out.append((tuple(data[at + 0x18:at + 0x1B]), texture))
    return out


def chain(data, base, ptr):
    """Offsets of a linked list whose first word is the next pointer."""
    seen = set()
    while ptr:
        at = base + ptr
        if ptr in seen or at + 16 > len(data):
            raise ValueError("bad list")
        seen.add(ptr)
        yield at
        ptr = struct.unpack_from(">I", data, at)[0]


def walk(data, base, bones=False):
    """[(mesh record, format words, material)] of the geometry chunk at base.

    base +4 and +8: group lists. Group: next, sections, u32 format count, format
    words. Section: next, u16 material, u16, nodes. Node: next, mesh, u16 matrix.
    """
    word = lambda o: struct.unpack_from(">I", data, o)[0]
    out = []
    for head in (word(base + 4), word(base + 8)):
        for group in chain(data, base, head):
            count = data[group + 11]
            if not 0 < count <= 8:
                raise ValueError("bad format count")
            formats = struct.unpack_from(">%dI" % count, data, group + 12)
            for section in chain(data, base, word(group + 4)):
                material = struct.unpack_from(">H", data, section + 4)[0]
                for node in chain(data, base, word(section + 8)):
                    if word(node + 4):
                        bone = (struct.unpack_from(">H", data, node + 8)[0],) if bones else ()
                        out.append((base + word(node + 4), formats, material) + bone)
    return out


def mesh(data, base, record, formats):
    """(positions, triangles, strips of (position, normal, uv)) of one mesh record."""
    flags = struct.unpack_from(">H", data, record + 4)[0]
    start, size = struct.unpack_from(">II", data, record + 36)
    start += base
    prims = parse_list(data, start, size, flags)
    if not prims:
        raise ValueError("bad display list")
    # The low bits of the draw command pick the vertex format. A format word
    # holds type (s8, s16, f32) and fraction: position in bits 0-1 and 6-10,
    # normal type in 2-3, uv in 4-5 and 16-20.
    fmt = formats[data[start] & 7]

    def array(attr, offset, kind, components, scale, stride=None):
        """One entry of the attribute per vertex, primitive by primitive."""
        code = "bhf"[kind]
        at = base + struct.unpack_from(">I", data, record + offset)[0]
        stride = stride or components * struct.calcsize(code)
        if code == "f":
            scale = 1
        return [[tuple(c * scale for c in struct.unpack_from(">%d%s" % (components, code), data, at + stride * i))
                 for i in indices]
                for _, indices in parse_list(data, start, size, flags, attr)]

    pos = array("pos", 16, fmt & 3, 3, 1.0 / (1 << (fmt >> 6 & 31)))
    # With NBT stored together (bits 21-22 == 1) a normal entry holds three vectors.
    kind = fmt >> 2 & 3
    wide = 3 * struct.calcsize("bhf"[kind]) * (3 if fmt >> 21 & 3 == 1 else 1)
    nrm = array("nrm", 20, kind, 3, 1, wide)
    if flags & 0x8000:
        uv = array("uv", 28, fmt >> 4 & 3, 2, 1.0 / (1 << (fmt >> 16 & 31)))
    else:
        uv = [[(0, 0)] * len(v) for v in pos]
    verts = [None] * (1 + max(max(v) for _, v in prims))
    out, tris = [], []
    for k, (prim, indices) in enumerate(prims):
        for i, p in zip(indices, pos[k]):
            verts[i] = p
        out += strips(prim, list(zip(pos[k], nrm[k], uv[k])))
        tris += [t for t in triangles(prim, indices) if len(set(t)) == 3]
    return [v or (0, 0, 0) for v in verts], tris, out


def load(data):
    """[(positions, triangles, strips, material)] per mesh."""
    base = sections(data)["ge"][0]
    return [mesh(data, base, r, f) + (m,) for r, f, m in walk(data, base)]


def write_obj(path, meshes):
    with open(path, "w") as f:
        first = 1
        for n, (verts, tris, _, _) in enumerate(meshes):
            f.write(f"o mesh{n}\n")
            f.writelines("v %f %f %f\n" % v for v in verts)
            f.writelines("f %d %d %d\n" % tuple(first + i for i in t) for t in tris)
            first += len(verts)


def preview(path, meshes, mats, size=800):
    """Textured three-quarter view with a depth buffer, to check the conversion by eye."""
    from PIL import Image

    ca, sa, cb, sb = math.cos(0.6), math.sin(0.6), math.cos(0.5), math.sin(0.5)

    def view(p):
        x, y, z = p
        x, z = x * ca + z * sa, z * ca - x * sa
        return x, y * cb - z * sb, y * sb + z * cb

    faces = []
    for _, _, mesh_strips, m in meshes:
        for strip in mesh_strips:
            corners = [(view(p), view(n), uv) for p, n, uv in strip]
            faces += [(corners[i:i + 3], m) for i in range(len(corners) - 2)]
    extent = max(abs(c) for f, _ in faces for p, _, _ in f for c in p[:2])
    scale = size * 0.47 / extent
    pixels = bytearray((16, 16, 24) * (size * size))
    depth = [-1e30] * (size * size)
    for tri, m in faces:
        color, texture = mats[m]
        (x0, y0), (x1, y1), (x2, y2) = [(size / 2 + p[0] * scale, size / 2 - p[1] * scale) for p, _, _ in tri]
        area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
        if abs(area) < 1e-9:
            continue
        normal = [sum(c[1][k] for c in tri) for k in range(3)]
        light = 0.45 + 0.55 * abs(normal[2]) / (math.sqrt(sum(c * c for c in normal)) or 1)
        for y in range(max(0, int(min(y0, y1, y2))), min(size, int(max(y0, y1, y2)) + 1)):
            for x in range(max(0, int(min(x0, x1, x2))), min(size, int(max(x0, x1, x2)) + 1)):
                w1 = ((x - x0) * (y2 - y0) - (x2 - x0) * (y - y0)) / area
                w2 = ((x1 - x0) * (y - y0) - (x - x0) * (y1 - y0)) / area
                w0 = 1 - w1 - w2
                if w0 < 0 or w1 < 0 or w2 < 0:
                    continue
                z = w0 * tri[0][0][2] + w1 * tri[1][0][2] + w2 * tri[2][0][2]
                at = y * size + x
                if z <= depth[at]:
                    continue
                depth[at] = z
                rgb = color
                if texture:
                    tw, th, image = texture
                    u = int((w0 * tri[0][2][0] + w1 * tri[1][2][0] + w2 * tri[2][2][0]) * tw) % tw
                    v = int((w0 * tri[0][2][1] + w1 * tri[1][2][1] + w2 * tri[2][2][1]) * th) % th
                    texel = image[3 * (v * tw + u):3 * (v * tw + u) + 3]
                    rgb = [a * b // 255 for a, b in zip(color, texel)]
                pixels[3 * at:3 * at + 3] = bytes(min(255, int(c * light)) for c in rgb)
    Image.frombytes("RGB", (size, size), bytes(pixels)).save(path)


def test():
    # a strip of 4 vertices: matrix byte absent, 8-bit position and normal, 16-bit uv
    body = bytes([STRIP, 0, 4]) + b"".join(bytes([i, 9, 0, 7]) for i in range(4))
    data = body + bytes(32 - len(body))
    assert parse_list(data, 0, 32, 0x8008) == [(STRIP, [0, 1, 2, 3])]
    assert parse_list(b"\x12" * 32, 0, 32, 0) is None
    assert triangles(STRIP, [0, 1, 2, 3]) == [(0, 1, 2), (2, 1, 3)]
    assert triangles(QUADS, [0, 1, 2, 3]) == [(0, 1, 2), (0, 2, 3)]
    assert sum(n for _, n in index_sizes(0xE00F)) == 9
    assert sum(n for _, n in index_sizes(0x9000)) == 5
    # one group, section, node and mesh; a s16 triangle with fraction 1
    chunk = bytearray(0x100)
    struct.pack_into(">III", chunk, 0, 0, 0x10, 0)
    struct.pack_into(">IIII", chunk, 0x10, 0, 0x20, 1, 1 | 1 << 6)
    struct.pack_into(">IHHI", chunk, 0x20, 0, 5, 0, 0x30)  # material 5
    struct.pack_into(">II", chunk, 0x30, 0, 0x40)
    struct.pack_into(">I", chunk, 0x40 + 16, 0x80)
    struct.pack_into(">I", chunk, 0x40 + 20, 0xC0)
    struct.pack_into(">II", chunk, 0x40 + 36, 0xA0, 32)
    chunk[0xC2] = 64  # s8 normal (0, 0, 64)
    struct.pack_into(">9h", chunk, 0x80, 0, 0, 0, 2, 0, 0, 0, 2, 0)
    chunk[0xA0:0xA9] = bytes([TRIS, 0, 3, 0, 0, 1, 0, 2, 0])  # (position, normal) x 3
    entry = struct.pack(">32s4I", b"x_ge", 0, len(chunk), 0, 0)
    data = bytes(chunk) + entry + bytes(44) + struct.pack(">I", 96)
    corners = [(p, (0, 0, 64), (0, 0)) for p in ((0, 0, 0), (1, 0, 0), (0, 1, 0))]
    assert load(data) == [([(0, 0, 0), (1, 0, 0), (0, 1, 0)], [(0, 1, 2)], [corners], 5)]
    # one CMPR tile: red, green, blue and white blocks
    tile = b"".join(struct.pack(">HHI", c, 0, 0) for c in (0xF800, 0x07E0, 0x001F, 0xFFFF))
    image = cmpr(tile, 0, 8, 8)
    assert [image[3 * i:3 * i + 3] for i in (0, 4, 32, 36)] == [
        b"\xff\0\0", b"\0\xff\0", b"\0\0\xff", b"\xff\xff\xff"]
    print("ok")


if __name__ == "__main__":
    if sys.argv[1:] == ["--test"]:
        test()
    elif len(sys.argv) >= 3:
        with open(sys.argv[1], "rb") as f:
            data = f.read()
        meshes = load(data)
        write_obj(sys.argv[2], meshes)
        print(f"{len(meshes)} meshes, {sum(len(m[0]) for m in meshes)} vertices, "
              f"{sum(len(m[1]) for m in meshes)} triangles")
        if len(sys.argv) > 3 and meshes:
            preview(sys.argv[3], meshes, materials(data))
    else:
        sys.exit(__doc__)
