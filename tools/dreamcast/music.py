#!/usr/bin/env python3
"""The music of the disc: one file per song in <out>/mus (R2B1), for the console's sequencer.

  python tools/dreamcast/music.py <extracted data dir> <out dir>

The 26 songs of audio group 20 are the music (the other song groups only hold short jingles): 9 to 19 are the 11
themes (ids 0 to 10), 0 is the menu. Level N plays theme N mod 11: that order is a guess.
The instruments are the game's: a song's header gives each channel a line of pieces (tracks) played one after
the other; the channel map gives the MIDI channel; the setup gives its program; that is a layer (key ranges),
a keymap or a macro, and the macro's START_SAMPLE names the sample (see musyx.Instruments). Not done:
program changes inside a track, controllers, loops.

R2B1: "R2B1", u16 bpm, u16 ticks per quarter, u16 samples, u16 0, u32 events,
  per sample: u16 rate, u8 root key, u8 loops, u32 loop start, u32 loop end (samples), u32 bytes, AICA ADPCM
  per event (12 bytes, by time): u32 tick, u8 sample, u8 note, u8 velocity, u8 0, u16 length ticks, u16 0
"""
import os
import struct
import sys

import musyx

TPQ = 48
MAX_SAMPLES = 65000  # the AICA counts samples in 16 bits
MIN_NOTES = 6
MAX_EVENTS = 9000
BANK_BYTES = 900 * 1024  # of AICA ADPCM per song: the sound RAM is 2 MB and the effects take their share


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


def build(d, group, index, out):
    g = musyx.groups(d)[group]
    song = g["songs"][index]
    b = d[song[0]:song[0] + song[1]]
    starts = [o for o in musyx.tracks(d, song) if o]
    offsets = starts + [song[1]]
    ends = lambda p: min(o for o in offsets if o > starts[p])
    tempo = struct.unpack_from(">I", b, 0x10)[0] or 120
    chanmap = struct.unpack_from(">I", b, 8)[0]
    inst = musyx.Instruments(d, g, song[2])
    entries = {e["id"]: e for e in musyx.entries(d, g)}
    used, events = [], []  # used: sample ids, in order of first use
    table = struct.unpack_from(">64I", b, 0x18)
    for slot in range(2, 64):  # a slot is a channel's line: pieces (tracks) played one after the other
        if not table[slot] or b[chanmap + slot] > 15:
            continue
        channel, at, start = b[chanmap + slot], table[slot], 0
        while True:
            length, _, piece = struct.unpack_from(">IIH", b, at)  # the piece number is the high half of a word
            if piece == 0xFFFE or piece >= len(starts):
                break
            for t, n, v, dur in notes(b, starts[piece], ends(piece)):
                r = inst.resolve(channel, n)
                if r is None or r[0] not in entries:
                    continue
                if r[0] not in used:
                    used.append(r[0])
                events.append((start + t, used.index(r[0]), max(0, min(127, n + r[1])),
                               v * inst.channels[channel][1] // 127, min(dur, 0xFFFF)))
            start += length
            at += 12
    events.sort()
    events = events[:MAX_EVENTS]
    # the samples that are really played, at a rate that fits the sound RAM
    kept = sorted({e[1] for e in events})
    remap = {old: new for new, old in enumerate(kept)}
    events = [(t, remap[i], n, v, length) for t, i, n, v, length in events]
    chosen = [entries[used[i]] for i in kept]
    pcms = [musyx.pcm(d, g, e)[:MAX_SAMPLES] for e in chosen]
    for cap in (22050, 16000, 11025, 8000):
        if sum(len(p) * min(1, cap / e["rate"]) for p, e in zip(pcms, chosen)) / 2 <= BANK_BYTES:
            break
    parts = []
    for e, p in zip(chosen, pcms):
        q, rate = musyx.resample(p, e["rate"], cap)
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
    return len(chosen), len(events), cap, os.path.getsize(out)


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
