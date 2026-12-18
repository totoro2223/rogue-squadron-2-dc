#!/usr/bin/env python3
"""The structure of the game's sound file (audio/data, MusyX), as far as it is decoded.

Usage:
  python tools/dreamcast/musyx.py <extracted data dir> [group]   list groups, banks and songs; or the samples of one group;
  python tools/dreamcast/musyx.py <data dir> <group> <out.r2s> [max Hz]   convert a group's samples to AICA ADPCM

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
import subprocess
import sys
import tempfile
import wave

WAV2ADPCM = os.environ.get("WAV2ADPCM", r"D:\DreamSDK\opt\toolchains\dc\kos\utils\wav2adpcm\wav2adpcm.exe")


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


def entries(d, g):
    """The samples of a group: dicts with id, offset (in the group's sample data), rate, count, loop
    (start, length; length 0 = no loop), adpcm (the 40 byte parameters: u8 0, u8 8 (bytes per frame),
    u8 first frame header, u8 ?, s16 history 1 and 2, then 8 pairs of coefficients)."""
    at = g["sdir"][0]
    out = []
    while struct.unpack_from(">I", d, at + 32 * len(out))[0] != 0xFFFFFFFF:
        i = len(out)
        sid, off, _, word, count, start, length, param = struct.unpack_from(">HxxIIIIIII", d, at + 32 * i)
        out.append({"id": sid, "offset": off, "pitch": word >> 24, "rate": word & 0xFFFF, "format": count >> 24,
                    "count": count & 0xFFFFFF, "loop": (start, length), "adpcm": d[at + param:at + param + 40]})
    return out


def dsp(data, count, coefs, hist=(0, 0)):
    """Nintendo DSP ADPCM (8 byte frames, 14 samples each) to a list of 16 bit samples."""
    h1, h2 = hist
    out = []
    for f in range((count + 13) // 14):
        head = data[8 * f]
        scale, c1, c2 = 1 << (head & 15), coefs[2 * (head >> 4)], coefs[2 * (head >> 4) + 1]
        for k in range(min(14, count - 14 * f)):
            byte = data[8 * f + 1 + k // 2]
            n = (byte >> 4) if k % 2 == 0 else (byte & 15)
            n -= 16 if n > 7 else 0
            v = max(-32768, min(32767, ((n * scale << 11) + 1024 + c1 * h1 + c2 * h2) >> 11))
            out.append(v)
            h2, h1 = h1, v
    return out


def pcm(d, g, e):
    """The samples of one entry as 16 bit PCM (DSP ADPCM)."""
    start = g["samples"][0] + e["offset"]
    if e["format"] not in (0, 1, 5):  # all three are DSP ADPCM (0.57 bytes per sample)
        return None
    coefs = struct.unpack_from(">16h", e["adpcm"], 8)
    return dsp(d[start:start + (e["count"] + 13) // 14 * 8], e["count"], coefs)


def macros(d, g):
    """{id: bytes of 8 byte commands} from the group's second pool (header: offsets of macros, tables, keymaps, layers)."""
    p, size = g["pool2"]
    b = d[p:p + size]
    at = struct.unpack_from(">I", b, 0)[0]
    end = min([o for o in struct.unpack_from(">3I", b, 4) if o] + [size])
    out = {}
    while at + 8 <= end:
        n, mid = struct.unpack_from(">IHxx", b, at)
        if n < 8:
            break
        out[mid] = b[at + 8:at + n]
        at += n
    return out


def objects(d, g):
    """The setups of the group's first pool: {id: bytes}. The objects are chained: u32 offset of the next one
    (0 at the last), u16 id, u16 0, then 8 offsets (from the object's start) of lists and tables."""
    p, size = g["pool"]
    b = d[p:p + size]
    out, at = {}, 0
    while at + 8 <= len(b):
        nxt, mid = struct.unpack_from(">IH", b, at)
        end = nxt if at < nxt <= len(b) else len(b)
        out[mid] = (at, b[at:end])
        if end == len(b):
            break
        at = end
    return out


def setup(d, g, sid):
    """The ids (macros first) of the objects a song's setup needs, or None if it is not in this group."""
    found = objects(d, g).get(sid)
    if found is None:
        return None
    base, o = found
    ids, at = [], struct.unpack_from(">I", o, 8)[0] - base
    while struct.unpack_from(">H", o, at)[0] != 0xFFFF:
        ids.append(struct.unpack_from(">H", o, at)[0] & 0x7FFF)
        at += 2
    return ids


def pool2(d, g):
    """(macros, keymaps, layers): {id: bytes}; the second pool's header holds where each kind starts."""
    p, size = g["pool2"]
    b = d[p:p + size]
    offs = struct.unpack_from(">4I", b, 0)

    def walk(a, e):
        out = {}
        while a + 8 <= e:
            n, i = struct.unpack_from(">IHxx", b, a)
            if n < 8:
                break
            out[i] = b[a + 8:a + n]
            a += n
        return out

    return walk(offs[0], min([o for o in offs[1:] if o] + [size])), walk(offs[2], offs[3] or size), walk(offs[3], size)


class Instruments:
    """What plays when: a song's setup says each MIDI channel's program (its object: a layer that splits the keys among
    macros, a keymap with a macro per key, or a macro), and a macro's START_SAMPLE command names the sample."""

    def __init__(self, d, g, sid):
        found = objects(d, g).get(sid)
        if found is None:
            raise KeyError("setup %x" % sid)
        base, o = found
        self.macros, self.keymaps, self.layers = pool2(d, g)
        offs = [x - base for x in struct.unpack_from(">8I", o, 8)]
        self.normal, self.drums = {}, {}
        for table, at in ((self.normal, offs[5]), (self.drums, offs[6])):
            while struct.unpack_from(">H", o, at)[0] != 0xFFFF:
                ident, _, _, program, _ = struct.unpack_from(">HBBBB", o, at)
                table[program] = ident
                at += 6
        self.channels = [struct.unpack_from(">BBBBB", o, offs[7] + 4 + 5 * c) for c in range(16)]  # program, volume, pan, ...

    def sample(self, macro):
        body = self.macros.get(macro, b"")
        for i in range(0, len(body) - 7, 8):
            w0 = struct.unpack_from(">I", body, i)[0]
            if w0 & 255 == 0x10:
                return w0 >> 8 & 0xFFFF
        return None

    def resolve(self, channel, note):
        """(sample id, semitones to add to the note) for a note on a channel, or None."""
        program = self.channels[channel][0]
        ident = (self.drums.get(program) if channel == 9 else None) or self.normal.get(program)
        if ident is None:
            return None
        if ident & 0x8000:
            body = self.layers.get(ident, b"")
            for i in range(struct.unpack_from(">I", body, 0)[0]):
                macro, lo, hi, trans = struct.unpack_from(">HBBb", body, 4 + 12 * i)
                if lo <= note <= hi:
                    s = self.sample(macro)
                    return (s, trans) if s is not None else None
            return None
        if ident & 0x4000:
            body = self.keymaps.get(ident, b"")
            macro, trans = struct.unpack_from(">Hb", body, 8 * note) if len(body) >= 8 * note + 8 else (0xFFFF, 0)
            s = None if macro == 0xFFFF else self.sample(macro)
            return (s, trans) if s is not None else None
        s = self.sample(ident)
        return (s, 0) if s is not None else None


def needs(d, g, song):
    """Ids of the samples a song can play: those of the macros of its setup; all of the group when unknown."""
    ids = setup(d, g, song[2])
    M = macros(d, g)
    if ids is None:
        return None
    out = set()
    for m in ids:
        body = M.get(m, b"")
        for i in range(0, len(body) - 7, 8):
            w0 = struct.unpack_from(">I", body, i)[0]
            if w0 & 255 == 0x10:  # START_SAMPLE
                out.add(w0 >> 8 & 0xFFFF)
    return out


def resample(p, rate, cap):
    """Linear resampling down to at most cap Hz; returns (samples, new rate)."""
    if rate <= cap:
        return p, rate
    n = len(p) * cap // rate
    out = []
    for i in range(n):
        x = i * rate / cap
        k = int(x)
        f = x - k
        out.append(int(p[k] + (p[min(k + 1, len(p) - 1)] - p[k]) * f))
    return out, cap


def aica(p):
    """16 bit samples to Yamaha AICA ADPCM (4 bits each, KOS's wav2adpcm), padded to a multiple of 4 samples."""
    p = p + [0] * (-len(p) % 4)
    with tempfile.TemporaryDirectory() as t:
        a, b = os.path.join(t, "a.wav"), os.path.join(t, "b.wav")
        with wave.open(a, "wb") as w:
            w.setnchannels(1), w.setsampwidth(2), w.setframerate(22050)
            w.writeframes(struct.pack("<%dh" % len(p), *p))
        subprocess.run([WAV2ADPCM, "-t", a, b], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        with open(b, "rb") as f:
            data = f.read()
    return data[data.index(b"data") + 8:]


def export(d, group, out, cap=22050):
    """A bank for the console: u32 count, then per sample u16 id, u16 rate, u32 loop start, u32 loop end
    (in the new samples; end 0 = no loop), u32 bytes, and the AICA ADPCM."""
    g = groups(d)[group]
    parts = []
    for e in entries(d, g):
        p = pcm(d, g, e)
        if p is None:
            continue
        q, rate = resample(p, e["rate"], cap)
        k = len(q) / max(1, len(p))
        start, length = e["loop"]
        end = int((start + length) * k) if length else 0
        data = aica(q)
        parts.append(struct.pack("<HHIII", e["id"], rate, int(start * k), end, len(data)) + data)
    with open(out, "wb") as f:
        f.write(struct.pack("<I", len(parts)) + b"".join(parts))
    return sum(map(len, parts))


def main(source):
    with open(os.path.join(source, "audio", "data"), "rb") as f:
        d = f.read()
    if len(sys.argv) > 3:
        print("%d bytes" % export(d, int(sys.argv[2]), sys.argv[3], int(sys.argv[4]) if len(sys.argv) > 4 else 22050))
        return
    if len(sys.argv) > 2:
        g = groups(d)[int(sys.argv[2])]
        for e in entries(d, g):
            p = pcm(d, g, e)
            if p is None:
                print("sample %04x: format %d, %d samples" % (e["id"], e["format"], e["count"]))
                continue
            rough = sum(abs(a - b) for a, b in zip(p, p[1:])) / max(1, sum(abs(a) for a in p))
            print("sample %04x: %6d at %7d, %5d Hz, fmt %d, loop %s, roughness %.2f" % (
                e["id"], e["count"], e["offset"], e["rate"], e["format"], e["loop"], rough))
        return
    for i, g in enumerate(groups(d)):
        print("group %2d: pool %d B, sdir %d B, samples %d KB%s" % (
            i, g["pool"][1], g["sdir"][1], g["samples"][1] // 1024, ", %d songs" % len(g["songs"]) if g["songs"] else ""))
        for k, s in enumerate(g["songs"]):
            print("    song %2d: id %04x/%04x, %5d B, %d tracks" % (k, s[2], s[3], s[1], len(tracks(d, s))))


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3, 4, 5):
        sys.exit(__doc__)
    main(sys.argv[1])
