#!/usr/bin/env python3
"""The music of the disc: one file per song in <out>/mus (R2B1), for the console's sequencer.

  python tools/dreamcast/music.py <extracted data dir> <out dir>

The 26 songs of audio group 20 are the music (the other song groups only hold short jingles): 9 to 19 are the 11
themes (ids 0 to 10), 0 is the menu. Level N plays theme N mod 11: that order is a guess. What is NOT known yet (see musyx.py): which
instrument each track asks for. A track gets the sample of the song's group whose root key is nearest its
median note (preferring the ones that loop), so the notes and their rhythm are the game's, the timbres are not.

R2B1: "R2B1", u16 bpm, u16 ticks per quarter, u16 samples, u16 0, u32 events,
  per sample: u16 rate, u8 root key, u8 loops, u32 loop start, u32 loop end (samples), u32 bytes, AICA ADPCM
  per event (12 bytes, by time): u32 tick, u8 sample, u8 note, u8 velocity, u8 0, u16 length ticks, u16 0
"""
import os
import statistics
import struct
import sys

import musyx

TPQ = 48
MAX_SAMPLES = 65000  # the AICA counts samples in 16 bits
MIN_NOTES = 6
MAX_EVENTS = 9000


def valid(b, p):
    n, v, length, delta = struct.unpack_from(">BBHH", b, p)
    return 12 <= n < 112 and 1 <= v < 128 and 0 < length < 0x4000


def notes(b, x, y):
    """[(tick, note, velocity, length)] of a track: 6 byte events (note, velocity, length, delay to the next);
    the odd event in between (controllers, program) is skipped by looking for the next run of notes."""
    p = x + 8
    out, t = [], 0
    while p + 6 <= y:
        if all(p + 6 * k + 6 <= y and valid(b, p + 6 * k) for k in range(3)) or (valid(b, p) and p + 12 > y):
            n, v, length, delta = struct.unpack_from(">BBHH", b, p)
            out.append((t, n, v, length))
            t += delta
            p += 6
        else:
            p += 2
    return out


def pick(cands, median, drum):
    """A drum track (3 notes or fewer) takes a short one-shot sample; the rest the nearest root key, looping if possible."""
    if drum:
        shots = [e for e in cands if not e["loop"][1] and e["count"] < 30000] or cands
        return min(shots, key=lambda e: e["count"])
    return min(cands, key=lambda e: (abs(e["pitch"] - median) - (4 if e["loop"][1] else 0), -e["count"]))


def build(d, group, index, out):
    g = musyx.groups(d)[group]
    song = g["songs"][index]
    b = d[song[0]:song[0] + song[1]]
    offsets = musyx.tracks(d, song) + [song[1]]
    tempo = struct.unpack_from(">I", b, 0x10)[0] or 120
    entries = {e["id"]: e for e in musyx.entries(d, g)}
    known = musyx.needs(d, g, song)
    cands = [e for k, e in entries.items() if (not known or k in known) and e["count"] > 3000 and e["format"] in (0, 1, 5)]
    if not cands:
        cands = [e for e in entries.values() if e["count"] > 3000]
    chosen, events = [], []
    for k in range(len(offsets) - 1):
        ns = notes(b, offsets[k], offsets[k + 1])
        if len(ns) < MIN_NOTES:
            continue
        median = statistics.median(n[1] for n in ns)
        drum = len({n[1] for n in ns}) <= 3
        e = dict(pick(cands, median, drum))
        if drum:
            e["pitch"] = round(median)  # played as it is
        key = (e["id"], e["pitch"])
        if key not in [(c["id"], c["pitch"]) for c in chosen]:
            chosen.append(e)
        i = [(c["id"], c["pitch"]) for c in chosen].index(key)
        events += [(t, i, n, v, min(length, 0xFFFF)) for t, n, v, length in ns]
    events.sort()
    events = events[:MAX_EVENTS]
    parts = []
    for e in chosen:
        p = musyx.pcm(d, g, e)[:MAX_SAMPLES]
        q, rate = musyx.resample(p, e["rate"], 22050)
        k = len(q) / max(1, len(p))
        start, length = e["loop"]
        end = min(int((start + length) * k), len(q)) if length else 0
        data = musyx.aica(q)
        parts.append(struct.pack("<HBBIII", rate, e["pitch"], 1 if end else 0, min(int(start * k), max(0, end - 4)), end, len(data)) + data)
    with open(out, "wb") as f:
        f.write(b"R2B1" + struct.pack("<HHHHI", tempo, TPQ, len(chosen), 0, len(events)))
        f.write(b"".join(parts))
        for t, i, n, v, length in events:
            f.write(struct.pack("<IBBBBHH", t, i, n, v, 0, length, 0))
    return len(chosen), len(events), os.path.getsize(out)


def main(source, out):
    with open(os.path.join(source, "audio", "data"), "rb") as f:
        d = f.read()
    os.makedirs(os.path.join(out, "mus"), exist_ok=True)
    jobs = [("menu", 20, 0)] + [("t%02d" % n, 20, 9 + n) for n in range(11)]
    for name, group, index in jobs:
        try:
            print(name, "group", group, "song", index, build(d, group, index, os.path.join(out, "mus", name + ".r2b")))
        except Exception as e:  # a song that is not decoded yet does not stop the disc
            print(name, "skipped:", e)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(*sys.argv[1:])
