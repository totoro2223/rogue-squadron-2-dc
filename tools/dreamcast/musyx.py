#!/usr/bin/env python3
"""The structure of the game's sound file (audio/data, MusyX), as far as it is decoded.

Usage:
  python tools/dreamcast/musyx.py <extracted data dir>      list groups, banks and songs

File layout (all big endian):
  0x0000  u32 pool offset, u32 group table offset, u32 12, u32 29, then offsets of id lists (u16 lists ended by ffff)
  table   u32 count (39), then one u32 offset per group
  group   four (offset, size) pairs: pool 1 (macros), pool 2, sample directory + ADPCM parameters,
          sample data (DSP ADPCM). Song groups go on with: (songs offset, 0x1c), u32 count,
          u32 where the entries start, u32 where they end, and per song 12 bytes:
          u32 offset, u32 size, u16 id, u16 id.
  song    u32 0x18, u32 offset of the table of track offsets, u32 offset of the channel map, 0,
          u32 tempo-ish (0x87), ... ; the tracks hold 6 byte events that look like
          (note, velocity, u16 delta, u16 length). Not decoded: the programs (which sample plays a note),
          the controllers and the loops; those are in the pools.
"""
import os
import struct
import sys


def groups(d):
    count = struct.unpack_from(">I", d, 0x4B0)[0]
    out = []
    for at in struct.unpack_from(">%dI" % count, d, 0x4B4):
        pairs = struct.unpack_from(">8I", d, at)
        group = {"at": at, "pool": pairs[0:2], "pool2": pairs[2:4], "sdir": pairs[4:6], "samples": pairs[6:8], "songs": []}
        if at + 0x38 < len(d):
            songs_at, _, n, first, last = struct.unpack_from(">5I", d, at + 0x20)
            if 0 < n < 200 and last - first == 12 * n and first < len(d):
                group["songs"] = [struct.unpack_from(">IIHH", d, first + 12 * i) for i in range(n)]
        out.append(group)
    return out


def tracks(d, song):
    """Offsets of the tracks of a song (relative to its start)."""
    offset, size = song[0], song[1]
    table = struct.unpack_from(">I", d, offset + 4)[0]
    first = struct.unpack_from(">I", d, offset + table)[0]
    n = (first - table) // 4
    return [o for o in struct.unpack_from(">%dI" % n, d, offset + table) if o < size]


def main(source):
    with open(os.path.join(source, "audio", "data"), "rb") as f:
        d = f.read()
    for i, g in enumerate(groups(d)):
        print("group %2d: pool %d B, sdir %d B, samples %d KB%s" % (
            i, g["pool"][1], g["sdir"][1], g["samples"][1] // 1024, ", %d songs" % len(g["songs"]) if g["songs"] else ""))
        for k, s in enumerate(g["songs"]):
            print("    song %2d: id %04x/%04x, %5d B, %d tracks" % (k, s[2], s[3], s[1], len(tracks(d, s))))


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
