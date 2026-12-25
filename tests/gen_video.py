#!/usr/bin/env python3
"""gen_video.py <what> — raw 4:2:0 clips that once broke the video codecs.

loud   48x32, 6 frames: flicker and strong noise in every plane. Sends the
       weight selector of the -x model past 255, where it used to index
       outside its array.
pan    64x48, 8 frames: texture moving left, so that vectors change sign.
4k     3840x2160, 9 frames: the block writer makes blocks of 99 MB out of
       these, which the reader used to refuse.
"""
import sys


def noise(seed):
    """Not `random`: archives of these clips are compared by hash."""
    while True:
        seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
        yield seed >> 16


def loud():
    r = noise(2)
    for t in range(6):
        for w, h in ((48, 32), (24, 16), (24, 16)):
            yield bytes(min(255, max(0, 128 + (30 if ((x * 7 + y * 13) % 5 < 2) == bool(t & 1) else -30)
                                     + next(r) % 121 - 60)) for y in range(h) for x in range(w))


def pan():
    r = noise(5)
    tex = [bytes(next(r) & 255 for _ in range(80)) for _ in range(48)]
    for t in range(8):
        for w, h in ((64, 48), (32, 24), (32, 24)):
            yield b"".join(tex[y][t * (1 + y // 24):][:w] for y in range(h))


def uhd():
    r = noise(4)
    rows = [bytes((x * x // 97 + k * 13 & 63) + next(r) % 4 for x in range(3840 + 64)) for k in range(16)]
    for t in range(9):
        yield b"".join(rows[y % 16][t * 2 + y % 7:][:3840] for y in range(2160))
        yield b"".join(rows[y % 16][t + y % 7:][:1920] for y in range(2160))


for part in {"loud": loud, "pan": pan, "4k": uhd}[sys.argv[1]]():
    sys.stdout.buffer.write(part)
