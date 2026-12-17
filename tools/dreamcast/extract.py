#!/usr/bin/env python3
"""Extract the game's resource packs (Rogue2/*.dir + *.dat) from your own disc.

A .dir is a text index (name, offset, length, attrib, depth); attrib 128 marks
a folder. A leaf is either a zlib stream or stored as is.

Usage:
  python tools/dreamcast/extract.py <disc.rvz|iso> <outdir> [pack ...]   # default: all packs
  python tools/dreamcast/extract.py --test
"""
import collections
import os
import sys
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import rvz  # noqa: E402

FOLDER = 128


def parse_dir(data):
    for line in data.decode("latin1").splitlines()[1:]:
        if line.strip():
            name, off, size, attrib, _depth = line.split()
            yield name, int(off), int(size), int(attrib)


def unpack(blob):
    if blob[:2] in (b"\x78\xda", b"\x78\x9c", b"\x78\x01"):
        return zlib.decompress(blob)
    return blob


def safe_path(out, name):
    parts = name.split("/")
    if any(p in ("", ".", "..") or "\\" in p or ":" in p for p in parts):
        raise ValueError(f"bad resource name: {name!r}")
    return os.path.join(out, *parts)


def extract(disc_path, out, packs):
    disc = rvz.Disc(disc_path)
    files = {p.split("/")[-1]: (o, s) for p, is_dir, o, s in rvz.fst_entries(disc) if not is_dir}
    packs = packs or sorted(n[:-4] for n in files if n.endswith(".dir"))
    for pack in packs:
        index = disc.read(*files[pack + ".dir"])
        base, size = files[pack + ".dat"]
        kinds = collections.Counter()
        total = 0
        for name, off, length, attrib in parse_dir(index):
            if attrib & FOLDER:
                continue
            if off + length > size:
                raise ValueError(f"{pack}: {name} runs past the pack")
            data = unpack(disc.read(base + off, length))
            dst = safe_path(os.path.join(out, pack), name)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(dst, "wb") as f:
                f.write(data)
            kinds["files"] += 1
            total += len(data)
        print(f"{pack}: {kinds['files']} files, {total / 1048576:.1f} MB")


def test():
    index = b"resname offset length attrib depth\r\na 32 9 128 0\r\na/b 32 9 0 1\r\n"
    assert list(parse_dir(index)) == [("a", 32, 9, 128), ("a/b", 32, 9, 0)]
    assert unpack(zlib.compress(b"hola", 9)) == b"hola"
    assert unpack(b"\x01\x71") == b"\x01\x71"
    for bad in ("../x", "a//b", "c:/x", "a\\b"):
        try:
            safe_path("out", bad)
        except ValueError:
            continue
        raise AssertionError(bad)
    print("ok")


if __name__ == "__main__":
    if sys.argv[1:] == ["--test"]:
        test()
    elif len(sys.argv) >= 3:
        extract(sys.argv[1], sys.argv[2], sys.argv[3:])
    else:
        sys.exit(__doc__)
